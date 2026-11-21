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
#include "gc_implementation/g1/g1CollectedHeap.inline.hpp"
#include "gc_implementation/g1/g1FullCollector.hpp"
#include "gc_implementation/g1/g1FullGCAdjustTask.hpp"
#include "gc_implementation/g1/g1FullGCPreservedMarks.hpp"
#include "gc_implementation/g1/g1RootProcessor.hpp"
#include "gc_implementation/g1/heapRegion.hpp"
#include "memory/referenceProcessor.hpp"
#include "memory/resourceArea.hpp"
#include "oops/oop.inline.hpp"
#include "runtime/atomic.hpp"
#include "runtime/jniHandles.hpp"
#if INCLUDE_JFR
#include "jfr/jfr.hpp"
#endif // INCLUDE_JFR

class G1AdjustRegionClosure : public HeapRegionClosure {
 private:
  CMBitMap*        _bitmap;
  G1AdjustClosure* _adjust;

 public:
  G1AdjustRegionClosure(CMBitMap* bitmap, G1AdjustClosure* adjust) :
    _bitmap(bitmap),
    _adjust(adjust) { }

  virtual bool doHeapRegion(HeapRegion* hr) {
    if (hr->continuesHumongous() || hr->is_empty()) {
      return false;
    }

    if (hr->startsHumongous()) {
      oop obj = oop(hr->bottom());
      assert(_bitmap->isMarked((HeapWord*)obj), "dead humongous region should have been freed in phase 2");
      obj->oop_iterate(_adjust);
    } else {
      HeapWord* limit = hr->top();
      HeapWord* addr = hr->bottom();
      while (addr < limit) {
        addr = _bitmap->getNextMarkedWordAddress(addr, limit);
        if (addr >= limit) {
          break;
        }
        oop obj = oop(addr);
        int size = obj->oop_iterate(_adjust);
        addr += size;
      }
    }
    return false;
  }
};

G1FullGCAdjustTask::G1FullGCAdjustTask(G1FullCollector* collector,
                                       G1RootProcessor* root_processor,
                                       G1FullGCHeapRegionClaimer* claimer) :
  G1FullGCTask("G1 Full GC Adjust Task", collector),
  _root_processor(root_processor),
  _claimer(claimer),
  _weak_ref_proc_claimed(0),
  _weak_jni_claimed(0),
  _weak_jfr_claimed(0) {
}

bool G1FullGCAdjustTask::claim_once(volatile jint* flag) {
  return *flag == 0 && Atomic::cmpxchg((jint)1, flag, (jint)0) == 0;
}

void G1FullGCAdjustTask::work(uint worker_id) {
  ResourceMark rm;

  G1AdjustClosure adjust;
  CLDToOopClosure adjust_cld(&adjust, true /* must_claim_cld */);
  CodeBlobToOopClosure adjust_code(&adjust, CodeBlobToOopClosure::FixRelocations);

  _root_processor->process_all_roots(&adjust, &adjust_cld, &adjust_code, worker_id);

  if (claim_once(&_weak_ref_proc_claimed)) {
    _collector->heap()->ref_processor_stw()->weak_oops_do(&adjust);
  }
  if (claim_once(&_weak_jni_claimed)) {
    JNIHandles::weak_oops_do(&adjust);
  }
  if (claim_once(&_weak_jfr_claimed)) {
    JFR_ONLY(Jfr::weak_oops_do(&adjust));
  }

  _collector->preserved_marks_set()->get(worker_id)->adjust_during_full_gc();

  G1AdjustRegionClosure region_adjust(_collector->mark_bitmap(), &adjust);
  _claimer->iterate(&region_adjust, worker_id);
}
