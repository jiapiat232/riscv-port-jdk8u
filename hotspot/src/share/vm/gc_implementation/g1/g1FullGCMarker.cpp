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
#include "gc_implementation/g1/g1FullCollector.hpp"
#include "gc_implementation/g1/g1FullGCMarker.inline.hpp"
#include "memory/iterator.inline.hpp"

G1FullGCMarker::G1FullGCMarker(uint worker_id,
                               G1FullCollector* collector,
                               CMBitMap* bitmap,
                               ReferenceProcessor* rp,
                               OopOverflowTaskQueueSet* oop_queue_set,
                               ObjArrayOverflowTaskQueueSet* array_queue_set) :
  _worker_id(worker_id),
  _collector(collector),
  _bitmap(bitmap),
  _oop_queue(),
  _array_queue(),
  _oop_queue_set(oop_queue_set),
  _array_queue_set(array_queue_set),
  _mark_closure(this, rp),
  _cld_closure(&_mark_closure, true /* must_claim_cld */),
  _seed(17 + (int)worker_id * 101) {
  _oop_queue.initialize();
  _array_queue.initialize();
}

G1FullGCMarker::~G1FullGCMarker() {
  assert(is_empty(), "marking queues must be empty");
}

void G1FullGCMarker::drain_stack() {
  do {
    oop obj;
    while (_oop_queue.pop_overflow(obj)) {
      follow_object(obj);
    }
    while (_oop_queue.pop_local(obj)) {
      follow_object(obj);
    }

    ObjArrayTask task;
    if (_array_queue.pop_overflow(task) || _array_queue.pop_local(task)) {
      follow_array_chunk(task);
    }
  } while (!is_empty());
}

void G1FullGCMarker::complete_marking(ParallelTaskTerminator* terminator,
                                      TerminatorTerminator* array_terminator) {
  drain_stack();
  if (_collector->num_workers() > 1) {
    oop obj;
    ObjArrayTask task;
    do {
      while (_oop_queue_set->steal(_worker_id, &_seed, obj)) {
        follow_object(obj);
        drain_stack();
      }
      while (_array_queue_set->steal(_worker_id, &_seed, task)) {
        follow_array_chunk(task);
        drain_stack();
      }
    } while (!terminator->offer_termination(array_terminator));
  }
  assert(is_empty(), "must be empty after complete_marking");
}
