/*
* Copyright (c) 2016, 2018, Oracle and/or its affiliates. All rights reserved.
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
#include "jfr/jfrEvents.hpp"
#include "jfr/leakprofiler/leakProfiler.hpp"
#include "jfr/recorder/stacktrace/jfrStackTraceRepository.hpp"
#include "jfr/support/jfrAllocationTracer.hpp"
#include "jfr/support/jfrThreadLocal.hpp"
#include "runtime/atomic.inline.hpp"
#include "runtime/os.hpp"
#include "runtime/thread.inline.hpp"

// Lock-free adaptive sliding-window rate throttler for jdk.ObjectAllocationSample
// (JDK-8257602): caps emission at <= 300 samples/sec (30 samples per 100 ms window)
// while recording exact cumulative per-thread allocated bytes as sample weight.
static const jlong ALLOC_SAMPLE_WINDOW_NS = 100 * NANOSECS_PER_MILLISEC; // 100 ms
static const jint  MAX_SAMPLES_PER_WINDOW = 30;                          // 300/s ceiling

static volatile jlong _alloc_window_start_ns = 0;
static volatile jint  _alloc_window_Lock     = 0;
static volatile jint  _alloc_window_candidates = 0;
static volatile jint  _alloc_window_emitted    = 0;
static volatile jint  _alloc_subsample_stride  = 1;

static bool should_emit_allocation_sample() {
  jlong now_ns = os::javaTimeNanos();
  jlong win_start = OrderAccess::load_acquire(&_alloc_window_start_ns);
  if (now_ns - win_start >= ALLOC_SAMPLE_WINDOW_NS) {
    if (Atomic::cmpxchg(1, &_alloc_window_Lock, 0) == 0) {
      jlong cur_start = _alloc_window_start_ns;
      if (now_ns - cur_start >= ALLOC_SAMPLE_WINDOW_NS) {
        jint prev_candidates = _alloc_window_candidates;
        jint new_stride = 1;
        if (prev_candidates > MAX_SAMPLES_PER_WINDOW) {
          new_stride = (prev_candidates + MAX_SAMPLES_PER_WINDOW - 1) / MAX_SAMPLES_PER_WINDOW;
        }
        _alloc_subsample_stride = MAX2<jint>(new_stride, 1);
        _alloc_window_candidates = 0;
        _alloc_window_emitted = 0;
        OrderAccess::release_store(&_alloc_window_start_ns, now_ns);
      }
      OrderAccess::release_store(&_alloc_window_Lock, 0);
    }
  }

  jint seq = Atomic::add(1, &_alloc_window_candidates);
  jint stride = MAX2<jint>(_alloc_subsample_stride, 1);
  if (stride > 1 && ((seq - 1) % stride) != 0) {
    return false;
  }
  jint emitted = Atomic::add(1, &_alloc_window_emitted);
  return emitted <= MAX_SAMPLES_PER_WINDOW;
}

static void send_allocation_sample_event(const Klass* obj_klass, size_t alloc_size, JavaThread* jt, JfrThreadLocal* tl) {
  jlong cooked = jt->cooked_allocated_bytes();
  jlong last = tl->last_allocated_bytes();
  jlong alloc_bytes = (jlong)alloc_size;
  if (alloc_bytes <= 0) {
    alloc_bytes = HeapWordSize;
  }
  jlong weight = cooked - last;
  if (weight < alloc_bytes) {
    weight = alloc_bytes;
  }
  if (!should_emit_allocation_sample()) {
    return;
  }
  tl->set_last_allocated_bytes(MAX2<jlong>(cooked, last + weight));

  EventObjectAllocationSample event;
  if (event.should_commit()) {
    if (EventObjectAllocationSample::is_stacktrace_enabled() && !tl->has_cached_stack_trace()) {
      unsigned int hash = 0;
      traceid sid = JfrStackTraceRepository::record(jt, 0);
      tl->set_cached_stack_trace_id(sid, hash);
    }
    event.set_objectClass(obj_klass);
    event.set_weight((s8)weight);
    event.commit();
  }
}

JfrAllocationTracer::JfrAllocationTracer(const Klass* obj_klass, HeapWord* obj, size_t alloc_size, bool outside_tlab, Thread* thread) : _tl(NULL) {
  bool leak_profiler = LeakProfiler::is_running();
  bool alloc_sample = EventObjectAllocationSample::is_enabled();
  if ((leak_profiler || alloc_sample) && thread != NULL && thread->is_Java_thread()) {
    JavaThread* jt = (JavaThread*)thread;
    _tl = jt->jfr_thread_local();
    if (leak_profiler) {
      LeakProfiler::sample(obj, alloc_size, jt);
    }
    if (alloc_sample && obj_klass != NULL && !jt->is_hidden_from_external_view()) {
      send_allocation_sample_event(obj_klass, alloc_size, jt, _tl);
    }
  }
}

JfrAllocationTracer::~JfrAllocationTracer() {
  if (_tl != NULL) {
    _tl->clear_cached_stack_trace();
  }
}
