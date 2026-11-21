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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCPRESERVEDMARKS_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCPRESERVEDMARKS_HPP

#include "memory/allocation.hpp"
#include "oops/markOop.hpp"
#include "oops/oop.hpp"
#include "utilities/stack.hpp"

class G1FullGCPreservedMarks : public CHeapObj<mtGC> {
 private:
  Stack<oop, mtGC>     _preserved_oop_stack;
  Stack<markOop, mtGC> _preserved_mark_stack;

  inline bool should_preserve_mark(oop obj, markOop m) const;

 public:
  G1FullGCPreservedMarks() :
    _preserved_oop_stack(),
    _preserved_mark_stack() { }
  ~G1FullGCPreservedMarks();

  inline void push(oop obj, markOop m);
  inline void push_if_necessary(oop obj, markOop m);

  void adjust_during_full_gc();
  void restore();

  bool is_empty() const {
    assert(_preserved_oop_stack.is_empty() == _preserved_mark_stack.is_empty(), "inconsistent stacks");
    return _preserved_oop_stack.is_empty();
  }

  size_t size() const {
    assert(_preserved_oop_stack.size() == _preserved_mark_stack.size(), "inconsistent stacks");
    return _preserved_oop_stack.size();
  }
};

class G1FullGCPreservedMarksSet : public StackObj {
 private:
  uint                    _num_workers;
  G1FullGCPreservedMarks* _stacks;

 public:
  G1FullGCPreservedMarksSet(uint num_workers);
  ~G1FullGCPreservedMarksSet();

  G1FullGCPreservedMarks* get(uint worker_id) {
    assert(worker_id < _num_workers, "worker_id out of range");
    return &_stacks[worker_id];
  }

  void restore();
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCPRESERVEDMARKS_HPP
