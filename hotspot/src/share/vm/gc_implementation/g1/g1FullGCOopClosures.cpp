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
#include "gc_implementation/g1/g1FullGCOopClosures.inline.hpp"

bool G1FullIsAliveClosure::do_object_b(oop p) {
  assert(p != NULL, "must not be null");
  return _bitmap->isMarked((HeapWord*)p);
}

void G1FullKeepAliveClosure::do_oop(oop* p)       { do_oop_work(p); }
void G1FullKeepAliveClosure::do_oop(narrowOop* p) { do_oop_work(p); }

void G1MarkAndPushClosure::do_oop(oop* p)         { do_oop_nv(p); }
void G1MarkAndPushClosure::do_oop(narrowOop* p)   { do_oop_nv(p); }

void G1AdjustClosure::do_oop(oop* p)              { do_oop_nv(p); }
void G1AdjustClosure::do_oop(narrowOop* p)        { do_oop_nv(p); }

// Explicit template instantiations for Klass::oop_oop_iterate_nv specializations.
template void G1MarkAndPushClosure::do_oop_nv<oop>(oop* p);
template void G1MarkAndPushClosure::do_oop_nv<narrowOop>(narrowOop* p);
template void G1AdjustClosure::do_oop_nv<oop>(oop* p);
template void G1AdjustClosure::do_oop_nv<narrowOop>(narrowOop* p);
