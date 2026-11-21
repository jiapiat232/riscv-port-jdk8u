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
#include "gc_implementation/g1/g1FullGCPreservedMarks.inline.hpp"
#include "oops/oop.inline.hpp"
#include "utilities/stack.inline.hpp"

G1FullGCPreservedMarks::~G1FullGCPreservedMarks() {
  assert(is_empty(), "must be empty before destruction");
}

void G1FullGCPreservedMarks::adjust_during_full_gc() {
  assert(_preserved_oop_stack.size() == _preserved_mark_stack.size(),
         "inconsistent preserved mark stacks");
  StackIterator<oop, mtGC> iter(_preserved_oop_stack);
  while (!iter.is_empty()) {
    oop* p = iter.next_addr();
    oop obj = *p;
    assert(obj->is_forwarded(), "preserved oop must have been forwarded");
    *p = obj->forwardee();
  }
}

void G1FullGCPreservedMarks::restore() {
  assert(_preserved_oop_stack.size() == _preserved_mark_stack.size(),
         "inconsistent preserved mark stacks");
  while (!_preserved_oop_stack.is_empty()) {
    oop obj = _preserved_oop_stack.pop();
    markOop m = _preserved_mark_stack.pop();
    obj->set_mark(m);
  }
}

G1FullGCPreservedMarksSet::G1FullGCPreservedMarksSet(uint num_workers) :
  _num_workers(num_workers) {
  assert(_num_workers > 0, "must have at least 1 worker");
  _stacks = NEW_C_HEAP_ARRAY(G1FullGCPreservedMarks, _num_workers, mtGC);
  for (uint i = 0; i < _num_workers; i++) {
    ::new (&_stacks[i]) G1FullGCPreservedMarks();
  }
}

G1FullGCPreservedMarksSet::~G1FullGCPreservedMarksSet() {
  for (uint i = 0; i < _num_workers; i++) {
    assert(_stacks[i].is_empty(), "all preserved marks must be restored before reclamation");
    _stacks[i].~G1FullGCPreservedMarks();
  }
  FREE_C_HEAP_ARRAY(G1FullGCPreservedMarks, _stacks, mtGC);
}

void G1FullGCPreservedMarksSet::restore() {
  for (uint i = 0; i < _num_workers; i++) {
    _stacks[i].restore();
  }
}
