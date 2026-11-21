/*
 * Copyright (c) 2024, 2026, Oracle and/or its affiliates. All rights reserved.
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
#include "memory/allocation.inline.hpp"
#include "opto/addnode.hpp"
#include "opto/callnode.hpp"
#include "opto/connode.hpp"
#include "opto/divnode.hpp"
#include "opto/loopnode.hpp"
#include "opto/matcher.hpp"
#include "opto/memnode.hpp"
#include "opto/mulnode.hpp"
#include "opto/opcodes.hpp"
#include "opto/phaseX.hpp"
#include "opto/rootnode.hpp"
#include "opto/subnode.hpp"
#include "opto/vectorization.hpp"
#include "opto/vectornode.hpp"

static inline bool is_integral_type(BasicType t) {
  return is_subword_type(t) || t == T_INT || t == T_LONG;
}

bool VLoop::check_preconditions() {
  VStatus status = check_preconditions_helper();
  if (!status.is_success()) {
#ifndef PRODUCT
    if (is_trace_preconditions()) {
      tty->print_cr("\nVLoop::check_preconditions: failed: %s", status.failure_reason());
      _lpt->dump_head();
    }
#endif
    return false;
  }
  return true;
}

VStatus VLoop::check_preconditions_helper() {
  // Verify that the loop is a valid inner CountedLoop (normal or main).
  if (!_lpt->is_inner()) {
    return VStatus::make_failure("not inner loop");
  }
  if (!_lpt->is_counted()) {
    return VStatus::make_failure("not counted loop");
  }

  _cl = _lpt->_head->as_CountedLoop();

  if (!_cl->is_valid_counted_loop()) {
    return VStatus::make_failure("not valid counted loop");
  }
  if (!_cl->is_main_loop() && !_cl->is_normal_loop()) {
    return VStatus::make_failure("not main or normal loop");
  }
  if (_cl->is_vectorized_loop()) {
    return VStatus::make_failure("already vectorized this loop");
  }

  // Only unit or constant small strides are supported
  int stride = _cl->stride_con();
  if (stride == 0) {
    return VStatus::make_failure("stride is zero");
  }
  if (ABS(stride) > 2 * MaxVectorSize) {
    return VStatus::make_failure("stride too large");
  }

  // Must have valid loop exit and phi
  _cl_exit = _cl->loopexit();
  if (_cl_exit == nullptr) {
    return VStatus::make_failure("no loop exit");
  }
  _iv = _cl->phi()->as_Phi();
  if (_iv == nullptr) {
    return VStatus::make_failure("no iv phi");
  }

  // Check for calls in the loop
  if (_lpt->_has_call) {
    return VStatus::make_failure("calls in loop not allowed");
  }

  // Find pre-loop end if needed (e.g., for alignment or subword max vector)
  if (_cl->is_main_loop()) {
    _pre_loop_end = _cl->find_pre_loop_end();
    if (_pre_loop_end != nullptr) {
      Node* pre_opaq1 = _pre_loop_end->limit();
      if (pre_opaq1 == nullptr || pre_opaq1->Opcode() != Op_Opaque1 ||
          ((Opaque1Node*)pre_opaq1)->original_loop_limit() == nullptr ||
          _phase->igvn().type(((Opaque1Node*)pre_opaq1)->original_loop_limit()) == Type::TOP) {
        _pre_loop_end = nullptr;
      }
    }
    if (vectors_should_be_aligned() && _pre_loop_end == nullptr) {
      return VStatus::make_failure("AlignVector needs pre-loop");
    }
  } else if (vectors_should_be_aligned() && !_allow_cfg) {
    // Normal loop cannot align vectors using pre-loop
    return VStatus::make_failure("AlignVector needs main-loop with pre-loop");
  }

  // Populate _in_bb with all nodes in _lpt->_body that have control in _lpt
  for (uint i = 0; i < _lpt->_body.size(); i++) {
    Node* n = _lpt->_body.at(i);
    if (n->outcnt() > 0 && n->is_CFG()) {
      // Control node
      _in_bb.set(n->_idx);
    } else if (n->outcnt() > 0 && _phase->ctrl_is_member(_lpt, n)) {
      _in_bb.set(n->_idx);
    }
  }

  return VStatus::make_success();
}

bool VLoopAnalyzer::setup_submodules() {
  VStatus status = setup_submodules_helper();
  if (!status.is_success()) {
#ifndef PRODUCT
    if (_vloop.is_trace_loop_analyzer()) {
      tty->print_cr("\nVLoopAnalyzer::setup_submodules: failed: %s", status.failure_reason());
      _vloop.lpt()->dump_head();
    }
#endif
    return false;
  }
  return true;
}

VStatus VLoopAnalyzer::setup_submodules_helper() {
  // 1. Find memory slices
  VStatus status1 = _memory_slices.find_memory_slices();
  if (!status1.is_success()) {
    return status1;
  }
  if (_memory_slices.heads().is_empty()) {
    // Wait: What if a loop only has loads (no stores -> no memory Phis) and reductions?
    // If there are neither memory slices nor reductions, we check later when constructing body.
  }

  // 2. Construct loop body
  VStatus status2 = _body.construct();
  if (!status2.is_success()) {
    return status2;
  }

  // 3. Mark reductions in loop
  if (SuperWordReductions) {
    _reductions.mark_reductions();
  }

  // 4. Compute vector element types
  _types.compute_vector_element_type();

  // 5. Compute VPointers for all MemNodes in loop
  _vpointers.compute_vpointers();

  // 6. Construct dependency graph (data + memory edges)
  VStatus status6 = _dependency_graph.construct();
  if (!status6.is_success()) {
    return status6;
  }

  return VStatus::make_success();
}

bool VLoopAnalyzer::has_zero_cost(Node* s) const {
  if (s->is_AddP() || s->is_Phi() || s->is_CFG() || s->is_Con()) {
    return true;
  }
  if (s == _vloop.cl()->incr() ||
      s == _vloop.cl_exit()->cmp_node() ||
      s == _vloop.cl_exit()->in(CountedLoopEndNode::TestValue)) {
    return true;
  }
  return cost_for_scalar_node(s->Opcode()) == 0.0f;
}

float VLoopAnalyzer::cost_for_scalar_node(int opcode) const {
  switch (opcode) {
    case Op_ConI:
    case Op_ConL:
    case Op_ConF:
    case Op_ConD:
    case Op_ConP:
    case Op_ConN:
    case Op_Phi:
    case Op_CountedLoop:
    case Op_CountedLoopEnd:
    case Op_IfTrue:
    case Op_IfFalse:
    case Op_SafePoint:
      return 0.0f;
    default:
      return 1.0f;
  }
}

float VLoopAnalyzer::cost_for_vector_node(int opcode, int vlen, BasicType bt) const {
  assert(vlen > 1, "must be vector length > 1");
  return 1.0f;
}

float VLoopAnalyzer::cost_for_vector_reduction_node(int opcode, int vlen, BasicType bt, bool requires_strict_order) const {
  assert(vlen > 1, "must be vector length > 1");
  if (requires_strict_order) {
    return (float)(exact_log2(vlen) + 1);
  }
  return (float)exact_log2(vlen);
}

float VLoopAnalyzer::cost_for_scalar_loop() const {
  float total_cost = 0.0f;
  const GrowableArray<Node*>& body = _body.body();
  for (int i = 0; i < body.length(); i++) {
    Node* n = body.at(i);
    if (has_zero_cost(n)) {
      continue;
    }
    float c = cost_for_scalar_node(n->Opcode());
    total_cost += c;
#ifndef PRODUCT
    if (_vloop.is_trace_cost_verbose()) {
      tty->print("  scalar_cost = %.2f: ", c);
      n->dump();
    }
#endif
  }
#ifndef PRODUCT
  if (_vloop.is_trace_cost()) {
    tty->print_cr("VLoopAnalyzer::cost_for_scalar_loop: total_cost = %.2f", total_cost);
  }
#endif
  return total_cost;
}

// ------------------------------ VLoopMemorySlices ------------------------------

VStatus VLoopMemorySlices::find_memory_slices() {
  ResourceMark rm;
  Compile* C = _vloop.phase()->C;
  CountedLoopNode* cl = _vloop.cl();

  // Find all memory Phis at the loop head
  for (DUIterator_Fast imax, i = cl->fast_outs(imax); i < imax; i++) {
    Node* n = cl->fast_out(i);
    if (n->is_memory_phi()) {
      PhiNode* head = n->as_Phi();
      if (head->adr_type() == TypePtr::BOTTOM) {
        Node* tail = head->in(LoopNode::LoopBackControl);
        if (tail != head->in(LoopNode::EntryControl) && _vloop.in_bb(tail)) {
          return VStatus::make_failure("With bottom memory phi, cannot vectorize if memory is modified in loop");
        }
        continue;
      }
      Node* tail = head->in(LoopNode::LoopBackControl);
      if (tail == nullptr || tail->is_top()) {
        return VStatus::make_failure("Broken memory phi tail");
      }
      if (!_vloop.in_bb(tail)) {
        // Memory slice is not modified in the loop
        continue;
      }
      int alias_idx = C->get_alias_index(head->adr_type());
      if (_heads.at(alias_idx) != nullptr) {
        return VStatus::make_failure("Multiple memory phis with same alias_idx in loop");
      }

      // Walk the memory chain from tail back to head to verify that every node on the chain
      // is a valid StoreNode in the loop on the same memory slice without side branches or cycles.
      const Node_List& body = _vloop.lpt()->_body;
      uint max_steps = body.size() + 1;
      uint steps = 0;
      uint store_count_on_chain = 0;
      Node* curr = tail;
      while (curr != head) {
        if (++steps > max_steps) {
          return VStatus::make_failure("Cycle in memory slice chain");
        }
        if (curr == nullptr || !_vloop.in_bb(curr) || !curr->is_Mem() || !curr->is_Store()) {
          return VStatus::make_failure("Non-store node in memory slice chain");
        }
        if (C->get_alias_index(curr->adr_type()) != alias_idx) {
          return VStatus::make_failure("Mismatched alias_idx in memory slice chain");
        }
        // Check that all uses of curr inside the loop are MemNodes (or head / MergeMem if curr == tail)
        for (DUIterator_Fast umax, u = curr->fast_outs(umax); u < umax; u++) {
          Node* user = curr->fast_out(u);
          if (_vloop.in_bb(user)) {
            if (curr == tail) {
              if (!user->is_Mem() && user != head && !user->is_MergeMem()) {
                return VStatus::make_failure("Unexpected loop user of memory slice tail");
              }
            } else {
              if (!user->is_Mem()) {
                return VStatus::make_failure("Unexpected loop user of memory slice store");
              }
            }
          }
        }
        store_count_on_chain++;
        curr = curr->in(MemNode::Memory);
      }

      // Verify that all StoreNodes in the loop body with this alias_idx are on the chain
      uint total_stores_in_slice = 0;
      for (uint k = 0; k < body.size(); k++) {
        Node* bn = body.at(k);
        if (_vloop.in_bb(bn) && bn->is_Mem() && bn->is_Store() &&
            C->get_alias_index(bn->adr_type()) == alias_idx) {
          total_stores_in_slice++;
        }
      }
      if (total_stores_in_slice != store_count_on_chain) {
        return VStatus::make_failure("Disconnected store in memory slice");
      }

      _heads.at_put(alias_idx, head);
      _inputs.at_put(alias_idx, head);
    }
  }

  // Check all memory operations in the loop body:
  // - For read-only slices (_heads.at(alias_idx) == nullptr), record their incoming memory state in _inputs.at(alias_idx).
  // - For modified slices (_heads.at(alias_idx) != nullptr), verify that all memory inputs are inside the loop.
  const Node_List& body = _vloop.lpt()->_body;
  for (uint i = 0; i < body.size(); i++) {
    Node* n = body.at(i);
    if (_vloop.in_bb(n) && n->is_Mem()) {
      Node* mem_in = n->in(MemNode::Memory);
      if (mem_in == nullptr || mem_in->is_top()) {
        return VStatus::make_failure("Broken memory input in loop");
      }
      int alias_idx = C->get_alias_index(n->adr_type());
      if (_heads.at(alias_idx) == nullptr) {
        if (!n->is_Load()) {
          return VStatus::make_failure("Non-load memory op in loop without memory phi");
        }
        if (_inputs.at(alias_idx) == nullptr) {
          _inputs.at_put(alias_idx, mem_in);
        } else if (_inputs.at(alias_idx) != mem_in) {
          return VStatus::make_failure("Multiple memory inputs for same read-only alias_idx in loop");
        }
      } else {
        if (!_vloop.in_bb(mem_in)) {
          return VStatus::make_failure("Memory op on modified slice has input outside loop");
        }
      }
    }
  }

#ifndef PRODUCT
  if (_vloop.is_trace_memory_slices()) {
    tty->print_cr("\nVLoopMemorySlices::find_memory_slices:");
    for (int i = 0; i < _heads.length(); i++) {
      if (_heads.at(i) != nullptr || _inputs.at(i) != nullptr) {
        tty->print("  slice alias_idx=%d: head = ", i);
        if (_heads.at(i) != nullptr) {
          _heads.at(i)->dump();
        } else {
          tty->print_cr("nullptr (read-only)");
        }
        tty->print("                     input = ");
        _inputs.at(i)->dump();
      }
    }
  }
#endif

  return VStatus::make_success();
}

void VLoopMemorySlices::inputs_in_loop_Watched(Unique_Node_List& memory_nodes) const {
  const Node_List& body = _vloop.lpt()->_body;
  for (uint i = 0; i < body.size(); i++) {
    Node* n = body.at(i);
    if (_vloop.in_bb(n) && n->is_Mem()) {
      Node* mem = n->in(MemNode::Memory);
      if (mem != nullptr) {
        memory_nodes.push(mem);
      }
    }
  }
}

void VLoopMemorySlices::get_slice_in_reverse_order(PhiNode* head, Node* tail, GrowableArray<MemNode*>& slice) const {
  assert(head != nullptr && _vloop.in_bb(head), "must have valid head in loop");
  assert(_vloop.in_bb(tail), "must have valid tail in loop");

  // Follow the chain of memory nodes from tail back to head:
  Node* n = tail;
  while (n != head) {
    assert(_vloop.in_bb(n) && n->is_Mem(), "only MemNodes expected in memory slice chain");
    MemNode* mem = n->as_Mem();

    // Collect any LoadNodes attached to this memory state FIRST, because in
    // forward program order they execute AFTER mem (so in reverse order they precede mem).
    for (DUIterator_Fast imax, i = mem->fast_outs(imax); i < imax; i++) {
      Node* u = mem->fast_out(i);
      if (_vloop.in_bb(u) && u->is_Load()) {
        slice.push(u->as_Load());
      }
    }

    slice.push(mem);

    n = mem->in(MemNode::Memory);
  }

  // Also collect any LoadNodes attached directly to head (the memory Phi)
  for (DUIterator_Fast imax, i = head->fast_outs(imax); i < imax; i++) {
    Node* u = head->fast_out(i);
    if (_vloop.in_bb(u) && u->is_Load()) {
      slice.push(u->as_Load());
    }
  }
}

bool VLoopMemorySlices::same_memory_slice(MemNode* n1, MemNode* n2) const {
  Compile* C = _vloop.phase()->C;
  return C->get_alias_index(n1->adr_type()) == C->get_alias_index(n2->adr_type());
}

// ------------------------------ VLoopBody ------------------------------

const char* VLoopBody::FAILURE_NODE_NOT_ALLOWED = "Node in loop not allowed";
const char* VLoopBody::FAILURE_CTRL_NOT_ALLOWED = "Control flow in loop not allowed";
const char* VLoopBody::FAILURE_UNEXPECTED_CTRL  = "Unexpected control node in loop";

VStatus VLoopBody::construct() {
  ResourceMark rm;
  const Node_List& lpt_body = _vloop.lpt()->_body;
  CountedLoopNode* cl = _vloop.cl();
  CountedLoopEndNode* cl_exit = _vloop.cl_exit();
  Node* back_ctrl = cl->back_control();

  for (uint i = 0; i < lpt_body.size(); i++) {
    Node* n = lpt_body.at(i);
    if (!_vloop.in_bb(n)) {
      continue;
    }

    if (n->is_Catch() || n->is_CatchProj() || n->is_Allocate() ||
        n->is_Lock() || n->is_Unlock() || n->Opcode() == Op_SCMemProj || n->is_LoadStore()) {
      return VStatus::make_failure(FAILURE_NODE_NOT_ALLOWED);
    }

    if ((n->is_Load() && n->as_Load()->is_acquire()) ||
        (n->is_Store() && n->as_Store()->is_release())) {
      return VStatus::make_failure(FAILURE_NODE_NOT_ALLOWED);
    }

    if (n->is_Phi() && n->in(0) != cl) {
      return VStatus::make_failure(FAILURE_CTRL_NOT_ALLOWED);
    }

    if (n->is_CFG()) {
      if (n != cl &&
          n != cl_exit &&
          n != back_ctrl &&
          !(n->Opcode() == Op_SafePoint && !_vloop.lpt()->_has_call)) {
        if (!_vloop.allow_cfg()) {
          return VStatus::make_failure(FAILURE_CTRL_NOT_ALLOWED);
        }
      }
    }

    int idx = _body.append(n);
    _bb_idx.at_put_grow(n->_idx, idx, -1);
  }

#ifndef PRODUCT
  if (_vloop.is_trace_body()) {
    print();
  }
#endif

  return VStatus::make_success();
}

#ifndef PRODUCT
void VLoopBody::print() const {
  tty->print_cr("\nVLoopBody::print:");
  for (int i = 0; i < _body.length(); i++) {
    tty->print("  body[%d]: ", i);
    _body.at(i)->dump();
  }
}
#endif

// ------------------------------ VLoopReductions ------------------------------

void VLoopReductions::mark_reductions() {
  ResourceMark rm;
  Node_Stack stack(64);
  VectorSet visited;

  CountedLoopNode* cl = _vloop.cl();
  PhiNode* iv = _vloop.iv();

  // Check each data Phi at the loop head (excluding iv)
  for (DUIterator_Fast imax, i = cl->fast_outs(imax); i < imax; i++) {
    Node* n = cl->fast_out(i);
    if (!n->is_Phi() || n == iv || n->is_memory_phi()) {
      continue;
    }
    PhiNode* phi = n->as_Phi();
    Node* tail = phi->in(LoopNode::LoopBackControl);
    if (tail == nullptr || !_vloop.in_bb(tail) || !is_reduction_operator(tail->Opcode())) {
      continue;
    }

    // Walk along the reduction chain from phi to tail:
    // Every node on the path must have the same reduction opcode, and only 1 use inside the loop
    // (except the tail which is used by the phi, and may have uses outside the loop).
    stack.clear();
    visited.clear();
    if (in_reduction_cycle(_vloop, phi, tail, stack, visited)) {
      // Verify that all nodes on the path have the same opcode as tail, and no other uses in loop
      bool valid = true;
      int red_opc = tail->Opcode();
      for (uint k = 0; k < stack.size(); k++) {
        Node* r = stack.node_at(k);
        if (r->Opcode() != red_opc) {
          valid = false;
          break;
        }
        // Check uses of r inside the loop:
        // If r != tail, it must have exactly 1 use (the next reduction node on stack).
        // If r == tail, its only use inside the loop must be phi.
        for (DUIterator_Fast umax, u = r->fast_outs(umax); u < umax; u++) {
          Node* user = r->fast_out(u);
          if (_vloop.in_bb(user)) {
            if (r == tail && user != phi) {
              valid = false;
              break;
            }
            if (r != tail && (k + 1 >= stack.size() || user != stack.node_at(k + 1))) {
              valid = false;
              break;
            }
          }
        }
        if (!valid) break;
      }

      if (valid && stack.size() > 0) {
        for (uint k = 0; k < stack.size(); k++) {
          Node* r = stack.node_at(k);
          Node* prev = (k == 0) ? (Node*)phi : stack.node_at(k - 1);
          // Canonicalize reduction chain predecessor to input 1 and vector input to input 2
          if (r->in(2) == prev && r->in(1) != prev) {
            r->swap_edges(1, 2);
          }
          _loop_reductions.set(r->_idx);
        }
      }
    }
  }
}

bool VLoopReductions::is_reduction_operator(int opc) {
  switch (opc) {
    case Op_AddI:
    case Op_AddL:
    case Op_AddF:
    case Op_AddD:
    case Op_MulI:
    case Op_MulL:
    case Op_MulF:
    case Op_MulD:
    case Op_MinI:
    case Op_MaxI:
    case Op_AndI:
    case Op_AndL:
    case Op_OrI:
    case Op_OrL:
    case Op_XorI:
    case Op_XorL:
      return true;
    default:
      return false;
  }
}

Node* VLoopReductions::find_phi_for_reduction(Node* n) {
  while (!n->is_Phi()) {
    if (n->req() < 2) return nullptr;
    n = n->in(1);
  }
  return n;
}

static bool search_reduction_path_to_phi(const VLoop& vloop, const Node* phi, const Node* tail,
                                         Node* cur, int depth, Node_Stack& stack, VectorSet& visited) {
  if (depth >= 256) {
    return false;
  }
  if (!vloop.in_bb(cur) || cur->Opcode() != tail->Opcode()) {
    return false;
  }
  if (visited.test_set(cur->_idx)) {
    return false;
  }
  // If cur != tail, it must have only 1 use (the next reduction node on the chain).
  if (cur != tail && cur->outcnt() != 1) {
    return false;
  }

  for (uint i = 1; i <= 2; i++) {
    Node* in_n = cur->in(i);
    if (in_n == phi) {
      stack.push(cur, i);
      return true;
    }
    if (in_n != nullptr && search_reduction_path_to_phi(vloop, phi, tail, in_n, depth + 1, stack, visited)) {
      stack.push(cur, i);
      return true;
    }
  }
  return false;
}

bool VLoopReductions::in_reduction_cycle(const VLoop& vloop, const Node* phi, const Node* tail,
                                         Node_Stack& stack, VectorSet& visited) {
  return search_reduction_path_to_phi(vloop, phi, tail, const_cast<Node*>(tail), 0, stack, visited);
}

// ------------------------------ VLoopTypes ------------------------------

void VLoopTypes::compute_vector_element_type() {
  const GrowableArray<Node*>& body = _body.body();

  // Reserve space and set initial container_type for all nodes in body
  for (int i = 0; i < body.length(); i++) {
    Node* n = body.at(i);
    set_velt_type(n, container_type(n));
  }

  // Propagate narrow integer types (byte, short, char, boolean) backwards from stores/shifts
  // through integer arithmetic operations when safe.
  bool changed = true;
  while (changed) {
    changed = false;
    for (int i = body.length() - 1; i >= 0; i--) {
      Node* n = body.at(i);
      if (n->is_Store() || n->is_Load() || n->is_Phi()) {
        continue;
      }
      const Type* vt = velt_type(n);
      BasicType bt = vt->array_element_basic_type();
      if (!is_integral_type(bt)) {
        continue;
      }

      // Check if all uses of n in the loop expect a narrower subword type
      const Type* narrowest_use_type = nullptr;
      bool all_uses_agree = true;
      for (DUIterator_Fast imax, u = n->fast_outs(imax); u < imax; u++) {
        Node* use = n->fast_out(u);
        if (!_vloop.in_bb(use)) {
          all_uses_agree = false;
          break;
        }
        // Only value input of Store (not Address) can propagate narrow type
        if (use->is_Mem() && (use->is_Load() || use->in(MemNode::ValueIn) != n)) {
          all_uses_agree = false;
          break;
        }
        // Shift count input of a shift operation cannot receive narrow subword type propagation
        if (VectorNode::is_shift(use) && use->in(2) == n) {
          all_uses_agree = false;
          break;
        }
        const Type* use_vt = velt_type(use);
        BasicType use_bt = use_vt->array_element_basic_type();
        if (!is_velt_basic_type_compatible_use_def(use, n, use_bt)) {
          all_uses_agree = false;
          break;
        }
        if (narrowest_use_type == nullptr) {
          narrowest_use_type = use_vt;
        } else if (type2aelembytes(use_bt) != type2aelembytes(narrowest_use_type->array_element_basic_type())) {
          all_uses_agree = false;
          break;
        }
      }

      if (all_uses_agree && narrowest_use_type != nullptr &&
          type2aelembytes(narrowest_use_type->array_element_basic_type()) < type2aelembytes(bt)) {
        const Type* new_vt = narrowest_use_type;
        if (VectorNode::is_shift(n)) {
          Node* load = n->in(1);
          if (load != nullptr && load->is_Load() && _vloop.in_bb(load) &&
              type2aelembytes(velt_type(load)->array_element_basic_type()) ==
              type2aelembytes(narrowest_use_type->array_element_basic_type())) {
            new_vt = velt_type(load);
          } else if (n->Opcode() != Op_LShiftI) {
            new_vt = TypeInt::INT;
          }
        }
        if (type2aelembytes(new_vt->array_element_basic_type()) < type2aelembytes(bt)) {
          set_velt_type(n, new_vt);
          changed = true;
        }
      }
    }
  }

#ifndef PRODUCT
  if (_vloop.is_trace_types()) {
    print();
  }
#endif
}

const Type* VLoopTypes::container_type(Node* n) const {
  if (n->is_Mem()) {
    BasicType bt = n->as_Mem()->memory_type();
    if (n->is_Store() && (bt == T_CHAR)) {
      // Use T_SHORT type instead of T_CHAR for stored values because any
      // preceding arithmetic operation extends values to signed Int.
      bt = T_SHORT;
    }
    if (n->Opcode() == Op_LoadUB) {
      // Adjust type for unsigned byte loads, it is important for right shifts.
      // T_BOOLEAN is used because there is no basic type representing type
      // TypeInt::UBYTE. Use of T_BOOLEAN for vectors is fine because only
      // size (one byte) and sign is important.
      bt = T_BOOLEAN;
    }
    if (bt == T_CHAR) {
      return TypeInt::CHAR;
    }
    if (bt == T_SHORT) {
      return TypeInt::SHORT;
    }
    if (bt == T_BYTE) {
      return TypeInt::BYTE;
    }
    if (bt == T_BOOLEAN) {
      return TypeInt::BOOL;
    }
    if (bt != T_VOID) {
      return Type::get_const_basic_type(bt);
    }
  }
  const Type* t = _vloop.phase()->igvn().type(n);
  if (t->isa_int()) {
    // Narrow integer constants or right-shift types should not spontaneously shrink arithmetic unless backed by memory
    return TypeInt::INT;
  }
  return t;
}

bool VLoopTypes::is_velt_basic_type_compatible_use_def(Node* use, Node* def, const BasicType bt_use) {
  if (!is_subword_type(bt_use)) {
    return false;
  }
  switch (def->Opcode()) {
    case Op_AddI:
    case Op_SubI:
    case Op_MulI:
    case Op_AndI:
    case Op_OrI:
    case Op_XorI:
    case Op_LShiftI:
      return true;
    case Op_RShiftI:
    case Op_URShiftI:
      // Right shift on subword type is only safe if high bits don't affect result or shift count is bounded
      return VectorNode::can_transform_shift_op(def, bt_use);
    default:
      return false;
  }
}

bool VLoopTypes::same_velt_type(Node* n1, Node* n2) const {
  const Type* vt1 = velt_type(n1);
  const Type* vt2 = velt_type(n2);
  if (vt1 == vt2) {
    return true;
  }
  BasicType bt1 = vt1->array_element_basic_type();
  BasicType bt2 = vt2->array_element_basic_type();
  if (type2aelembytes(bt1) == type2aelembytes(bt2) &&
      is_integral_type(bt1) && is_integral_type(bt2)) {
    return true;
  }
  return false;
}

#ifndef PRODUCT
void VLoopTypes::print() const {
  tty->print_cr("\nVLoopTypes::print:");
  const GrowableArray<Node*>& body = _body.body();
  for (int i = 0; i < body.length(); i++) {
    Node* n = body.at(i);
    tty->print("  velt_type[%d] = ", n->_idx);
    velt_type(n)->dump();
    tty->print(" : ");
    n->dump();
  }
}
#endif

// ------------------------------ VPointer ------------------------------

VPointer::VPointer(const MemNode* mem, const VLoop& vloop) :
  _vloop(vloop),
  _mem_pointer(MemPointer::make(mem)),
  _iv_scale(NoOverflowInt::make_NaN()),
  _extra_con(0),
  _size(mem->memory_size())
{
  init_from_mem_pointer();
}

void VPointer::init_from_mem_pointer() {
  if (_mem_pointer.is_empty() || _mem_pointer.base().is_unknown()) {
    return;
  }

  // If the base is an object, it must be loop-invariant!
  if (_mem_pointer.base().is_object() && !is_loop_invariant(_mem_pointer.base().object())) {
    return;
  }

  NoOverflowInt iv_scale(0);
  uint invar_idx = 0;

  for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
    const MemPointerSummand& s = _mem_pointer.summands_at(i);
    Node* var = s.variable();
    if (var == nullptr) {
      break;
    }

    if (var == _vloop.iv()) {
      assert(iv_scale.is_zero(), "only one iv summand expected in canonical MemPointer");
      iv_scale = s.scale();
    } else if (is_loop_invariant(var)) {
      _invar_summands[invar_idx++] = s;
    } else {
      // Non-iv variant summand -> invalid VPointer!
      _iv_scale = NoOverflowInt::make_NaN();
      return;
    }
  }

  _iv_scale = iv_scale;
}

bool VPointer::is_loop_invariant(Node* n) const {
  return !_vloop.in_bb(n);
}

Node* VPointer::make_in_loop_invar_summands(Node* ctrl) const {
  assert(is_valid(), "must be valid");
  PhaseIdealLoop* phase = _vloop.phase();
  Compile* C = phase->C;
  Node* sum = nullptr;

  for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
    const MemPointerSummand& s = _invar_summands[i];
    Node* var = s.variable();
    if (var == nullptr) {
      break;
    }
    jint scale = s.scale().value();
    Node* term = var;
#ifdef _LP64
    if (var->bottom_type()->isa_int()) {
      term = new (C) ConvI2LNode(term);
      phase->register_new_node(term, ctrl);
    } else if (var->bottom_type()->isa_ptr()) {
      term = new (C) CastP2XNode(NULL, term);
      phase->register_new_node(term, ctrl);
    }
    if (scale != 1) {
      Node* scale_con = phase->igvn().longcon((jlong)scale);
      term = new (C) MulLNode(term, scale_con);
      phase->register_new_node(term, ctrl);
    }
    if (sum == nullptr) {
      sum = term;
    } else {
      sum = new (C) AddLNode(sum, term);
      phase->register_new_node(sum, ctrl);
    }
#else
    if (var->bottom_type()->isa_ptr()) {
      term = new (C) CastP2XNode(NULL, term);
      phase->register_new_node(term, ctrl);
    }
    if (scale != 1) {
      Node* scale_con = phase->igvn().intcon(scale);
      term = new (C) MulINode(term, scale_con);
      phase->register_new_node(term, ctrl);
    }
    if (sum == nullptr) {
      sum = term;
    } else {
      sum = new (C) AddINode(sum, term);
      phase->register_new_node(sum, ctrl);
    }
#endif
  }
  return sum;
}

int VPointer::cmp_for_sort(const VPointer& a, const VPointer& b, bool include_offset) {
  assert(a.is_valid() && b.is_valid(), "only sort valid VPointers");

  // 1. Compare base (Native < Object, then by object->_idx)
  const MemPointer::Base& base_a = a.base();
  const MemPointer::Base& base_b = b.base();
  if (base_a.is_native() != base_b.is_native()) {
    return base_a.is_native() ? -1 : 1;
  }
  if (base_a.is_object() && base_a.object() != base_b.object()) {
    return (base_a.object()->_idx < base_b.object()->_idx) ? -1 : 1;
  }

  // 2. Compare iv_scale
  if (a.iv_scale() != b.iv_scale()) {
    return (a.iv_scale() < b.iv_scale()) ? -1 : 1;
  }

  // 3. Compare invar_summands
  for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
    const MemPointerSummand& sa = a.invar_summands_at(i);
    const MemPointerSummand& sb = b.invar_summands_at(i);
    if (sa.variable() != sb.variable()) {
      if (sa.variable() == nullptr) return -1;
      if (sb.variable() == nullptr) return  1;
      return (sa.variable()->_idx < sb.variable()->_idx) ? -1 : 1;
    }
    if (sa.variable() == nullptr) {
      break;
    }
    int c = cmp(sa.scale(), sb.scale());
    if (c != 0) {
      return c;
    }
  }

  // 4. Compare memory operation size
  if (a.size() != b.size()) {
    return (a.size() < b.size()) ? -1 : 1;
  }

  // 5. Compare offset
  if (include_offset && a.offset() != b.offset()) {
    return (a.offset() < b.offset()) ? -1 : 1;
  }

  return 0;
}

#ifndef PRODUCT
void VPointer::print_on(outputStream* st) const {
  st->print("VPointer[mem: %d %s, ", mem()->_idx, mem()->Name());
  if (!is_valid()) {
    st->print_cr("INVALID]");
    return;
  }
  st->print("base: ");
  base().print_on(st);
  st->print(", adr: %d, iv_scale: %d, offset: %d",
            base().is_object() ? base().object()->_idx : 0,
            iv_scale(),
            offset());
  if (has_invar()) {
    st->print(", invar: [");
    for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
      const MemPointerSummand& s = _invar_summands[i];
      if (s.variable() != nullptr) {
        if (i > 0) st->print(" + ");
        s.print_on(st);
      }
    }
    st->print("]");
  }
  st->print_cr("]");
}
#endif

// ------------------------------ VLoopVPointers ------------------------------

void VLoopVPointers::compute_vpointers() {
  count_vpointers();
  populate_vpointers();
#ifndef PRODUCT
  if (_vloop.is_trace_vpointers()) {
    print();
  }
#endif
}

void VLoopVPointers::count_vpointers() {
  _vpointers_length = 0;
  _body.for_each_mem([&](const MemNode* mem, int body_id) {
    _vpointers_length++;
  });
}

void VLoopVPointers::populate_vpointers() {
  if (_vpointers_length == 0) {
    return;
  }
  _vpointers = (VPointer*)_arena->Amalloc(sizeof(VPointer) * _vpointers_length);
  int idx = 0;
  _body.for_each_mem([&](const MemNode* mem, int body_id) {
    ::new ((void*)&_vpointers[idx]) VPointer(VPointer::make(mem, _vloop));
    _body_id_to_vpointer.at_put_grow(body_id, idx, -1);
    idx++;
  });
}

const VPointer& VLoopVPointers::vpointer(const MemNode* mem) const {
  assert(mem != nullptr && _vloop.in_bb(mem), "must be in loop");
  int body_id = _body.bb_idx(mem);
  int idx = _body_id_to_vpointer.at(body_id);
  assert(idx >= 0 && idx < _vpointers_length, "must have vpointer");
  return _vpointers[idx];
}

#ifndef PRODUCT
void VLoopVPointers::print() const {
  tty->print_cr("\nVLoopVPointers::print: %d vpointers", _vpointers_length);
  for (int i = 0; i < _vpointers_length; i++) {
    tty->print("  ");
    _vpointers[i].print_on(tty);
  }
}
#endif

// ------------------------------ VLoopDependencyGraph ------------------------------

VStatus VLoopDependencyGraph::construct() {
  ResourceMark rm;
  const GrowableArray<PhiNode*>& heads = _memory_slices.heads();

  for (int i = 0; i < heads.length(); i++) {
    PhiNode* head = heads.at(i);
    if (head == nullptr) {
      // Read-only or unused slice: no memory dependencies between loads
      continue;
    }
    Node* tail = head->in(LoopNode::LoopBackControl);

    GrowableArray<MemNode*> slice;
    _memory_slices.get_slice_in_reverse_order(head, tail, slice);

    // slice is in reverse order (from tail to head).
    // Reverse it so we process in forward program order (from head to tail).
    for (int lo = 0, hi = slice.length() - 1; lo < hi; lo++, hi--) {
      slice.swap(lo, hi);
    }

    // For each node in the slice, find all earlier nodes in the slice that it may alias with
    // (at least one of the two must be a Store).
    for (int j = 0; j < slice.length(); j++) {
      MemNode* current = slice.at(j);
      const VPointer& vp_cur = _vpointers.vpointer(current);
      GrowableArray<MemNode*> mem_preds;

      for (int k = 0; k < j; k++) {
        MemNode* earlier = slice.at(k);
        if (current->is_Load() && earlier->is_Load()) {
          continue; // No Read-After-Read dependency
        }
        const VPointer& vp_ear = _vpointers.vpointer(earlier);
        if (!vp_cur.never_alias_with(vp_ear)) {
          mem_preds.push(earlier);
        }
      }

      if (mem_preds.is_nonempty()) {
        add_node(current, mem_preds);
      }
    }
  }

  compute_depth();

#ifndef PRODUCT
  if (_vloop.is_trace_dependency_graph()) {
    print();
  }
#endif

  return VStatus::make_success();
}

void VLoopDependencyGraph::add_node(MemNode* n, GrowableArray<MemNode*>& mem_preds) {
  DependencyNode* dn = new (_arena) DependencyNode(n, mem_preds, _arena);
  _dependency_nodes.at_put_grow(n->_idx, dn, nullptr);
}

void VLoopDependencyGraph::compute_depth() {
  ResourceMark rm;
  const GrowableArray<Node*>& body = _body.body();

  // Compute DAG depth iteratively using Bellman-Ford / topological relaxation over body.
  // Phis have depth 1 (no predecessors followed inside loop).
  for (int i = 0; i < body.length(); i++) {
    set_depth(body.at(i), 1);
  }

  bool changed = true;
  int iter = 0;
  while (changed && iter < body.length() + 2) {
    changed = false;
    iter++;
    for (int i = 0; i < body.length(); i++) {
      Node* n = body.at(i);
      if (n->is_Phi() || n->is_CFG()) {
        continue;
      }
      int max_pred_depth = 0;
      for (PredsIterator preds(*this, n); !preds.done(); preds.next()) {
        Node* pred = preds.current();
        if (_vloop.in_bb(pred)) {
          max_pred_depth = MAX2(max_pred_depth, depth(pred));
        }
      }
      int new_depth = max_pred_depth + 1;
      if (new_depth > depth(n)) {
        set_depth(n, new_depth);
        changed = true;
      }
    }
  }
}

bool VLoopDependencyGraph::independent(Node* s1, Node* s2) const {
  if (s1 == s2) {
    return false;
  }
  int d1 = depth(s1);
  int d2 = depth(s2);
  if (d1 == d2) {
    return true;
  }
  // Ensure s1 is the deeper node, and search backwards from s1 to see if s2 is reachable
  if (d1 < d2) {
    swap(s1, s2);
    swap(d1, d2);
  }

  ResourceMark rm;
  Unique_Node_List worklist;
  worklist.push(s1);
  for (uint i = 0; i < worklist.size(); i++) {
    Node* n = worklist.at(i);
    if (n == s2) {
      return false;
    }
    if (n->is_Phi()) {
      continue; // Do not cross loop-carried Phi edges
    }
    for (PredsIterator preds(*this, n); !preds.done(); preds.next()) {
      Node* pred = preds.current();
      if (_vloop.in_bb(pred) && depth(pred) >= d2) {
        worklist.push(pred);
      }
    }
  }
  return true;
}

bool VLoopDependencyGraph::mutually_independent(const Node_List* nodes) const {
  for (uint i = 0; i < nodes->size(); i++) {
    Node* n1 = nodes->at(i);
    for (uint j = i + 1; j < nodes->size(); j++) {
      Node* n2 = nodes->at(j);
      if (!independent(n1, n2)) {
        return false;
      }
    }
  }
  return true;
}

VLoopDependencyGraph::PredsIterator::PredsIterator(const VLoopDependencyGraph& dependency_graph, const Node* node) :
  _dependency_graph(dependency_graph),
  _node(node),
  _dependency_node(dependency_graph.dependency_node(node)),
  _current(nullptr),
  _next_data_edge(1), // Skip control input 0
  _end_data_edge(node->req()),
  _next_mem_edge(0),
  _end_mem_edge(_dependency_node != nullptr ? _dependency_node->mem_pred_length() : 0)
{
  if (_node->is_Mem()) {
    // For MemNodes, skip MemNode::Memory (input 1) in data edges because memory predecessors
    // are explicitly tracked in _dependency_node!
    _next_data_edge = MemNode::Address;
  }
  next();
}

void VLoopDependencyGraph::PredsIterator::next() {
  _current = nullptr;
  while (_next_data_edge < _end_data_edge) {
    Node* n = _node->in(_next_data_edge++);
    if (n != nullptr) {
      _current = n;
      return;
    }
  }
  if (_next_mem_edge < _end_mem_edge) {
    _current = _dependency_node->mem_pred_at(_next_mem_edge++);
  }
}

#ifndef PRODUCT
void VLoopDependencyGraph::print() const {
  tty->print_cr("\nVLoopDependencyGraph::print:");
  const GrowableArray<Node*>& body = _body.body();
  for (int i = 0; i < body.length(); i++) {
    Node* n = body.at(i);
    tty->print("  depth=%2d [%d %s] preds: ", depth(n), n->_idx, n->Name());
    for (PredsIterator preds(*this, n); !preds.done(); preds.next()) {
      Node* p = preds.current();
      if (_vloop.in_bb(p)) {
        tty->print("%d ", p->_idx);
      }
    }
    tty->cr();
  }
}
#endif

// ------------------------------ AlignmentSolver / AlignmentSolution ------------------------------

Node* ConstrainedAlignmentSolution::align_initial_loop_index(const VPointer& mem_ref_p,
                                                             Node* old_limit,
                                                             CountedLoopEndNode* pre_loop_end,
                                                             Node* init,
                                                             PhaseIdealLoop* phase) const {
  Compile* C = phase->C;
  PhaseIterGVN& igvn = phase->igvn();
  Node* pre_ctrl = pre_loop_end->loopnode()->in(LoopNode::EntryControl);

  int stride = mem_ref_p.iv_stride();
  int scale  = mem_ref_p.iv_scale();
  assert(is_power_of_2(ABS(scale)), "scale must be power of 2");
  assert(_aw >= ABS(scale), "alignment width >= scale");

  // Required iv alignment modulus: m = _aw / |scale|
  int m = _aw / ABS(scale);
  assert(is_power_of_2(m) && m > 1, "m must be power of 2 > 1");

  // Compute target residue for iv mod m:
  // We want: (con + invar + scale * iv) mod aw == 0
  // i.e. scale * iv == -(con + invar) (mod aw)
  // Divided by |scale|: sign(scale) * iv == -(con + invar) / |scale| (mod m)
  int con_term = (-mem_ref_p.con()) / ABS(scale);
  if (scale < 0) {
    con_term = -con_term;
  }
  int r_iv = AlignmentSolution::mod(con_term, m);

  Node* offset_iv = igvn.intcon(r_iv);
  if (mem_ref_p.has_invar_summands()) {
    Node* invar_bytes = mem_ref_p.make_in_loop_invar_summands(pre_ctrl);
#ifdef _LP64
    Node* invar_int = new (C) ConvL2INode(invar_bytes);
    phase->register_new_node(invar_int, pre_ctrl);
#else
    Node* invar_int = invar_bytes;
#endif
    int shift = exact_log2(ABS(scale));
    if (shift > 0) {
      Node* sh = new (C) RShiftINode(invar_int, igvn.intcon(shift));
      phase->register_new_node(sh, pre_ctrl);
      invar_int = sh;
    }
    if (scale > 0) {
      offset_iv = new (C) SubINode(offset_iv, invar_int);
    } else {
      offset_iv = new (C) AddINode(offset_iv, invar_int);
    }
    phase->register_new_node(offset_iv, pre_ctrl);
  }

  // Adjust pre-loop limit so that new_limit >= old_limit (for stride > 0) or <= old_limit (for stride < 0)
  // and new_limit == offset_iv (mod m):
  // For stride > 0: new_limit = old_limit + ((offset_iv - old_limit) & (m - 1))
  // For stride < 0: new_limit = old_limit - ((old_limit - offset_iv) & (m - 1))
  Node* diff = (stride > 0) ? new (C) SubINode(offset_iv, old_limit)
                            : new (C) SubINode(old_limit, offset_iv);
  phase->register_new_node(diff, pre_ctrl);

  Node* rem = new (C) AndINode(diff, igvn.intcon(m - 1));
  phase->register_new_node(rem, pre_ctrl);

  Node* new_limit = (stride > 0) ? (Node*)(new (C) AddINode(old_limit, rem))
                                 : (Node*)(new (C) SubINode(old_limit, rem));
  phase->register_new_node(new_limit, pre_ctrl);

  Node* pre_opaq1 = pre_loop_end->limit();
  if (pre_opaq1 != nullptr && pre_opaq1->Opcode() == Op_Opaque1) {
    Node* orig_limit = ((Opaque1Node*)pre_opaq1)->original_loop_limit();
    if (orig_limit != nullptr && igvn.type(orig_limit) != Type::TOP) {
      new_limit = (stride > 0) ? (Node*)(new (C) MinINode(new_limit, orig_limit))
                               : (Node*)(new (C) MaxINode(new_limit, orig_limit));
      phase->register_new_node(new_limit, pre_ctrl);
    }
  }
  return new_limit;
}

const AlignmentSolution* AlignmentSolution::filter_out_partially_vectorized_packs(GrowableArray<Node_List*>& packs,
                                                                                  GrowableArray<MemNode*>& memops,
                                                                                  const VLoopVPointers& vpointers,
                                                                                  const int aw,
                                                                                  const bool trace) {
  return new TrivialAlignmentSolution();
}

AlignmentSolution* AlignmentSolver::solve() const {
  if (!_mem_ref_p.is_valid()) {
    return new EmptyAlignmentSolution("invalid VPointer");
  }
  int scale = _mem_ref_p.iv_scale();
  int stride = _mem_ref_p.iv_stride();
  if (!is_power_of_2(ABS(scale))) {
    return new EmptyAlignmentSolution("iv_scale not power of 2");
  }
  if (_aw <= ABS(scale)) {
    return new TrivialAlignmentSolution();
  }
  // Check if byte_stride is a multiple of vector byte size or alignment width:
  int abs_byte_stride = ABS(scale * stride);
  int vec_bytes = _vector_length * _mem_ref_p.size();
  if ((abs_byte_stride % vec_bytes) != 0) {
    return new EmptyAlignmentSolution("byte_stride not multiple of vector size");
  }
  // Check if con is compatible with scale:
  if ((ABS(_mem_ref_p.con()) % ABS(scale)) != 0) {
    return new EmptyAlignmentSolution("con not divisible by iv_scale");
  }
  // Check if invar summands are divisible by iv_scale:
  if (_mem_ref_p.has_invar_summands()) {
    for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
      Node* var = _mem_ref_p.invar_summands_at(i).variable();
      if (var == nullptr) {
        break;
      }
      const Type* t = var->bottom_type();
      if (!t->isa_int() && !t->isa_long() && !t->isa_ptr()) {
        return new EmptyAlignmentSolution("invar summand has unsupported type");
      }
    }
    int invar_factor = _mem_ref_p.compute_invar_factor();
    if (invar_factor < ABS(scale)) {
      return new EmptyAlignmentSolution("invar factor not divisible by iv_scale");
    }
  }
  int m = _aw / ABS(scale);
  int r = AlignmentSolution::mod((- _mem_ref_p.con()) / ABS(scale), m);
  int q = _aw / _mem_ref_p.size();
  return new ConstrainedAlignmentSolution(_mem_ref_p.mem(), _aw, r, q);
}

