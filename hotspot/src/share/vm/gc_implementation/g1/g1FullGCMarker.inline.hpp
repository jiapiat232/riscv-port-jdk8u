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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKER_INLINE_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKER_INLINE_HPP

#include "gc_implementation/g1/concurrentMark.inline.hpp"
#include "gc_implementation/g1/g1FullGCMarker.hpp"
#include "gc_implementation/g1/g1StringDedup.hpp"
#include "oops/objArrayKlass.inline.hpp"
#include "oops/objArrayOop.hpp"
#include "oops/oop.inline.hpp"
#include "utilities/stack.inline.hpp"

inline bool G1FullGCMarker::mark_object(oop obj) {
  if (!_bitmap->isMarked((HeapWord*)obj) && _bitmap->parMark((HeapWord*)obj)) {
    if (G1StringDedup::is_enabled()) {
      // Must enqueue before any mark-word changes (bitmap marking leaves mark word intact).
      G1StringDedup::enqueue_from_mark(obj, _worker_id);
    }
    return true;
  }
  return false;
}

template <class T>
inline void G1FullGCMarker::mark_and_push(T* p) {
  T heap_oop = oopDesc::load_heap_oop(p);
  if (!oopDesc::is_null(heap_oop)) {
    oop obj = oopDesc::decode_heap_oop_not_null(heap_oop);
    if (mark_object(obj)) {
      if (!obj->is_typeArray()) {
        _oop_queue.push(obj);
      }
    }
  }
}

inline void G1FullGCMarker::follow_object(oop obj) {
  assert(_bitmap->isMarked((HeapWord*)obj), "must be marked");
  if (obj->is_objArray()) {
    objArrayOop array = objArrayOop(obj);
    int len = array->length();
    if ((size_t)len <= ObjArrayMarkingStride) {
      array->oop_iterate(&_mark_closure);
    } else {
      ((ObjArrayKlass*)array->klass())->oop_oop_iterate_range_nv(
          array, &_mark_closure, 0, (int)ObjArrayMarkingStride);
      _array_queue.push(ObjArrayTask(array, (size_t)ObjArrayMarkingStride));
    }
  } else {
    obj->oop_iterate(&_mark_closure);
  }
}

inline void G1FullGCMarker::follow_array_chunk(ObjArrayTask task) {
  objArrayOop array = objArrayOop(task.obj());
  int start = task.index();
  int len = array->length();
  size_t end_sz = MIN2((size_t)len, (size_t)start + ObjArrayMarkingStride);
  int end = (int)end_sz;
  ((ObjArrayKlass*)array->klass())->oop_oop_iterate_range_nv(
      array, &_mark_closure, start, end);
  if (end < len) {
    _array_queue.push(ObjArrayTask(array, end_sz));
  }
}

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCMARKER_INLINE_HPP
