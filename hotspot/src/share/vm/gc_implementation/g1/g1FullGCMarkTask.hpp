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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKTASK_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKTASK_HPP

#include "gc_implementation/g1/g1FullGCMarker.hpp"
#include "gc_implementation/g1/g1FullGCTask.hpp"
#include "utilities/taskqueue.hpp"

class G1RootProcessor;

class G1ArrayQueueTerminator : public TerminatorTerminator {
 private:
  ObjArrayOverflowTaskQueueSet* _array_queue_set;

 public:
  G1ArrayQueueTerminator(ObjArrayOverflowTaskQueueSet* array_queue_set) :
    _array_queue_set(array_queue_set) { }

  virtual bool should_exit_termination() {
    return _array_queue_set->peek();
  }
};

class G1FullGCMarkTask : public G1FullGCTask {
 private:
  G1RootProcessor*       _root_processor;
  ParallelTaskTerminator _terminator;
  G1ArrayQueueTerminator _array_terminator;

 public:
  G1FullGCMarkTask(G1FullCollector* collector, G1RootProcessor* root_processor);
  virtual void work(uint worker_id);
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKTASK_HPP
