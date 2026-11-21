/*
 * Copyright (c) 2017, Oracle and/or its affiliates. All rights reserved.
 * DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
 *
 * This code is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only, as
 * published by the Free Software Foundation.
 *
 * This code is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * version 2 for more details (a copy is included in the LICENSE file that
 * accompanied this code).
 *
 * You should have received a copy of the GNU General Public License version
 * 2 along with this work; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Please contact Oracle, 500 Oracle Parkway, Redwood Shores, CA 94065 USA
 * or visit www.oracle.com if you need additional information or have any
 * questions.
 *
 */

#include "precompiled.hpp"
#include "gc_implementation/g1/concurrentMark.inline.hpp"
#include "gc_implementation/g1/g1FullCollector.hpp"
#include "gc_implementation/g1/g1FullGCCompactTask.hpp"
#include "gc_implementation/g1/g1FullGCCompactionPoint.hpp"
#include "gc_implementation/g1/g1FullGCPreservedMarks.hpp"
#include "gc_implementation/g1/heapRegion.hpp"
#include "oops/oop.inline.hpp"
#include "runtime/prefetch.inline.hpp"
#include "utilities/copy.hpp"

class G1CompactHumongousRegionClosure : public HeapRegionClosure {
 public:
  virtual bool doHeapRegion(HeapRegion* hr) {
    if (hr->startsHumongous()) {
      assert(!oop(hr->bottom())->is_forwarded(), "live humongous must not be forwarded");
      hr->reset_during_compaction();
    }
    return false;
  }
};

G1FullGCCompactTask::G1FullGCCompactTask(G1FullCollector* collector,
                                         G1FullGCHeapRegionClaimer* humongous_claimer) :
  G1FullGCTask("G1 Full GC Compact Task", collector),
  _humongous_claimer(humongous_claimer) {
}

void G1FullGCCompactTask::compact_region_list(uint worker_id) {
  G1FullGCCompactionPoint* cp = _collector->compaction_point(worker_id);
  GrowableArray<HeapRegion*>* regions = cp->regions();
  if (regions->is_empty()) {
    return;
  }

  CMBitMap* bitmap = _collector->mark_bitmap();

  int dst_idx = 0;
  HeapRegion* dst_hr = regions->at(0);
  dst_hr->reset_bot();
  HeapWord* threshold = dst_hr->initialize_threshold();

  const intx scan_interval = PrefetchScanIntervalInBytes;
  const intx copy_interval = PrefetchCopyIntervalInBytes;

  for (int i = 0; i < regions->length(); i++) {
    HeapRegion* hr = regions->at(i);
    HeapWord* limit = hr->top();
    HeapWord* addr = hr->bottom();

    while (addr < limit) {
      addr = bitmap->getNextMarkedWordAddress(addr, limit);
      if (addr >= limit) {
        break;
      }
      oop obj = oop(addr);
      size_t size = obj->size();
      HeapWord* dst;
      bool moved = obj->is_forwarded();
      if (moved) {
        dst = (HeapWord*)obj->forwardee();
      } else {
        dst = addr;
      }

      while (!dst_hr->is_in_reserved(dst)) {
        dst_idx++;
        assert(dst_idx < regions->length(), "destination must belong to compaction point regions");
        dst_hr = regions->at(dst_idx);
        dst_hr->reset_bot();
        threshold = dst_hr->initialize_threshold();
      }

      if (moved) {
        Prefetch::read(addr, scan_interval);
        Prefetch::write(dst, copy_interval);
        Copy::aligned_conjoint_words(addr, dst, size);
        oop(dst)->init_mark();
        assert(oop(dst)->klass() != NULL, "copied object must have a valid klass");
      }

      if (dst + size > threshold) {
        threshold = dst_hr->cross_threshold(dst, dst + size);
      }

      addr += size;
    }
  }

  // Restore marks saved during Phase 2 for objects compacted by this worker.
  cp->preserved_marks()->restore();

  for (int i = 0; i < regions->length(); i++) {
    HeapRegion* r = regions->at(i);
    bool was_empty = r->used_region().is_empty();
    r->reset_after_compaction();
    if (r->used_region().is_empty()) {
      if (!was_empty) {
        r->clear(SpaceDecorator::Mangle);
      }
    } else {
      if (ZapUnusedHeapArea) {
        r->mangle_unused_area();
      }
    }
  }
}

void G1FullGCCompactTask::work(uint worker_id) {
  compact_region_list(worker_id);

  G1CompactHumongousRegionClosure humongous_blk;
  _humongous_claimer->iterate(&humongous_blk, worker_id);
}
