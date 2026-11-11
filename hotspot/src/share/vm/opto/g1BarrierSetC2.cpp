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

#include "precompiled.hpp"
#include <new>
#include "asm/macroAssembler.inline.hpp"
#include "code/vmreg.hpp"
#include "compiler/compileBroker.hpp"
#include "opto/addnode.hpp"
#include "opto/block.hpp"
#include "opto/callnode.hpp"
#include "opto/cfgnode.hpp"
#include "opto/compile.hpp"
#include "opto/g1BarrierSetC2.hpp"
#include "opto/graphKit.hpp"
#include "opto/machnode.hpp"
#include "opto/memnode.hpp"
#include "opto/node.hpp"
#include "opto/phaseX.hpp"
#include "opto/regalloc.hpp"
#include "opto/rootnode.hpp"
#include "opto/type.hpp"
#include "utilities/growableArray.hpp"
#ifdef TARGET_ARCH_x86
# include "vmreg_x86.inline.hpp"
#endif
#ifdef TARGET_ARCH_aarch64
# include "vmreg_aarch64.inline.hpp"
#endif
#ifdef TARGET_ARCH_sparc
# include "vmreg_sparc.inline.hpp"
#endif
#ifdef TARGET_ARCH_zero
# include "vmreg_zero.inline.hpp"
#endif
#ifdef TARGET_ARCH_arm
# include "vmreg_arm.inline.hpp"
#endif
#ifdef TARGET_ARCH_ppc
# include "vmreg_ppc.inline.hpp"
#endif
#ifdef TARGET_ARCH_riscv
# include "vmreg_riscv.inline.hpp"
#endif

class G1BarrierSetC2State : public ResourceObj {
private:
  Node_Array                         _live;
  GrowableArray<G1PreBarrierStubC2*>* _stubs;

public:
  G1BarrierSetC2State(Arena* arena)
    : _live(arena),
      _stubs(new (arena) GrowableArray<G1PreBarrierStubC2*>(arena, 8, 0, NULL)) {}

  GrowableArray<G1PreBarrierStubC2*>* stubs() {
    return _stubs;
  }

  bool needs_liveness_data(const MachNode* mach) const {
    return G1PreBarrierStubC2::needs_pre_barrier(mach);
  }

  RegMask* live(const Node* node) {
    if (!node->is_Mach() || !needs_liveness_data(node->as_Mach())) {
      return NULL;
    }
    RegMask* live_regs = (RegMask*)_live[node->_idx];
    if (live_regs == NULL) {
      live_regs = ::new (Compile::current()->comp_arena()->Amalloc_D(sizeof(RegMask))) RegMask();
      _live.map(node->_idx, (Node*)live_regs);
    }
    return live_regs;
  }
};

static G1BarrierSetC2State* barrier_set_state() {
  return reinterpret_cast<G1BarrierSetC2State*>(Compile::current()->barrier_set_state());
}

// ---------------------------------------------------------------------------
// G1PreBarrierStubC2
// ---------------------------------------------------------------------------

RegMask& G1PreBarrierStubC2::live_at(const MachNode* node) {
  RegMask* rm = barrier_set_state()->live(node);
  assert(rm != NULL, "liveness mask must exist for G1 pre-barrier node");
  return *rm;
}

G1PreBarrierStubC2::G1PreBarrierStubC2(const MachNode* node)
  : _node(node),
    _entry(),
    _continuation(),
    _preserve(live_at(node)),
    _obj(noreg),
    _pre_val(noreg),
    _thread(noreg),
    _tmp1(noreg),
    _tmp2(noreg) {}

bool G1PreBarrierStubC2::needs_pre_barrier(const MachNode* node) {
  return (node->barrier_data() & G1C2BarrierPre) != 0;
}

bool G1PreBarrierStubC2::needs_post_barrier(const MachNode* node) {
  return (node->barrier_data() & G1C2BarrierPost) != 0;
}

bool G1PreBarrierStubC2::post_new_val_may_be_null(const MachNode* node) {
  return (node->barrier_data() & G1C2BarrierPostNotNull) == 0;
}

bool G1PreBarrierStubC2::needs_barrier(const MachNode* node) {
  return needs_pre_barrier(node);
}

G1PreBarrierStubC2* G1PreBarrierStubC2::create(const MachNode* node) {
  Compile* C = Compile::current();
  G1PreBarrierStubC2* const stub = new (C->comp_arena()) G1PreBarrierStubC2(node);
  if (!C->in_scratch_emit_size()) {
    barrier_set_state()->stubs()->append(stub);
  }
  return stub;
}

Label* G1PreBarrierStubC2::entry() {
  // _entry is never bound during scratch_emit_size(); return _continuation
  // (which is bound immediately after the fast-path branch) so ~Label() does
  // not assert on an unbound target while still emitting identical far-branch bytes.
  return Compile::current()->in_scratch_emit_size() ? &_continuation : &_entry;
}

Label* G1PreBarrierStubC2::continuation() {
  return &_continuation;
}

uint8_t G1PreBarrierStubC2::barrier_data() const {
  return _node->barrier_data();
}

void G1PreBarrierStubC2::preserve(Register reg) {
  const VMReg vm_reg = reg->as_VMReg();
  assert(vm_reg->is_Register(), "reg must be a general-purpose register");
  _preserve.Insert(OptoReg::as_OptoReg(vm_reg));
}

void G1PreBarrierStubC2::dont_preserve(Register reg) {
  VMReg vm_reg = reg->as_VMReg();
  assert(vm_reg->is_Register(), "reg must be a general-purpose register");
  do {
    _preserve.Remove(OptoReg::as_OptoReg(vm_reg));
    vm_reg = vm_reg->next();
  } while (vm_reg->is_Register() && !vm_reg->is_concrete());
}

bool G1PreBarrierStubC2::is_preserved(Register reg) const {
  const VMReg vm_reg = reg->as_VMReg();
  assert(vm_reg->is_Register(), "reg must be a general-purpose register");
  return _preserve.Member(OptoReg::as_OptoReg(vm_reg)) != 0;
}

const RegMask& G1PreBarrierStubC2::preserve_set() const {
  return _preserve;
}

void G1PreBarrierStubC2::initialize_registers(Register obj,
                                              Register pre_val,
                                              Register thread,
                                              Register tmp1,
                                              Register tmp2) {
  _obj = obj;
  _pre_val = pre_val;
  _thread = thread;
  _tmp1 = tmp1;
  _tmp2 = tmp2;
}

void G1PreBarrierStubC2::emit_code(MacroAssembler& masm) {
#if INCLUDE_ALL_GCS && defined(RISCV)
  masm.generate_c2_pre_barrier_stub(this);
#else
  ShouldNotReachHere();
#endif
}

// ---------------------------------------------------------------------------
// G1BarrierSetC2 — Parse-time & Mid-end Barrier Elision / Refinement
// ---------------------------------------------------------------------------

void* G1BarrierSetC2::create_barrier_state(Arena* comp_arena) {
  return new (comp_arena) G1BarrierSetC2State(comp_arena);
}

OptoReg::Name G1BarrierSetC2::refine_register(const Node* node, OptoReg::Name opto_reg) {
  if (!OptoReg::is_reg(opto_reg)) {
    return OptoReg::Bad;
  }
  const VMReg vm_reg = OptoReg::as_VMReg(opto_reg);
  if (vm_reg->is_Register() || vm_reg->is_FloatRegister()) {
    return OptoReg::Name(opto_reg & ~1);
  }
#ifdef RISCV
  if (vm_reg->is_VectorRegister()) {
    return OptoReg::Name(opto_reg & ~(VectorRegisterImpl::max_slots_per_register - 1));
  }
#endif
  return opto_reg;
}

bool G1BarrierSetC2::g1_can_remove_pre_barrier(GraphKit* kit,
                                               PhaseTransform* phase,
                                               Node* adr,
                                               BasicType bt,
                                               uint adr_idx) {
  intptr_t offset = 0;
  Node* base = AddPNode::Ideal_base_and_offset(adr, phase, offset);
  AllocateNode* alloc = AllocateNode::Ideal_allocation(base, phase);

  if (offset == Type::OffsetBot) {
    return false;
  }
  if (alloc == NULL) {
    return false;
  }

  intptr_t size_in_bytes = type2aelembytes(bt);
  Node* mem = kit->memory(adr_idx);

  for (int cnt = 0; cnt < 50; cnt++) {
    if (mem->is_Store()) {
      Node* st_adr = mem->in(MemNode::Address);
      intptr_t st_offset = 0;
      Node* st_base = AddPNode::Ideal_base_and_offset(st_adr, phase, st_offset);

      if (st_base == NULL) {
        break;
      }
      if (st_base == base && st_offset == offset) {
        break;
      }
      if (st_offset != offset && st_offset != Type::OffsetBot) {
        const int MAX_STORE = BytesPerLong;
        if (st_offset >= offset + size_in_bytes ||
            st_offset <= offset - MAX_STORE ||
            st_offset <= offset - mem->as_Store()->memory_size()) {
          mem = mem->in(MemNode::Memory);
          continue;
        }
      }
      if (st_base != base &&
          MemNode::detect_ptr_independence(base, alloc, st_base,
                                           AllocateNode::Ideal_allocation(st_base, phase),
                                           phase)) {
        mem = mem->in(MemNode::Memory);
        continue;
      }
    } else if (mem->is_Proj() && mem->in(0)->is_Initialize()) {
      InitializeNode* st_init = mem->in(0)->as_Initialize();
      AllocateNode* st_alloc = st_init->allocation();
      if (alloc == st_alloc) {
        Node* captured_store = st_init->find_captured_store(offset,
                                                            type2aelembytes(T_OBJECT),
                                                            phase);
        if (captured_store == NULL || captured_store == st_init->zero_memory()) {
          return true;
        }
      }
    }
    break;
  }
  return false;
}

bool G1BarrierSetC2::g1_can_remove_post_barrier(GraphKit* kit,
                                                PhaseTransform* phase,
                                                Node* store_ctrl,
                                                Node* adr) {
  intptr_t offset = 0;
  Node* base = AddPNode::Ideal_base_and_offset(adr, phase, offset);
  AllocateNode* alloc = AllocateNode::Ideal_allocation(base, phase);

  if (offset == Type::OffsetBot) {
    return false;
  }
  if (alloc == NULL) {
    return false;
  }

  Node* mem = store_ctrl;
  if (mem != NULL && mem->is_Proj() && mem->in(0)->is_Initialize()) {
    InitializeNode* st_init = mem->in(0)->as_Initialize();
    AllocateNode* st_alloc = st_init->allocation();
    if (alloc == st_alloc) {
      return true;
    }
  }
  return false;
}

uint8_t G1BarrierSetC2::get_store_barrier(GraphKit* kit,
                                          Node* obj,
                                          Node* adr,
                                          Node* val,
                                          uint adr_idx,
                                          BasicType bt) {
  assert(adr_idx != Compile::AliasIdxTop, "use other store_to_memory factory");
  Node* ctl = kit->control();

  bool can_remove_pre = g1_can_remove_pre_barrier(kit, &kit->gvn(), adr, bt, adr_idx);

  bool storing_null = (val != NULL && val->is_Con() && val->bottom_type() == TypePtr::NULL_PTR);
  bool can_remove_post = storing_null ||
    (GraphKit::use_ReduceInitialCardMarks() &&
     ((obj != NULL && obj == kit->just_allocated_object(ctl)) ||
      g1_can_remove_post_barrier(kit, &kit->gvn(), ctl, adr)));

  uint8_t barriers = 0;
  if (!can_remove_pre) {
    barriers |= G1C2BarrierPre;
  }
  if (!can_remove_post) {
    barriers |= G1C2BarrierPost;
  }
  return barriers;
}

void G1BarrierSetC2::eliminate_gc_barrier_data(Node* node) {
  if (node->is_LoadStore()) {
    node->as_LoadStore()->set_barrier_data(0);
  } else if (node->is_Mem()) {
    node->as_Mem()->set_barrier_data(0);
  }
}

bool G1BarrierSetC2::can_initialize_object(const StoreNode* store) {
  assert(store->Opcode() == Op_StoreP || store->Opcode() == Op_StoreN, "OOP store expected");
  return (MemNode::barrier_data(store) == 0) || GraphKit::use_ReduceInitialCardMarks();
}

static void refine_barrier_by_new_val_type(Node* n) {
  if (n->Opcode() != Op_StoreP && n->Opcode() != Op_StoreN) {
    return;
  }
  MemNode* store = n->as_Mem();
  const Node* newval = n->in(MemNode::ValueIn);
  if (newval == NULL) {
    return;
  }
  const Type* newval_bottom = newval->bottom_type();
  if (newval_bottom == Type::TOP) {
    return;
  }
  const TypePtr* newval_ptr = newval_bottom->make_ptr();
  if (newval_ptr == NULL) {
    assert(store->barrier_data() == 0, "non-OOP stores should have no barrier data");
    return;
  }
  TypePtr::PTR newval_type = newval_ptr->ptr();
  uint8_t barrier_data = store->barrier_data();
  if (!newval_bottom->isa_oopptr() &&
      !newval_bottom->isa_narrowoop() &&
      newval_type != TypePtr::Null) {
    assert(barrier_data == 0, "non-OOP stores should have no barrier data");
    return;
  }
  if (barrier_data == 0) {
    return;
  }
  if (newval_type == TypePtr::Null) {
    barrier_data &= ~G1C2BarrierPost;
    barrier_data &= ~G1C2BarrierPostNotNull;
  } else if (((barrier_data & G1C2BarrierPost) != 0) &&
             newval_type == TypePtr::NotNull) {
    barrier_data |= G1C2BarrierPostNotNull;
  }
  store->set_barrier_data(barrier_data);
}

void G1BarrierSetC2::expand_barriers(Compile* C, PhaseIterGVN& igvn) {
  ResourceMark rm;
  Arena* area = Thread::current()->resource_area();
  VectorSet visited(area);
  Node_List worklist(area);
  worklist.push(C->root());
  while (worklist.size() > 0) {
    Node* n = worklist.pop();
    if (visited.test_set(n->_idx)) {
      continue;
    }
    refine_barrier_by_new_val_type(n);
    for (uint j = 0; j < n->req(); j++) {
      Node* in = n->in(j);
      if (in != NULL) {
        worklist.push(in);
      }
    }
  }
}

uint G1BarrierSetC2::estimated_barrier_size(const Node* node) {
  uint8_t barrier_data = MemNode::barrier_data(node);
  uint nodes = 0;
  if ((barrier_data & G1C2BarrierPre) != 0) {
    // Only count the inlined fast-path test (AddP, LoadB, Cmp, Bool, If, IfProj);
    // the slow path is emitted out-of-line in the nmethod stub tail.
    nodes += 6;
  }
  if ((barrier_data & G1C2BarrierPost) != 0) {
    // JEP 522 + JEP 475 post-barrier inline instruction estimate:
    // card addr + xor/srli/beqz region check + optional null check + lb/bgez clean check + sb.
    nodes += 4 + 6 + (((barrier_data & G1C2BarrierPostNotNull) == 0) ? 4 : 0) + 4;
  }
  return nodes;
}

// ---------------------------------------------------------------------------
// G1BarrierSetC2 — Late Barrier Liveness & Dominator-Based Elision
// ---------------------------------------------------------------------------

static bool block_has_safepoint(const Block* block, uint from, uint to) {
  for (uint i = from; i < to; i++) {
    if (block->get_node(i)->is_MachSafePoint()) {
      return true;
    }
  }
  return false;
}

static bool block_has_safepoint(const Block* block) {
  return block_has_safepoint(block, 0, block->number_of_nodes());
}

static uint block_index(const Block* block, const Node* node) {
  for (uint j = 0; j < block->number_of_nodes(); ++j) {
    if (block->get_node(j) == node) {
      return j;
    }
  }
  ShouldNotReachHere();
  return 0;
}

static const Node* look_through_node(const Node* node) {
  while (node != NULL) {
    const Node* new_node = node;
    if (node->is_Mach()) {
      const MachNode* const node_mach = node->as_Mach();
      if (node_mach->ideal_Opcode() == Op_CheckCastPP) {
        new_node = node->in(1);
      }
      if (node_mach->is_SpillCopy()) {
        new_node = node->in(1);
      }
    }
    if (new_node == node || new_node == NULL) {
      break;
    }
    node = new_node;
  }
  return node;
}

static bool is_undefined_offset(intptr_t offset) {
  return offset == Type::OffsetTop;
}

static bool is_unknown_offset(intptr_t offset) {
  return offset == Type::OffsetBot;
}

static bool is_concrete_offset(intptr_t offset) {
  return !is_undefined_offset(offset) && !is_unknown_offset(offset);
}

static const Node* get_base_and_offset(const MachNode* mach, intptr_t& offset) {
  const TypePtr* adr_type = NULL;
  offset = 0;
  const Node* base = mach->get_base_and_disp(offset, adr_type);

  if (base == NULL || base == NodeSentinel) {
    return NULL;
  }

  if (offset == 0 && base->is_Mach() && base->as_Mach()->ideal_Opcode() == Op_AddP) {
    const TypeOopPtr* oopptr = base->bottom_type()->isa_oopptr();
    if (oopptr == NULL) {
      return NULL;
    }
    offset = oopptr->offset();
    base = base->in(AddPNode::Base);
    if (base == NULL) {
      return NULL;
    }
  }

  if (is_undefined_offset(offset) || (is_concrete_offset(offset) && offset < 0)) {
    return NULL;
  }

  return look_through_node(base);
}

static bool is_array_allocation(const Node* phi) {
  assert(phi->is_Phi(), "precondition");
  const Node* current = phi;
  while (true) {
    const Node* next = NULL;
    for (DUIterator_Fast imax, i = current->fast_outs(imax); i < imax; i++) {
      Node* out = current->fast_out(i);
      if (!out->is_Mach()) {
        continue;
      }
      const MachNode* succ = out->as_Mach();
      if (succ->ideal_Opcode() == Op_CheckCastPP) {
        if (succ->bottom_type()->isa_aryptr() != NULL) {
          return true;
        }
        next = succ;
      } else if (succ->is_SpillCopy() && next == NULL) {
        next = succ;
      }
    }
    if (next == NULL) {
      return false;
    }
    current = next;
  }
}

bool G1BarrierSetC2::is_allocation(const Node* node) {
  assert(node->is_Phi(), "expected phi node");
  if (node->req() != 3) {
    return false;
  }
  const Node* const fast_node = node->in(2);
  if (fast_node == NULL || !fast_node->is_Mach()) {
    return false;
  }
  const MachNode* const fast_mach = fast_node->as_Mach();
  if (fast_mach->ideal_Opcode() != Op_LoadP) {
    return false;
  }
  intptr_t offset = 0;
  const Node* const base = get_base_and_offset(fast_mach, offset);
  if (base == NULL || !base->is_Mach() || !is_concrete_offset(offset)) {
    return false;
  }
  const MachNode* const base_mach = base->as_Mach();
  if (base_mach->ideal_Opcode() != Op_ThreadLocal) {
    return false;
  }
  return offset == in_bytes(JavaThread::tlab_top_offset());
}

void G1BarrierSetC2::elide_dominated_barrier(MachNode* mach) {
  uint8_t barrier_data = mach->barrier_data();
  barrier_data &= ~G1C2BarrierPre;
  if (GraphKit::use_ReduceInitialCardMarks()) {
    barrier_data &= ~G1C2BarrierPost;
    barrier_data &= ~G1C2BarrierPostNotNull;
  }
  mach->set_barrier_data(barrier_data);
}

void G1BarrierSetC2::elide_dominated_barriers(const Node_List& accesses,
                                              const Node_List& access_dominators) {
  Compile* const C = Compile::current();
  PhaseCFG* const cfg = C->cfg();

  for (uint i = 0; i < accesses.size(); i++) {
    MachNode* const access = accesses.at(i)->as_Mach();
    intptr_t access_offset = 0;
    const Node* const access_obj = get_base_and_offset(access, access_offset);
    if (access_obj == NULL) {
      continue;
    }
    Block* const access_block = cfg->get_block_for_node(access);
    const uint access_index = block_index(access_block, access);

    for (uint j = 0; j < access_dominators.size(); j++) {
      const Node* const mem = access_dominators.at(j);
      if (mem->is_Phi()) {
        assert(is_allocation(mem), "expected allocation phi node");
        if (mem != access_obj) {
          continue;
        }
        if (is_unknown_offset(access_offset) && !is_array_allocation(mem)) {
          continue;
        }
      } else {
        const MachNode* const mem_mach = mem->as_Mach();
        intptr_t mem_offset = 0;
        const Node* const mem_obj = get_base_and_offset(mem_mach, mem_offset);
        if (mem_obj == NULL ||
            !is_concrete_offset(access_offset) ||
            !is_concrete_offset(mem_offset)) {
          continue;
        }
        if (mem_obj != access_obj || mem_offset != access_offset) {
          continue;
        }
      }

      Block* mem_block = cfg->get_block_for_node(mem);
      const uint mem_index = block_index(mem_block, mem);

      if (access_block == mem_block) {
        if (mem_index < access_index && !block_has_safepoint(mem_block, mem_index + 1, access_index)) {
          elide_dominated_barrier(access);
        }
      } else if (mem_block->dominates(access_block)) {
        ResourceMark rm;
        Arena* area = Thread::current()->resource_area();
        Block_List stack;
        VectorSet visited(area);
        stack.push(access_block);
        bool safepoint_found = block_has_safepoint(access_block);
        while (!safepoint_found && stack.size() > 0) {
          const Block* const block = stack.pop();
          if (visited.test_set(block->_pre_order)) {
            continue;
          }
          if (block_has_safepoint(block)) {
            safepoint_found = true;
            break;
          }
          if (block == mem_block) {
            continue;
          }
          for (uint p = 1; p < block->num_preds(); ++p) {
            Block* const pred = cfg->get_block_for_node(block->pred(p));
            stack.push(pred);
          }
        }
        if (!safepoint_found) {
          elide_dominated_barrier(access);
        }
      }
    }
  }
}

void G1BarrierSetC2::analyze_dominating_barriers() {
  ResourceMark rm;
  Arena* area = Thread::current()->resource_area();
  PhaseCFG* const cfg = Compile::current()->cfg();

  Node_List accesses(area);
  Node_List allocations(area);
  for (uint i = 0; i < cfg->number_of_blocks(); ++i) {
    const Block* const block = cfg->get_block(i);
    for (uint j = 0; j < block->number_of_nodes(); ++j) {
      Node* const node = block->get_node(j);
      if (node->is_Phi()) {
        if (is_allocation(node)) {
          allocations.push(node);
        }
        continue;
      } else if (!node->is_Mach()) {
        continue;
      }

      MachNode* const mach = node->as_Mach();
      switch (mach->ideal_Opcode()) {
      case Op_StoreP:
      case Op_StoreN:
      case Op_CompareAndSwapP:
      case Op_GetAndSetP:
      case Op_CompareAndSwapN:
      case Op_GetAndSetN:
        if (mach->barrier_data() != 0) {
          accesses.push(mach);
        }
        break;
      default:
        break;
      }
    }
  }

  elide_dominated_barriers(accesses, allocations);
}

void G1BarrierSetC2::compute_liveness_at_stubs() {
  ResourceMark rm;
  Compile* const C = Compile::current();
  Arena* const A = Thread::current()->resource_area();
  PhaseCFG* const cfg = C->cfg();
  PhaseRegAlloc* const regalloc = C->regalloc();
  const uint nblocks = cfg->number_of_blocks();
  RegMask* const live = NEW_ARENA_ARRAY(A, RegMask, nblocks);
  G1BarrierSetC2State* const bs_state = barrier_set_state();
  Block_List worklist;

  for (uint i = 0; i < nblocks; ++i) {
    new ((void*)(live + i)) RegMask();
    worklist.push(cfg->get_block(i));
  }

  while (worklist.size() > 0) {
    const Block* const block = worklist.pop();
    RegMask& old_live = live[block->_pre_order];
    RegMask new_live;

    for (uint i = 0; i < block->_num_succs; i++) {
      const uint succ_id = block->_succs[i]->_pre_order;
      new_live.OR(live[succ_id]);
    }

    for (int i = block->number_of_nodes() - 1; i >= 0; --i) {
      const Node* const node = block->get_node(i);

      // Record live-out registers at each G1 pre-barrier MachNode.
      RegMask* const regs = bs_state->live(node);
      if (regs != NULL) {
        regs->OR(new_live);
      }

      // Remove def bits (including MachProj kills/fat_projs if any)
      const OptoReg::Name first_def = refine_register(node, regalloc->get_reg_first(node));
      const OptoReg::Name second_def = refine_register(node, regalloc->get_reg_second(node));
      if (first_def != OptoReg::Bad) {
        new_live.Remove(first_def);
      }
      if (second_def != OptoReg::Bad) {
        new_live.Remove(second_def);
      }

      // Add use bits
      for (uint j = 1; j < node->req(); ++j) {
        const Node* const use = node->in(j);
        if (use == NULL) {
          continue;
        }
        const OptoReg::Name first_use = refine_register(use, regalloc->get_reg_first(use));
        const OptoReg::Name second_use = refine_register(use, regalloc->get_reg_second(use));
        if (first_use != OptoReg::Bad) {
          new_live.Insert(first_use);
        }
        if (second_use != OptoReg::Bad) {
          new_live.Insert(second_use);
        }
      }
    }

    new_live.SUBTRACT(old_live);
    if (new_live.is_NotEmpty()) {
      old_live.OR(new_live);
      for (uint i = 1; i < block->num_preds(); ++i) {
        Block* const pred = cfg->get_block_for_node(block->pred(i));
        worklist.push(pred);
      }
    }
  }
}

void G1BarrierSetC2::late_barrier_analysis() {
  compute_liveness_at_stubs();
  analyze_dominating_barriers();
}

int G1BarrierSetC2::estimate_stub_size() {
  PhaseCFG* const cfg = Compile::current()->cfg();
  if (cfg == NULL) {
    return 0;
  }
  int pre_barriers = 0;
  for (uint i = 0; i < cfg->number_of_blocks(); ++i) {
    const Block* const block = cfg->get_block(i);
    for (uint j = 0; j < block->number_of_nodes(); ++j) {
      const Node* const n = block->get_node(j);
      if (n->is_Mach() && G1PreBarrierStubC2::needs_barrier(n->as_Mach())) {
        pre_barriers++;
      }
    }
  }
  return pre_barriers * 112;
}

void G1BarrierSetC2::emit_stubs(CodeBuffer& cb) {
  Compile* const C = Compile::current();
  MacroAssembler masm(&cb);
  GrowableArray<G1PreBarrierStubC2*>* const stubs = barrier_set_state()->stubs();
  for (int i = 0; i < stubs->length(); i++) {
    cb.insts()->maybe_expand_to_ensure_remaining(Compile::MAX_inst_size);
    if ((cb.blob() == NULL) || (!CompileBroker::should_compile_new_jobs())) {
      C->record_failure("CodeCache is full");
      return;
    }
    stubs->at(i)->emit_code(masm);
  }
}

#ifndef PRODUCT
void G1BarrierSetC2::dump_barrier_data(const MachNode* mach, outputStream* st) {
  if ((mach->barrier_data() & G1C2BarrierPre) != 0) {
    st->print("pre ");
  }
  if ((mach->barrier_data() & G1C2BarrierPost) != 0) {
    st->print("post ");
  }
  if ((mach->barrier_data() & G1C2BarrierPostNotNull) != 0) {
    st->print("notnull ");
  }
}
#endif
