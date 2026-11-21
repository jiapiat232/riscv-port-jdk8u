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
#include "code/codeCache.hpp"
#include "gc_implementation/g1/g1FullGCScope.hpp"
#include "gc_implementation/g1/g1MarkSweep.hpp"
#include "prims/jvmtiExport.hpp"
#include "runtime/biasedLocking.hpp"
#include "runtime/thread.hpp"

G1FullGCScope::G1FullGCScope(ReferenceProcessor* rp,
                             BoolObjectClosure* is_alive,
                             uint num_workers,
                             bool clear_all_soft_refs) :
  _gc_timer(G1MarkSweep::gc_timer()),
  _gc_tracer(G1MarkSweep::gc_tracer()),
  _rp(rp),
  _saved_rp_num_q(rp->num_q()),
  _rp_mt_discovery(rp, num_workers > 1),
  _rp_is_alive(rp, is_alive),
  _rp_mt_proc(rp, ParallelRefProcEnabled && num_workers > 1),
  _clear_all_soft_refs(clear_all_soft_refs) {
  _rp->setup_policy(clear_all_soft_refs);
  _rp->set_active_mt_degree(num_workers);

  CodeCache::gc_prologue();
  Threads::gc_prologue();
  BiasedLocking::preserve_marks();
}

G1FullGCScope::~G1FullGCScope() {
  BiasedLocking::restore_marks();
  Threads::gc_epilogue();
  CodeCache::gc_epilogue();
  JvmtiExport::gc_epilogue();
  _rp->set_active_mt_degree(_saved_rp_num_q);
}
