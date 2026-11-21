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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKER_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKER_HPP

#include "gc_implementation/g1/g1FullGCOopClosures.hpp"
#include "memory/allocation.hpp"
#include "memory/iterator.hpp"
#include "oops/oop.hpp"
#include "utilities/taskqueue.hpp"

class CMBitMap;
class G1FullCollector;
class ReferenceProcessor;

typedef OverflowTaskQueue<oop, mtGC>                          OopOverflowTaskQueue;
typedef GenericTaskQueueSet<OopOverflowTaskQueue, mtGC>       OopOverflowTaskQueueSet;
typedef OverflowTaskQueue<ObjArrayTask, mtGC>                 ObjArrayOverflowTaskQueue;
typedef GenericTaskQueueSet<ObjArrayOverflowTaskQueue, mtGC>  ObjArrayOverflowTaskQueueSet;

class G1FullGCMarker : public CHeapObj<mtGC> {
 private:
  uint                         _worker_id;
  G1FullCollector*             _collector;
  CMBitMap*                    _bitmap;
  OopOverflowTaskQueue         _oop_queue;
  ObjArrayOverflowTaskQueue    _array_queue;
  OopOverflowTaskQueueSet*     _oop_queue_set;
  ObjArrayOverflowTaskQueueSet* _array_queue_set;
  G1MarkAndPushClosure         _mark_closure;
  CLDToOopClosure              _cld_closure;
  int                          _seed;

  inline void follow_object(oop obj);
  inline void follow_array_chunk(ObjArrayTask task);

 public:
  G1FullGCMarker(uint worker_id,
                 G1FullCollector* collector,
                 CMBitMap* bitmap,
                 ReferenceProcessor* rp,
                 OopOverflowTaskQueueSet* oop_queue_set,
                 ObjArrayOverflowTaskQueueSet* array_queue_set);
  ~G1FullGCMarker();

  uint worker_id() const { return _worker_id; }

  OopOverflowTaskQueue*      oop_queue()   { return &_oop_queue; }
  ObjArrayOverflowTaskQueue* array_queue() { return &_array_queue; }

  G1MarkAndPushClosure* mark_closure() { return &_mark_closure; }
  CLDToOopClosure*      cld_closure()  { return &_cld_closure; }

  inline bool mark_object(oop obj);
  template <class T> inline void mark_and_push(T* p);

  void drain_stack();
  void complete_marking(ParallelTaskTerminator* terminator,
                        TerminatorTerminator* array_terminator);

  bool is_empty() const {
    return _oop_queue.is_empty() && _array_queue.is_empty();
  }
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKER_HPP
