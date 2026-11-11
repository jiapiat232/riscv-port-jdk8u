/*
 * Copyright (c) 2018, 2026, Oracle and/or its affiliates. All rights reserved.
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

#ifndef SHARE_VM_OPTO_G1BARRIERSETC2_HPP
#define SHARE_VM_OPTO_G1BARRIERSETC2_HPP

#include "asm/assembler.hpp"
#include "memory/allocation.hpp"
#include "opto/regmask.hpp"
#include "utilities/globalDefinitions.hpp"

class Arena;
class CodeBuffer;
class Compile;
class GraphKit;
class MachNode;
class MacroAssembler;
class Node;
class Node_List;
class PhaseIterGVN;
class PhaseTransform;
class StoreNode;
class outputStream;

// JEP 475: Late Barrier Expansion for G1 — per-node barrier bitmask flags.
const uint8_t G1C2BarrierPre         = 1;
const uint8_t G1C2BarrierPost        = 2;
const uint8_t G1C2BarrierPostNotNull = 4;

// Out-of-line slow-path stub descriptor for C2 G1 pre-write / SATB barrier.
class G1PreBarrierStubC2 : public ResourceObj {
private:
  const MachNode* _node;
  Label           _entry;
  Label           _continuation;
  RegMask         _preserve;
  Register        _obj;
  Register        _pre_val;
  Register        _thread;
  Register        _tmp1;
  Register        _tmp2;

  static RegMask& live_at(const MachNode* node);

protected:
  G1PreBarrierStubC2(const MachNode* node);

public:
  static bool needs_pre_barrier(const MachNode* node);
  static bool needs_post_barrier(const MachNode* node);
  static bool post_new_val_may_be_null(const MachNode* node);
  static bool needs_barrier(const MachNode* node);
  static G1PreBarrierStubC2* create(const MachNode* node);

  Label* entry();
  Label* continuation();
  uint8_t barrier_data() const;

  void preserve(Register reg);
  void dont_preserve(Register reg);
  bool is_preserved(Register reg) const;
  const RegMask& preserve_set() const;

  void initialize_registers(Register obj,
                            Register pre_val,
                            Register thread,
                            Register tmp1 = noreg,
                            Register tmp2 = noreg);

  Register obj() const     { return _obj; }
  Register pre_val() const { return _pre_val; }
  Register thread() const  { return _thread; }
  Register tmp1() const    { return _tmp1; }
  Register tmp2() const    { return _tmp2; }

  void emit_code(MacroAssembler& masm);
};

// JEP 475: C2 Late Barrier Expansion pass & state manager for G1GC.
class G1BarrierSetC2 : public AllStatic {
private:
  static void compute_liveness_at_stubs();
  static void analyze_dominating_barriers();
  static void elide_dominated_barriers(const Node_List& accesses,
                                       const Node_List& access_dominators);
  static void elide_dominated_barrier(MachNode* mach);
  static bool is_allocation(const Node* node);

public:
  static OptoReg::Name refine_register(const Node* node, OptoReg::Name opto_reg);

  static bool g1_can_remove_pre_barrier(GraphKit* kit,
                                        PhaseTransform* phase,
                                        Node* adr,
                                        BasicType bt,
                                        uint adr_idx);

  static bool g1_can_remove_post_barrier(GraphKit* kit,
                                         PhaseTransform* phase,
                                         Node* store_ctrl,
                                         Node* adr);

  static uint8_t get_store_barrier(GraphKit* kit,
                                   Node* obj,
                                   Node* adr,
                                   Node* val,
                                   uint adr_idx,
                                   BasicType bt);

  static void eliminate_gc_barrier_data(Node* node);
  static bool can_initialize_object(const StoreNode* store);
  static void expand_barriers(Compile* C, PhaseIterGVN& igvn);
  static uint estimated_barrier_size(const Node* node);

  static void* create_barrier_state(Arena* comp_arena);
  static void late_barrier_analysis();
  static int estimate_stub_size();
  static void emit_stubs(CodeBuffer& cb);

#ifndef PRODUCT
  static void dump_barrier_data(const MachNode* mach, outputStream* st);
#endif
};

#endif // SHARE_VM_OPTO_G1BARRIERSETC2_HPP
