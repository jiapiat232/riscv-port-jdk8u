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
#include "gc_implementation/g1/g1FullGCCompactionPoint.hpp"
#include "gc_implementation/g1/g1FullGCPrepareTask.hpp"
#include "gc_implementation/g1/heapRegion.hpp"
#include "oops/oop.inline.hpp"

class G1PrepareCompactRegionClosure : public HeapRegionClosure {
 private:
  G1FullCollector*           _collector;
  CMBitMap*                  _bitmap;
  G1FullGCCompactionPoint*   _cp;
  GrowableArray<HeapRegion*>* _dead_humongous;

 public:
  G1PrepareCompactRegionClosure(G1FullCollector* collector,
                                G1FullGCCompactionPoint* cp,
                                GrowableArray<HeapRegion*>* dead_humongous) :
    _collector(collector),
    _bitmap(collector->mark_bitmap()),
    _cp(cp),
    _dead_humongous(dead_humongous) { }

  virtual bool doHeapRegion(HeapRegion* hr) {
    if (hr->continuesHumongous()) {
      // Handled with its startsHumongous region.
      return false;
    }

    if (hr->startsHumongous()) {
      oop obj = oop(hr->bottom());
      if (_collector->is_alive(obj)) {
        // Live humongous objects do not move; leave mark word untouched.
        assert(!obj->is_forwarded(), "live humongous must not be forwarded");
      } else {
        // Defer freeing to VMThread after the Phase 2 parallel barrier.
        _dead_humongous->append(hr);
      }
      return false;
    }

    // Normal region: add to this worker's compaction point and forward live objects.
    _cp->add(hr);

    HeapWord* limit = hr->top();
    HeapWord* addr = hr->bottom();
    while (addr < limit) {
      addr = _bitmap->getNextMarkedWordAddress(addr, limit);
      if (addr >= limit) {
        break;
      }
      oop obj = oop(addr);
      size_t size = obj->size();
      _cp->forward(obj, size);
      addr += size;
    }
    return false;
  }
};

G1FullGCPrepareTask::G1FullGCPrepareTask(G1FullCollector* collector,
                                         G1FullGCHeapRegionClaimer* claimer,
                                         uint num_workers) :
  G1FullGCTask("G1 Full GC Prepare Task", collector),
  _claimer(claimer),
  _num_workers(num_workers) {
  assert(_num_workers > 0, "must have at least 1 worker");
  _dead_humongous_regions = NEW_C_HEAP_ARRAY(GrowableArray<HeapRegion*>*, _num_workers, mtGC);
  for (uint i = 0; i < _num_workers; i++) {
    _dead_humongous_regions[i] = new (ResourceObj::C_HEAP, mtGC) GrowableArray<HeapRegion*>(4, true, mtGC);
  }
}

G1FullGCPrepareTask::~G1FullGCPrepareTask() {
  for (uint i = 0; i < _num_workers; i++) {
    delete _dead_humongous_regions[i];
  }
  FREE_C_HEAP_ARRAY(GrowableArray<HeapRegion*>*, _dead_humongous_regions, mtGC);
}

void G1FullGCPrepareTask::work(uint worker_id) {
  assert(worker_id < _num_workers, "worker_id out of range");
  G1FullGCCompactionPoint* cp = _collector->compaction_point(worker_id);
  G1PrepareCompactRegionClosure blk(_collector, cp, _dead_humongous_regions[worker_id]);
  _claimer->iterate(&blk, worker_id);
}
