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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCSCOPE_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCSCOPE_HPP

#include "gc_implementation/shared/gcTimer.hpp"
#include "gc_implementation/shared/gcTrace.hpp"
#include "memory/allocation.hpp"
#include "memory/referenceProcessor.hpp"

class G1FullGCScope : public StackObj {
 private:
  STWGCTimer*                          _gc_timer;
  SerialOldTracer*                     _gc_tracer;
  ReferenceProcessor*                  _rp;
  uint                                 _saved_rp_num_q;
  ReferenceProcessorMTDiscoveryMutator _rp_mt_discovery;
  ReferenceProcessorIsAliveMutator     _rp_is_alive;
  ReferenceProcessorMTProcMutator      _rp_mt_proc;
  bool                                 _clear_all_soft_refs;

 public:
  G1FullGCScope(ReferenceProcessor* rp,
                BoolObjectClosure* is_alive,
                uint num_workers,
                bool clear_all_soft_refs);
  ~G1FullGCScope();

  STWGCTimer*         gc_timer() const            { return _gc_timer; }
  SerialOldTracer*    gc_tracer() const           { return _gc_tracer; }
  ReferenceProcessor* reference_processor() const { return _rp; }
  bool                should_clear_soft_refs() const { return _clear_all_soft_refs; }
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCSCOPE_HPP
