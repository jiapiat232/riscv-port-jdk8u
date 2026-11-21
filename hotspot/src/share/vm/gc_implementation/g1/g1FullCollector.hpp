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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLCOLLECTOR_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLCOLLECTOR_HPP

#include "gc_implementation/g1/g1FullGCCompactionPoint.hpp"
#include "gc_implementation/g1/g1FullGCMarker.hpp"
#include "gc_implementation/g1/g1FullGCOopClosures.hpp"
#include "gc_implementation/g1/g1FullGCPreservedMarks.hpp"
#include "gc_implementation/g1/g1FullGCScope.hpp"
#include "memory/allocation.hpp"
#include "utilities/workgroup.hpp"

class CMBitMap;
class G1CollectedHeap;
class HeapRegion;
class HeapRegionClosure;
class ReferenceProcessor;

class G1FullGCHeapRegionClaimer : public StackObj {
 private:
  HeapRegion* const* _regions;
  uint               _num_regions;
  uint               _num_workers;
  volatile jint*     _claims;

 public:
  G1FullGCHeapRegionClaimer(HeapRegion* const* regions,
                            uint num_regions,
                            uint num_workers);
  ~G1FullGCHeapRegionClaimer();

  void iterate(HeapRegionClosure* cl, uint worker_id);
};

class G1FullCollector : public StackObj {
 private:
  G1CollectedHeap*               _g1h;
  CMBitMap*                      _bitmap;
  uint                           _num_workers;
  bool                           _is_maximal_compaction;
  uint                           _num_compaction_points;

  G1FullIsAliveClosure           _is_alive_closure;
  G1FullGCScope                  _scope;
  G1FullGCPreservedMarksSet      _preserved_marks_set;

  OopOverflowTaskQueueSet*       _oop_queue_set;
  ObjArrayOverflowTaskQueueSet*  _array_queue_set;
  G1FullGCMarker**               _markers;
  G1FullGCCompactionPoint**      _compaction_points;

  HeapRegion**                   _committed_regions;
  uint                           _num_committed_regions;

  static uint calc_active_workers(G1CollectedHeap* g1h);
  static OopOverflowTaskQueueSet*      get_oop_queue_set(uint num_workers);
  static ObjArrayOverflowTaskQueueSet* get_array_queue_set(uint num_workers);

  void collect_committed_regions();
  void run_task(AbstractGangTask* task);

  void mark_phase();
  void prepare_phase();
  void adjust_phase();
  void compact_phase();

 public:
  G1FullCollector(G1CollectedHeap* g1h,
                  ReferenceProcessor* rp,
                  bool clear_all_soft_refs);
  ~G1FullCollector();

  void prepare_collection();
  void collect();
  void complete_collection();

  G1CollectedHeap* heap() const           { return _g1h; }
  CMBitMap*        mark_bitmap() const    { return _bitmap; }
  uint             num_workers() const    { return _num_workers; }
  bool             is_maximal_compaction() const { return _is_maximal_compaction; }
  uint             num_compaction_points() const { return _num_compaction_points; }

  bool is_alive(oop obj) const {
    return _bitmap->isMarked((HeapWord*)obj);
  }

  G1FullGCMarker* marker(uint worker_id) const {
    assert(worker_id < _num_workers, "worker_id out of range");
    return _markers[worker_id];
  }

  G1FullGCCompactionPoint* compaction_point(uint worker_id) const {
    assert(worker_id < _num_compaction_points, "worker_id out of range");
    return _compaction_points[worker_id];
  }

  G1FullGCPreservedMarksSet*    preserved_marks_set() { return &_preserved_marks_set; }
  OopOverflowTaskQueueSet*      oop_queue_set() const { return _oop_queue_set; }
  ObjArrayOverflowTaskQueueSet* array_queue_set() const { return _array_queue_set; }
  G1FullGCScope*                scope()               { return &_scope; }
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLCOLLECTOR_HPP
