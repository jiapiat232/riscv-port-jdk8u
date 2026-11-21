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
#include "classfile/metadataOnStackMark.hpp"
#include "classfile/systemDictionary.hpp"
#include "gc_implementation/g1/concurrentMark.inline.hpp"
#include "gc_implementation/g1/g1CollectedHeap.inline.hpp"
#include "gc_implementation/g1/g1FullCollector.hpp"
#include "gc_implementation/g1/g1FullGCAdjustTask.hpp"
#include "gc_implementation/g1/g1FullGCCompactTask.hpp"
#include "gc_implementation/g1/g1FullGCMarkTask.hpp"
#include "gc_implementation/g1/g1FullGCMarker.inline.hpp"
#include "gc_implementation/g1/g1FullGCPrepareTask.hpp"
#include "gc_implementation/g1/g1Log.hpp"
#include "gc_implementation/g1/g1RootProcessor.hpp"
#include "gc_implementation/g1/g1StringDedup.hpp"
#include "gc_implementation/shared/adaptiveSizePolicy.hpp"
#include "gc_implementation/shared/gcTraceTime.hpp"
#include "memory/referenceProcessor.hpp"
#include "memory/resourceArea.hpp"
#include "runtime/atomic.hpp"
#include "runtime/thread.hpp"

// G1FullGCHeapRegionClaimer

G1FullGCHeapRegionClaimer::G1FullGCHeapRegionClaimer(HeapRegion* const* regions,
                                                     uint num_regions,
                                                     uint num_workers) :
  _regions(regions),
  _num_regions(num_regions),
  _num_workers(MAX2(num_workers, 1u)),
  _claims(NULL) {
  if (_num_regions > 0) {
    _claims = NEW_C_HEAP_ARRAY(jint, _num_regions, mtGC);
    for (uint i = 0; i < _num_regions; i++) {
      _claims[i] = 0;
    }
  }
}

G1FullGCHeapRegionClaimer::~G1FullGCHeapRegionClaimer() {
  if (_claims != NULL) {
    FREE_C_HEAP_ARRAY(jint, _claims, mtGC);
  }
}

void G1FullGCHeapRegionClaimer::iterate(HeapRegionClosure* cl, uint worker_id) {
  if (_num_regions == 0) {
    return;
  }
  uint start = (uint)(((uint64_t)_num_regions * worker_id) / _num_workers);
  for (uint count = 0; count < _num_regions; count++) {
    uint idx = (start + count) % _num_regions;
    if (_claims[idx] == 0 && Atomic::cmpxchg((jint)1, &_claims[idx], (jint)0) == 0) {
      if (cl->doHeapRegion(_regions[idx])) {
        return;
      }
    }
  }
}

// Helper closures for ReferenceProcessor during Phase 1

class G1FullSerialDrainStacksClosure : public VoidClosure {
 private:
  G1FullGCMarker* _marker;

 public:
  G1FullSerialDrainStacksClosure(G1FullGCMarker* marker) : _marker(marker) { }
  virtual void do_void() {
    _marker->drain_stack();
  }
};

class G1FullParDrainStacksClosure : public VoidClosure {
 private:
  G1FullGCMarker*         _marker;
  ParallelTaskTerminator* _terminator;
  TerminatorTerminator*   _array_terminator;

 public:
  G1FullParDrainStacksClosure(G1FullGCMarker* marker,
                              ParallelTaskTerminator* terminator,
                              TerminatorTerminator* array_terminator) :
    _marker(marker),
    _terminator(terminator),
    _array_terminator(array_terminator) { }

  virtual void do_void() {
    _marker->complete_marking(_terminator, _array_terminator);
  }
};

class G1FullRefProcTaskProxy : public AbstractGangTask {
 private:
  typedef AbstractRefProcTaskExecutor::ProcessTask ProcessTask;
  ProcessTask&            _proc_task;
  G1FullCollector*        _collector;
  ParallelTaskTerminator  _terminator;
  G1ArrayQueueTerminator  _array_terminator;

 public:
  G1FullRefProcTaskProxy(ProcessTask& proc_task, G1FullCollector* collector) :
    AbstractGangTask("G1 Full GC Ref Proc Task"),
    _proc_task(proc_task),
    _collector(collector),
    _terminator(collector->num_workers(), collector->oop_queue_set()),
    _array_terminator(collector->array_queue_set()) { }

  virtual void work(uint worker_id) {
    ResourceMark rm;
    HandleMark hm;

    G1FullGCMarker* marker = _collector->marker(worker_id);
    G1FullIsAliveClosure is_alive(_collector->mark_bitmap());
    G1FullKeepAliveClosure keep_alive(marker);
    G1FullParDrainStacksClosure drain(marker, &_terminator, &_array_terminator);

    _proc_task.work(worker_id, is_alive, keep_alive, drain);
  }
};

class G1FullGCRefProcTaskExecutor : public AbstractRefProcTaskExecutor {
 private:
  G1FullCollector* _collector;

 public:
  G1FullGCRefProcTaskExecutor(G1FullCollector* collector) : _collector(collector) { }

  virtual void execute(ProcessTask& task) {
    G1FullRefProcTaskProxy proxy(task, _collector);
    G1CollectedHeap* g1h = _collector->heap();
    assert(G1CollectedHeap::use_parallel_gc_threads(), "must be parallel");
    g1h->set_par_threads(_collector->num_workers());
    g1h->workers()->run_task(&proxy);
    g1h->set_par_threads(0);
  }

  virtual void execute(EnqueueTask& task) {
    ShouldNotReachHere();
  }
};

// Helper closure to snapshot committed HeapRegion* in ascending order.

class G1CollectCommittedRegionsClosure : public HeapRegionClosure {
 private:
  HeapRegion** _regions;
  uint         _capacity;
  uint         _count;

 public:
  G1CollectCommittedRegionsClosure(HeapRegion** regions, uint capacity) :
    _regions(regions),
    _capacity(capacity),
    _count(0) { }

  virtual bool doHeapRegion(HeapRegion* hr) {
    assert(_count < _capacity, "committed region count exceeds capacity");
    _regions[_count++] = hr;
    return false;
  }

  uint count() const { return _count; }
};

// Cached TaskQueueSets per active worker count (0..ParallelGCThreads) so repeated
// Full GCs never leak GenericTaskQueueSet::_queues C-heap arrays.
static OopOverflowTaskQueueSet**      _cached_oop_queue_sets = NULL;
static ObjArrayOverflowTaskQueueSet** _cached_array_queue_sets = NULL;
static uint                           _cached_queue_set_limit = 0;

static void ensure_queue_set_cache(uint num_workers) {
  if (num_workers >= _cached_queue_set_limit) {
    uint new_limit = MAX2(num_workers + 1, (uint)MAX2((int)ParallelGCThreads, 1) + 1);
    OopOverflowTaskQueueSet** new_oop =
      NEW_C_HEAP_ARRAY(OopOverflowTaskQueueSet*, new_limit, mtGC);
    ObjArrayOverflowTaskQueueSet** new_arr =
      NEW_C_HEAP_ARRAY(ObjArrayOverflowTaskQueueSet*, new_limit, mtGC);
    for (uint i = 0; i < new_limit; i++) {
      if (i < _cached_queue_set_limit) {
        new_oop[i] = _cached_oop_queue_sets[i];
        new_arr[i] = _cached_array_queue_sets[i];
      } else {
        new_oop[i] = NULL;
        new_arr[i] = NULL;
      }
    }
    if (_cached_oop_queue_sets != NULL) {
      FREE_C_HEAP_ARRAY(OopOverflowTaskQueueSet*, _cached_oop_queue_sets, mtGC);
      FREE_C_HEAP_ARRAY(ObjArrayOverflowTaskQueueSet*, _cached_array_queue_sets, mtGC);
    }
    _cached_oop_queue_sets = new_oop;
    _cached_array_queue_sets = new_arr;
    _cached_queue_set_limit = new_limit;
  }
}

OopOverflowTaskQueueSet* G1FullCollector::get_oop_queue_set(uint num_workers) {
  ensure_queue_set_cache(num_workers);
  if (_cached_oop_queue_sets[num_workers] == NULL) {
    _cached_oop_queue_sets[num_workers] = new OopOverflowTaskQueueSet(num_workers);
  }
  return _cached_oop_queue_sets[num_workers];
}

ObjArrayOverflowTaskQueueSet* G1FullCollector::get_array_queue_set(uint num_workers) {
  ensure_queue_set_cache(num_workers);
  if (_cached_array_queue_sets[num_workers] == NULL) {
    _cached_array_queue_sets[num_workers] = new ObjArrayOverflowTaskQueueSet(num_workers);
  }
  return _cached_array_queue_sets[num_workers];
}

uint G1FullCollector::calc_active_workers(G1CollectedHeap* g1h) {
  if (G1CollectedHeap::use_parallel_gc_threads()) {
    uint workers = AdaptiveSizePolicy::calc_active_workers(
                     g1h->workers()->total_workers(),
                     g1h->workers()->active_workers(),
                     Threads::number_of_non_daemon_threads());
    workers = MAX2(workers, 1u);
    g1h->workers()->set_active_workers(workers);
    return workers;
  }
  return 1u;
}

G1FullCollector::G1FullCollector(G1CollectedHeap* g1h,
                                 ReferenceProcessor* rp,
                                 bool clear_all_soft_refs) :
  _g1h(g1h),
  _bitmap((CMBitMap*)g1h->concurrent_mark()->nextMarkBitMap()),
  _num_workers(calc_active_workers(g1h)),
  _is_maximal_compaction(clear_all_soft_refs || (_num_workers == 1)),
  _num_compaction_points(_is_maximal_compaction ? 1 : _num_workers),
  _is_alive_closure(_bitmap),
  _scope(rp, &_is_alive_closure, _num_workers, clear_all_soft_refs),
  _preserved_marks_set(_num_workers),
  _oop_queue_set(get_oop_queue_set(_num_workers)),
  _array_queue_set(get_array_queue_set(_num_workers)),
  _markers(NULL),
  _compaction_points(NULL),
  _committed_regions(NULL),
  _num_committed_regions(0) {
  _markers = NEW_C_HEAP_ARRAY(G1FullGCMarker*, _num_workers, mtGC);
  for (uint i = 0; i < _num_workers; i++) {
    _markers[i] = new G1FullGCMarker(i, this, _bitmap, rp, _oop_queue_set, _array_queue_set);
    _oop_queue_set->register_queue(i, _markers[i]->oop_queue());
    _array_queue_set->register_queue(i, _markers[i]->array_queue());
  }

  _compaction_points = NEW_C_HEAP_ARRAY(G1FullGCCompactionPoint*, _num_compaction_points, mtGC);
  for (uint i = 0; i < _num_compaction_points; i++) {
    _compaction_points[i] = new G1FullGCCompactionPoint(_preserved_marks_set.get(i));
  }
}

G1FullCollector::~G1FullCollector() {
  for (uint i = 0; i < _num_workers; i++) {
    _oop_queue_set->register_queue(i, NULL);
    _array_queue_set->register_queue(i, NULL);
    delete _markers[i];
  }
  FREE_C_HEAP_ARRAY(G1FullGCMarker*, _markers, mtGC);

  for (uint i = 0; i < _num_compaction_points; i++) {
    delete _compaction_points[i];
  }
  FREE_C_HEAP_ARRAY(G1FullGCCompactionPoint*, _compaction_points, mtGC);

  if (_committed_regions != NULL) {
    FREE_C_HEAP_ARRAY(HeapRegion*, _committed_regions, mtGC);
  }
}

void G1FullCollector::collect_committed_regions() {
  uint capacity = _g1h->num_regions();
  if (capacity > 0) {
    _committed_regions = NEW_C_HEAP_ARRAY(HeapRegion*, capacity, mtGC);
    G1CollectCommittedRegionsClosure cl(_committed_regions, capacity);
    _g1h->heap_region_iterate(&cl);
    _num_committed_regions = cl.count();
  }
}

void G1FullCollector::prepare_collection() {
  collect_committed_regions();
}

void G1FullCollector::run_task(AbstractGangTask* task) {
  if (G1CollectedHeap::use_parallel_gc_threads()) {
    _g1h->set_par_threads(_num_workers);
    _g1h->workers()->run_task(task);
    _g1h->set_par_threads(0);
  } else {
    task->work(0);
  }
}

void G1FullCollector::collect() {
  if (G1Log::finer()) {
    gclog_or_tty->print_cr(" (Parallel Full GC: %u workers%s)",
                           _num_workers,
                           _is_maximal_compaction ? ", maximal compaction" : "");
  }

  mark_phase();

  // No new derived pointers are added after marking.
  COMPILER2_PRESENT(DerivedPointerTable::set_active(false));

  prepare_phase();
  adjust_phase();
  compact_phase();
}

void G1FullCollector::mark_phase() {
  GCTraceTime tm("Phase 1: Mark live objects", G1Log::finer(), true,
                 _scope.gc_timer(), _scope.gc_tracer()->gc_id());

  ClassLoaderDataGraph::clear_claimed_marks();
  {
    G1RootProcessor root_processor(_g1h);
    root_processor.set_num_workers(_num_workers);

    G1FullGCMarkTask mark_task(this, &root_processor);
    run_task(&mark_task);
  }

  // Reference processing
  {
    G1FullGCMarker* marker0 = marker(0);
    G1FullKeepAliveClosure keep_alive(marker0);
    G1FullSerialDrainStacksClosure serial_drain(marker0);

    bool mt_rp = ParallelRefProcEnabled && (_num_workers > 1);
    G1FullGCRefProcTaskExecutor rp_executor(this);

    const ReferenceProcessorStats& stats =
      _scope.reference_processor()->process_discovered_references(
          &_is_alive_closure,
          &keep_alive,
          &serial_drain,
          mt_rp ? &rp_executor : NULL,
          _scope.gc_timer(),
          _scope.gc_tracer()->gc_id());
    _scope.gc_tracer()->report_gc_reference_stats(stats);
  }

#ifdef ASSERT
  for (uint i = 0; i < _num_workers; i++) {
    assert(_markers[i]->is_empty(), "marking queues must be empty after reference processing");
  }
#endif

  // Unloading & cleaning
  if (ClassUnloading) {
    MetadataOnStackMark md_on_stack(false /* Don't visit code cache serially */);
    bool purged_classes = SystemDictionary::do_unloading(&_is_alive_closure, false /* Defer klass cleaning */);
    _g1h->parallel_cleaning(&_is_alive_closure, true, true, purged_classes);
    ClassLoaderDataGraph::free_deallocate_lists();

    if (G1StringDedup::is_enabled()) {
      G1StringDedup::unlink(&_is_alive_closure);
    }
  } else {
    _g1h->unlink_string_and_symbol_table(&_is_alive_closure);
  }

  _scope.gc_tracer()->report_object_count_after_gc(&_is_alive_closure);
}

void G1FullCollector::prepare_phase() {
  GCTraceTime tm("Phase 2: Prepare for compaction", G1Log::finer(), true,
                 _scope.gc_timer(), _scope.gc_tracer()->gc_id());

  uint num_prepare_workers = _is_maximal_compaction ? 1u : _num_workers;
  G1FullGCHeapRegionClaimer claimer(_committed_regions, _num_committed_regions, num_prepare_workers);
  G1FullGCPrepareTask prepare_task(this, &claimer, num_prepare_workers);

  if (_is_maximal_compaction) {
    // Single-point maximal compaction runs serially in ascending region order.
    prepare_task.work(0);
  } else {
    run_task(&prepare_task);
  }

  for (uint i = 0; i < _num_compaction_points; i++) {
    _compaction_points[i]->update();
  }

  // Free dead humongous regions on the VMThread after the parallel Phase 2 barrier
  // to avoid races on continuesHumongous() and G1VerifyBitmaps.
  FreeRegionList dummy_free_list("Dummy Free List for G1FullCollector");
  HeapRegionSetCount humongous_regions_removed;
  for (uint i = 0; i < num_prepare_workers; i++) {
    GrowableArray<HeapRegion*>* dead = prepare_task.dead_humongous_regions(i);
    for (int j = 0; j < dead->length(); j++) {
      HeapRegion* hr = dead->at(j);
      assert(hr->startsHumongous(), "only startsHumongous regions should be freed");
      hr->set_containing_set(NULL);
      humongous_regions_removed.increment(1u, hr->capacity());
      _g1h->free_humongous_region(hr, &dummy_free_list, false /* par */);
      hr->set_compaction_top(hr->bottom());
    }
  }
  dummy_free_list.remove_all();

  HeapRegionSetCount empty_set;
  _g1h->remove_from_old_sets(empty_set, humongous_regions_removed);
}

void G1FullCollector::adjust_phase() {
  GCTraceTime tm("Phase 3: Adjust pointers", G1Log::finer(), true,
                 _scope.gc_timer(), _scope.gc_tracer()->gc_id());

  ClassLoaderDataGraph::clear_claimed_marks();
  {
    G1RootProcessor root_processor(_g1h);
    root_processor.set_num_workers(_num_workers);

    G1FullGCHeapRegionClaimer claimer(_committed_regions, _num_committed_regions, _num_workers);
    G1FullGCAdjustTask adjust_task(this, &root_processor, &claimer);
    run_task(&adjust_task);
  }

  if (G1StringDedup::is_enabled()) {
    G1AdjustClosure adjust;
    G1StringDedup::oops_do(&adjust);
  }
}

void G1FullCollector::compact_phase() {
  GCTraceTime tm("Phase 4: Compact heap", G1Log::finer(), true,
                 _scope.gc_timer(), _scope.gc_tracer()->gc_id());

  uint num_compact_workers = _is_maximal_compaction ? 1u : _num_workers;
  G1FullGCHeapRegionClaimer humongous_claimer(_committed_regions, _num_committed_regions, num_compact_workers);
  G1FullGCCompactTask compact_task(this, &humongous_claimer);

  if (_is_maximal_compaction) {
    compact_task.work(0);
  } else {
    run_task(&compact_task);
  }
}

void G1FullCollector::complete_collection() {
  // Clear next marking bitmap so check_bitmaps("Full GC End") passes.
  _bitmap->clearAll();
}
