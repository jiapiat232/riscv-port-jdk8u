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
#include "opto/addnode.hpp"
#include "opto/cfgnode.hpp"
#include "opto/connode.hpp"
#include "opto/loopnode.hpp"
#include "opto/memnode.hpp"
#include "opto/phaseX.hpp"
#include "opto/rootnode.hpp"
#include "opto/subnode.hpp"
#include "opto/vectorization.hpp"
#include "opto/vectornode.hpp"
#include "opto/vtransform.hpp"

void VTransformApplyState::set_transformed_node(const VTransformNode* vtn, Node* n) {
  assert(_vtnode_idx_to_transformed_node.at(vtn->idx()) == nullptr, "only set once");
  assert(n != nullptr, "not null");
  _vtnode_idx_to_transformed_node.at_put(vtn->idx(), n);
}

Node* VTransformApplyState::transformed_node(const VTransformNode* vtn) const {
  Node* n = _vtnode_idx_to_transformed_node.at(vtn->idx());
  assert(n != nullptr, "must already be transformed");
  return n;
}

void VTransformGraph::add_vtnode(VTransformNode* vtnode) {
  assert(_vtnodes.length() == vtnode->idx(), "index must match");
  _vtnodes.push(vtnode);
}

void VTransformGraph::mark_vtnodes_in_loop(VectorSet& in_loop) const {
  assert(is_scheduled(), "must be scheduled");
  for (int i = 0; i < _schedule.length(); i++) {
    VTransformNode* vtn = _schedule.at(i);
    if (vtn->isa_InputScalar() == nullptr && vtn->isa_Outer() == nullptr) {
      in_loop.set(vtn->idx());
    }
  }
}

// Linearize VTransformGraph into a valid topological schedule.
// If there is a cycle among non-Phi nodes (which would mean packing introduced a dependency cycle),
// schedule() returns false and vectorization is aborted before modifying the C2 graph!
bool VTransformGraph::schedule() {
  ResourceMark rm;
  _schedule.clear();

  GrowableArray<VTransformNode*> worklist;
  GrowableArray<int> in_degrees(num_vtnodes(), num_vtnodes(), 0);
  collect_nodes_Without_strong_in_edges(worklist, in_degrees);

  while (worklist.is_nonempty()) {
    // Pick the next node from worklist.
    // To keep memory operations on the same slice ordered properly, we process in FIFO/reverse-stack order:
    VTransformNode* vtn = worklist.pop();
    _schedule.push(vtn);

    for (uint i = 0; i < vtn->outs(); i++) {
      VTransformNode* use = vtn->out(i);
      if (use->isa_LoopPhi() != nullptr || use->isa_PhiVector() != nullptr) {
        // Loop Phis only depend on EntryControl for scheduling; backedges don't constrain topological sort
        if (use->in_req(LoopNode::EntryControl) != vtn || in_degrees.at(use->idx()) == 0) {
          continue;
        }
      }
      int deg = in_degrees.at(use->idx()) - 1;
      in_degrees.at_put(use->idx(), deg);
      if (deg == 0) {
        worklist.push(use);
      }
    }
  }

  if (_schedule.length() != num_vtnodes()) {
#ifndef PRODUCT
    if (TraceSuperWord) {
      tty->print_cr("\nVTransformGraph::schedule: FAILED due to cycle (%d scheduled of %d vtnodes)",
                    _schedule.length(), num_vtnodes());
    }
#endif
    return false;
  }

#ifndef PRODUCT
  if (TraceSuperWord) {
    print();
  }
#endif
  return true;
}

void VTransformGraph::collect_nodes_Without_strong_in_edges(GrowableArray<VTransformNode*>& worklist,
                                                            GrowableArray<int>& in_degrees) const {
  // Push in reverse order so pop() visits earlier vtnodes first
  for (int i = _vtnodes.length() - 1; i >= 0; i--) {
    VTransformNode* vtn = _vtnodes.at(i);
    if (vtn->isa_LoopPhi() != nullptr || vtn->isa_PhiVector() != nullptr) {
      // Loop Phis have backedge inputs from inside the loop; only EntryControl constrains their schedule!
      int count = (vtn->in_req(LoopNode::EntryControl) != nullptr) ? 1 : 0;
      in_degrees.at_put(vtn->idx(), count);
      if (count == 0) {
        worklist.push(vtn);
      }
      continue;
    }

    int count = 0;
    for (uint j = 0; j < vtn->len(); j++) {
      if (vtn->in_all(j) != nullptr) {
        count++;
      }
    }
    in_degrees.at_put(vtn->idx(), count);
    if (count == 0) {
      worklist.push(vtn);
    }
  }
}

// Detect potential store-to-load forwarding failures across loop iterations.
// When a store and a load partially overlap within SuperWordStoreToLoadForwardingFailureDetection
// iterations, CPU store-to-load forwarding stalls can negate the benefit of vectorization.
bool VTransformGraph::has_Store_to_Load_forwarding_failure(const VLoopAnalyzer& vloop_analyzer) const {
  assert(is_scheduled(), "must be scheduled");
  int threshold = SuperWordStoreToLoadForwardingFailureDetection;
  if (threshold <= 0) {
    return false;
  }

  ResourceMark rm;
  GrowableArray<VTransformNode*> memops_in_loop;
  for (int i = 0; i < _schedule.length(); i++) {
    VTransformNode* vtn = _schedule.at(i);
    if (vtn->is_load_in_loop() || vtn->is_store_in_loop()) {
      memops_in_loop.push(vtn);
    }
  }

  int iv_stride = vloop_analyzer.vloop().iv_stride();

  for (int i = 0; i < memops_in_loop.length(); i++) {
    VTransformNode* vtn1 = memops_in_loop.at(i);
    VPointer p1 = vtn1->approximate_vpointer(vloop_analyzer);
    if (!p1.is_valid()) continue;

    for (int j = 0; j < memops_in_loop.length(); j++) {
      VTransformNode* vtn2 = memops_in_loop.at(j);
      // We care about Store -> Load forwarding failure (vtn1 is Store, vtn2 is Load)
      if (!vtn1->is_store_in_loop() || !vtn2->is_load_in_loop()) {
        continue;
      }
      VPointer p2 = vtn2->approximate_vpointer(vloop_analyzer);
      if (!p2.is_valid()) continue;

      int byte_stride = ABS(p1.byte_stride().value());
      if (byte_stride == 0) continue;
      int iter_limit = MAX2(1, threshold / byte_stride);

      // Check iterations d = 0 .. iter_limit:
      // For d == 0, Store vtn1 must precede Load vtn2 in the schedule (i < j).
      for (int d = (i < j ? 0 : 1); d <= iter_limit; d++) {
        VPointer p2_at_d = p2.make_with_iv_offset(d * iv_stride);
        if (!p2_at_d.is_valid()) continue;

        if (p1.always_overlaps_with(p2_at_d)) {
          // Exact full containment (where store covers the entire load at aligned or matching offset):
          // Forwarding succeeds if store starts at or before load and ends at or after load!
          NoOverflowInt dist = p1.distance_to(p2_at_d);
          if (!dist.is_NaN()) {
            jint offset_diff = dist.value(); // p2_at_d.con - p1.con
            if (offset_diff >= 0 && offset_diff + p2_at_d.size() <= p1.size()) {
              // Store completely covers the load -> hardware store-to-load forwarding succeeds!
              continue;
            }
            // Partial overlap! Store does not cover the entire load -> Store-to-Load forwarding failure!
#ifndef PRODUCT
            if (vloop_analyzer.vloop().is_trace_vtransform()) {
              tty->print_cr("VTransformGraph::has_Store_to_Load_forwarding_failure: partial overlap detected between:");
              vtn1->print();
              vtn2->print();
            }
#endif
            return true;
          }
        }
      }
    }
  }

  return false;
}

float VTransformGraph::cost(const VLoopAnalyzer& vloop_analyzer, bool is_A_before_B_decided) const {
  assert(is_scheduled(), "must be scheduled");
  float total_cost = 0.0f;
  for (int i = 0; i < _schedule.length(); i++) {
    VTransformNode* vtn = _schedule.at(i);
    float c = vtn->cost(vloop_analyzer);
    total_cost += c;
#ifndef PRODUCT
    if (vloop_analyzer.vloop().is_trace_cost_verbose() && c > 0.0f) {
      tty->print("  vtransform_cost = %.2f: ", c);
      vtn->print();
    }
#endif
  }
#ifndef PRODUCT
  if (vloop_analyzer.vloop().is_trace_cost()) {
    tty->print_cr("VTransformGraph::cost: total_cost = %.2f", total_cost);
  }
#endif
  return total_cost;
}

bool VTransform::is_profitable() const {
  if (AutoVectorizationOverrideProfitability == 0) {
#ifndef PRODUCT
    if (vloop().is_trace_cost()) {
      tty->print_cr("VTransform::is_profitable: AutoVectorizationOverrideProfitability=0 -> NOT profitable");
    }
#endif
    return false;
  }
  if (AutoVectorizationOverrideProfitability == 2) {
#ifndef PRODUCT
    if (vloop().is_trace_cost()) {
      tty->print_cr("VTransform::is_profitable: AutoVectorizationOverrideProfitability=2 -> ALWAYS profitable");
    }
#endif
    return true;
  }

  // Default (AutoVectorizationOverrideProfitability == 1):
  // Check Store-to-Load forwarding failure first:
  if (has_Store_to_Load_forwarding_failure()) {
    return false;
  }

  // Cost model comparison:
  float scalar_cost = _vloop_analyzer.cost_for_scalar_loop();
  float vector_cost = _graph.cost(_vloop_analyzer, true);
  bool profitable = vector_cost < scalar_cost;
#ifndef PRODUCT
  if (vloop().is_trace_cost()) {
    tty->print_cr("VTransform::is_profitable: %s (scalar_cost = %.2f, vector_cost = %.2f)",
                  profitable ? "TRUE" : "FALSE", scalar_cost, vector_cost);
  }
#endif
  return profitable;
}

void VTransform::optimize() {
  assert(_graph.is_scheduled(), "must be scheduled before optimize");
  ResourceMark rm;
  VectorSet in_loop;
  _graph.mark_vtnodes_in_loop(in_loop);

  bool changed = false;
  const GrowableArray<VTransformNode*>& schedule = _graph.get_schedule();
  int orig_len = schedule.length();
  for (int i = 0; i < orig_len; i++) {
    VTransformNode* vtn = schedule.at(i);
    if (vtn->optimize(*this, in_loop)) {
      changed = true;
    }
  }

  if (changed) {
    bool ok = _graph.schedule();
    assert(ok, "optimize must preserve DAG schedulability");
  }
}

void VTransform::apply() {
  ResourceMark rm;
  assert(_graph.is_scheduled(), "must be scheduled before apply");

#ifndef PRODUCT
  if (vloop().is_trace_vtransform()) {
    tty->print_cr("\nVTransform::apply: applying %d vtnodes", _graph.num_vtnodes());
  }
#endif

  Compile* C = phase()->C;
  PhaseIterGVN& igvn = phase()->igvn();

  uint max_vector_length = 0;
  uint max_byte_width = 0;
  apply_vectorization_for_each_vtnode(max_vector_length, max_byte_width);

  CountedLoopNode* cl = vloop().cl();
  cl->mark_was_slp();
  cl->mark_passed_slp();
  cl->mark_loop_vectorized();

  if (max_byte_width > 0) {
    C->set_max_vector_size(MAX2(C->max_vector_size(), (int)max_byte_width));
  }

  igvn.optimize();
}

void VTransform::apply_vectorization_for_each_vtnode(uint& max_vector_length, uint& max_byte_width) const {
  VTransformApplyState apply_state(_vloop_analyzer, _graph.num_vtnodes());
  const GrowableArray<VTransformNode*>& schedule = _graph.get_schedule();
  const uint max_old_node_idx = phase()->C->unique();

  // 1. Apply all nodes in topological order
  for (int i = 0; i < schedule.length(); i++) {
    VTransformNode* vtn = schedule.at(i);
    VTransformApplyResult res = vtn->apply(apply_state);
    NOT_PRODUCT( if (vloop().is_trace_vtransform()) { res.trace(vtn); } )
    if (res.node() != nullptr) {
      apply_state.set_transformed_node(vtn, res.node());
      max_vector_length = MAX2(max_vector_length, res.vector_length());
      max_byte_width    = MAX2(max_byte_width,    res.byte_width());
    }
  }

  // 2. Patch loop Phi backedges (both scalar LoopPhis and vector PhiVectors)
  for (int i = 0; i < schedule.length(); i++) {
    VTransformNode* vtn = schedule.at(i);
    if (vtn->isa_LoopPhi() != nullptr) {
      vtn->isa_LoopPhi()->apply_backedge(apply_state);
    } else if (vtn->isa_PhiVector() != nullptr) {
      vtn->isa_PhiVector()->apply_backedge(apply_state);
    }
  }

  // 3. Patch memory slice backedges at loop head Phis and any outside-loop or MergeMem uses of old tail
  PhaseIterGVN& igvn = phase()->igvn();
  const GrowableArray<PhiNode*>& mem_heads = _vloop_analyzer.memory_slices().heads();
  for (int alias_idx = 0; alias_idx < mem_heads.length(); alias_idx++) {
    PhiNode* head = mem_heads.at(alias_idx);
    if (head != nullptr) {
      Node* last_mem = apply_state.memory_state(alias_idx);
      assert(last_mem != nullptr, "must have memory state");
      Node* old_tail = head->in(LoopNode::LoopBackControl);
      if (old_tail != last_mem) {
        if (old_tail != nullptr) {
          igvn._worklist.push(old_tail);
          // Also update any uses of old_tail outside the loop (e.g. post-loop memory Phi)
          // or MergeMemNode inside the loop (e.g. SafePoint on loop backedge)
          Unique_Node_List uses_to_update;
          for (DUIterator_Fast imax, i = old_tail->fast_outs(imax); i < imax; i++) {
            Node* use = old_tail->fast_out(i);
            if (use != last_mem && use->_idx < max_old_node_idx && (!vloop().in_bb(use) || use->is_MergeMem())) {
              uses_to_update.push(use);
            }
          }
          for (uint u = 0; u < uses_to_update.size(); u++) {
            Node* use = uses_to_update.at(u);
            for (uint j = 1; j < use->req(); j++) {
              if (use->in(j) == old_tail) {
                igvn.replace_input_of(use, j, last_mem);
              }
            }
          }
        }
        igvn.replace_input_of(head, LoopNode::LoopBackControl, last_mem);
      }
    }
  }

  // Also update any outside-loop or MergeMem uses of non-tail packed StoreNodes
  // (e.g. unrolled intermediate StoreNodes referenced by post-loop Phis/MergeMems).
  for (int i = 0; i < schedule.length(); i++) {
    VTransformStoreVectorNode* stv = schedule.at(i)->isa_StoreVector();
    if (stv != nullptr) {
      Node* svn = apply_state.transformed_node(stv);
      const Node_List& nodes = stv->nodes();
      for (uint k = 0; k < nodes.size(); k++) {
        Node* old_store = nodes.at(k);
        if (old_store != nullptr) {
          igvn._worklist.push(old_store);
          Unique_Node_List uses_to_update;
          for (DUIterator_Fast imax, j = old_store->fast_outs(imax); j < imax; j++) {
            Node* use = old_store->fast_out(j);
            if (use != svn && use->_idx < max_old_node_idx && (!vloop().in_bb(use) || use->is_MergeMem())) {
              uses_to_update.push(use);
            }
          }
          for (uint u = 0; u < uses_to_update.size(); u++) {
            Node* use = uses_to_update.at(u);
            for (uint in_idx = 1; in_idx < use->req(); in_idx++) {
              if (use->in(in_idx) == old_store) {
                igvn.replace_input_of(use, in_idx, svn);
              }
            }
          }
        }
      }
    }
  }
}

void VTransformNode::register_new_node_from_vectorization(VTransformApplyState& apply_state, Node* vn, Node* original) const {
  PhaseIdealLoop* phase = apply_state.phase();
  if (original != nullptr && apply_state.vloop().in_bb(original)) {
    phase->register_new_node_with_ctrl_of(vn, original);
  } else {
    phase->register_new_node(vn, apply_state.vloop().cl());
  }
}

void VTransformNode::register_new_node_from_vectorization_and_replace_scalar_nodes(VTransformApplyState& apply_state,
                                                                                   Node* vn,
                                                                                   const Node_List& nodes) const {
  assert(nodes.size() > 0, "must have scalar nodes");
  Node* first = nodes.at(0);
  register_new_node_from_vectorization(apply_state, vn, first);
  PhaseIterGVN& igvn = apply_state.phase()->igvn();
  for (uint i = 0; i < nodes.size(); i++) {
    Node* n = nodes.at(i);
    if (n != nullptr) {
      igvn._worklist.push(n);
    }
  }
}

void VTransformScalarNode::apply_backedge(VTransformApplyState& apply_state) const {
  PhaseIterGVN& igvn = apply_state.phase()->igvn();
  for (uint i = 1; i < req(); i++) {
    VTransformNode* in_vtn = in_req(i);
    if (in_vtn != nullptr) {
      Node* new_in = apply_state.transformed_node(in_vtn);
      Node* old_in = _node->in(i);
      if (new_in != old_in) {
        if (old_in != nullptr) igvn._worklist.push(old_in);
        igvn.replace_input_of(_node, i, new_in);
      }
    }
  }
}

VTransformApplyResult VTransformLoopPhiNode::apply(VTransformApplyState& apply_state) const {
  PhaseIterGVN& igvn = apply_state.phase()->igvn();
  if (in_req(LoopNode::EntryControl) == nullptr && in_req(LoopNode::LoopBackControl) == nullptr) {
    // Disconnected scalar reduction Phi (replaced by PhiVectorNode in optimize)
    igvn._worklist.push(_node);
    return VTransformApplyResult::make_empty();
  }
  // Entry input (1) may be updated if pre-loop was modified; backedge (2) is updated in apply_backedge()
  VTransformNode* entry_vtn = in_req(LoopNode::EntryControl);
  if (entry_vtn != nullptr) {
    Node* entry_in = apply_state.transformed_node(entry_vtn);
    Node* old_in = _node->in(LoopNode::EntryControl);
    if (entry_in != old_in) {
      if (old_in != nullptr) igvn._worklist.push(old_in);
      igvn.replace_input_of(_node, LoopNode::EntryControl, entry_in);
    }
  }
  return VTransformApplyResult::make_scalar(_node);
}

void VTransformLoopPhiNode::apply_backedge(VTransformApplyState& apply_state) const {
  PhaseIterGVN& igvn = apply_state.phase()->igvn();
  if (in_req(LoopNode::EntryControl) == nullptr && in_req(LoopNode::LoopBackControl) == nullptr) {
    // Disconnected scalar reduction Phi: disconnect its backedge so the reduction cycle can be collected
    Node* old_back = _node->in(LoopNode::LoopBackControl);
    if (old_back != nullptr) {
      igvn._worklist.push(old_back);
      igvn.replace_input_of(_node, LoopNode::LoopBackControl, apply_state.phase()->C->top());
    }
    igvn._worklist.push(_node);
    return;
  }
  VTransformNode* back_vtn = in_req(LoopNode::LoopBackControl);
  if (back_vtn != nullptr) {
    Node* back_in = apply_state.transformed_node(back_vtn);
    Node* old_in = _node->in(LoopNode::LoopBackControl);
    if (back_in != old_in) {
      if (old_in != nullptr) igvn._worklist.push(old_in);
      igvn.replace_input_of(_node, LoopNode::LoopBackControl, back_in);
    }
  }
}

VTransformApplyResult VTransformDataScalarNode::apply(VTransformApplyState& apply_state) const {
  apply_backedge(apply_state);
  return VTransformApplyResult::make_scalar(_node);
}

VTransformApplyResult VTransformMemopScalarNode::apply(VTransformApplyState& apply_state) const {
  PhaseIterGVN& igvn = apply_state.phase()->igvn();
  MemNode* mem = _node->as_Mem();

  // Update memory input to current memory state of this slice
  Node* mem_state = apply_state.memory_state(mem);
  Node* old_mem = mem->in(MemNode::Memory);
  if (mem_state != old_mem) {
    if (old_mem != nullptr) igvn._worklist.push(old_mem);
    igvn.replace_input_of(mem, MemNode::Memory, mem_state);
  }

  // Update address and value inputs
  for (uint i = MemNode::Address; i < req(); i++) {
    VTransformNode* in_vtn = in_req(i);
    if (in_vtn != nullptr) {
      Node* new_in = apply_state.transformed_node(in_vtn);
      Node* old_in = mem->in(i);
      if (new_in != old_in) {
        if (old_in != nullptr) igvn._worklist.push(old_in);
        igvn.replace_input_of(mem, i, new_in);
      }
    }
  }

  if (mem->is_Store()) {
    apply_state.set_memory_state(mem, mem);
  }
  return VTransformApplyResult::make_scalar(mem);
}

VTransformApplyResult VTransformInputScalarNode::apply(VTransformApplyState& apply_state) const {
  return VTransformApplyResult::make_scalar(_node);
}

VTransformApplyResult VTransformOuterNode::apply(VTransformApplyState& apply_state) const {
  apply_backedge(apply_state);
  return VTransformApplyResult::make_scalar(_node);
}

VTransformApplyResult VTransformElementWiseVectorNode::apply(VTransformApplyState& apply_state) const {
  Compile* C = apply_state.phase()->C;
  int opc = opcode();
  uint vl = vlen();
  BasicType bt = element_basic_type();

  VectorNode* vn = nullptr;
  if (req() == 2) {
    Node* in1 = apply_state.transformed_node(in_req(1));
    vn = VectorNode::make(C, opc, in1, nullptr, vl, bt, _is_var_shift);
  } else if (req() == 3) {
    Node* in1 = apply_state.transformed_node(in_req(1));
    Node* in2 = apply_state.transformed_node(in_req(2));
    vn = VectorNode::make(C, opc, in1, in2, vl, bt, _is_var_shift);
  } else {
    ShouldNotReachHere();
  }

  register_new_node_from_vectorization_and_replace_scalar_nodes(apply_state, vn, _nodes);
  return VTransformApplyResult::make_vector(vn, vl, _prototype.element_size());
}

VTransformApplyResult VTransformBoolVectorNode::apply(VTransformApplyState& apply_state) const {
  // BoolVector is folded into CMove mask or VectorMaskCmp; return first scalar node if unused directly
  return VTransformApplyResult::make_scalar(_nodes.at(0));
}

// Optimize non-strict-order reductions (e.g., integer AddI/MulI/MinI/MaxI/And/Or/Xor):
// Instead of reducing inside the loop on every iteration:
//   phi = LoopPhi(init, red)
//   red = ReductionVector(phi, vec_input)
// Move the horizontal ReductionVector AFTER the loop, and accumulate in a vector register inside the loop:
//   zero_vec = Replicate(identity_con)
//   vec_phi  = PhiVector(zero_vec, vec_acc)
//   vec_acc  = ElementWiseVector(vec_phi, vec_input)
//   outer_red = ReductionVector(init, vec_acc)  [placed outside the loop!]
bool VTransformReductionVectorNode::optimize(VTransform& vtransform, const VectorSet& in_loop) {
  if (!requires_strict_order()) {
    return optimize_move_non_strict_order_reductions_out_of_loop(vtransform, in_loop);
  }
  return false;
}

bool VTransformReductionVectorNode::optimize_move_non_strict_order_reductions_out_of_loop(VTransform& vtransform,
                                                                                          const VectorSet& in_loop) {
  if (in_req(0) == nullptr) {
    return false;
  }
  // Verify pattern:
  // A chain of 1 or more ReductionVectorNodes in the loop starting from a LoopPhiNode
  // and ending at the backedge of that LoopPhiNode, where only the last ReductionVectorNode
  // has Outer uses outside the loop.
  VTransformLoopPhiNode* loop_phi = in_req(0)->isa_LoopPhi();
  if (loop_phi == nullptr) {
    return false;
  }

  // Walk the chain of ReductionVectorNodes from loop_phi to its backedge:
  GrowableArray<VTransformReductionVectorNode*> red_chain;
  VTransformReductionVectorNode* cur = this;
  while (true) {
    if (cur->opcode() != this->opcode() ||
        cur->vlen() != this->vlen() ||
        cur->element_basic_type() != this->element_basic_type()) {
      return false;
    }
    red_chain.push(cur);

    // Check uses of cur:
    // If cur is not the last in chain, it must have exactly 1 use (the next ReductionVectorNode in loop).
    // If cur is the last in chain, its only in-loop use must be loop_phi (backedge), plus >= 0 Outer uses.
    VTransformReductionVectorNode* next_red = nullptr;
    bool feeds_loop_phi = false;
    for (uint i = 0; i < cur->outs(); i++) {
      VTransformNode* use = cur->out(i);
      if (use == loop_phi && loop_phi->in_req(LoopNode::LoopBackControl) == cur) {
        feeds_loop_phi = true;
      } else if (in_loop.test(use->idx())) {
        if (use->isa_ReductionVector() != nullptr && use->in_req(0) == cur && next_red == nullptr) {
          next_red = use->isa_ReductionVector();
        } else {
          return false; // Unexpected in-loop use of scalar reduction result
        }
      } else if (use->isa_Outer() == nullptr) {
        return false;
      }
    }

    if (feeds_loop_phi) {
      if (next_red != nullptr) {
        return false;
      }
      break;
    }
    if (next_red == nullptr) {
      return false;
    }
    // Non-tail reduction nodes must not have Outer uses
    if (cur->outs() != 1) {
      return false;
    }
    cur = next_red;
  }

  VTransformReductionVectorNode* last_red = red_chain.top();

  // Require at least one Outer use outside the loop
  bool has_outer_use = false;
  for (uint i = 0; i < last_red->outs(); i++) {
    if (last_red->out(i)->isa_Outer() != nullptr) {
      has_outer_use = true;
      break;
    }
  }
  if (!has_outer_use) {
    return false;
  }

  // Also check that loop_phi has no other uses except this (the first ReductionVectorNode)
  if (loop_phi->outs() != 1 || loop_phi->out(0) != this) {
    return false;
  }

  int sopc = opcode();
  uint vl = vlen();
  BasicType bt = element_basic_type();
  if (!VectorNode::implemented(sopc, vl, bt)) {
    return false;
  }

  // Transform the chain!
  // 1. Create identity scalar constant and ReplicateVector outside loop
  PhaseIdealLoop* phase = vtransform.vloop_analyzer().vloop().phase();
  PhaseIterGVN& phase_igvn = phase->igvn();
  Node* id_con = ReductionNode::make_identity_con_scalar(phase_igvn, sopc, bt);
  if (!phase->has_node(id_con)) {
    phase->set_ctrl(id_con, phase->C->root());
  }
  VTransformInputScalarNode* id_input = new (vtransform.arena()) VTransformInputScalarNode(vtransform, id_con);
  VTransformReplicateVectorNode* zero_vec = new (vtransform.arena()) VTransformReplicateVectorNode(
      vtransform, _prototype, id_input);

  // 2. Create PhiVectorNode at loop head
  VTransformPhiVectorNode* phi_vec = new (vtransform.arena()) VTransformPhiVectorNode(vtransform, _prototype);
  phi_vec->init_req(LoopNode::EntryControl, zero_vec);

  // 3. Replace each ReductionVectorNode in the chain with an ElementWiseVectorNode accumulating the vectors
  VTransformNode* acc = phi_vec;
  for (int i = 0; i < red_chain.length(); i++) {
    VTransformReductionVectorNode* r = red_chain.at(i);
    VTransformNode* vec_in = r->in_req(1);
    VTransformElementWiseVectorNode* elem = new (vtransform.arena()) VTransformElementWiseVectorNode(
        vtransform, 3, _prototype);
    elem->init_req(1, acc);
    elem->init_req(2, vec_in);
    acc = elem;
  }
  phi_vec->init_req(LoopNode::LoopBackControl, acc);

  // 4. Rewire last_red to sit AFTER the loop:
  //    last_red->in_req(0) = loop_phi->in_req(EntryControl) (the scalar init value entering the loop)
  //    last_red->in_req(1) = acc (the final vector accumulator exiting the loop)
  VTransformNode* init_scalar = loop_phi->in_req(LoopNode::EntryControl);
  last_red->set_req(0, init_scalar);
  last_red->set_req(1, acc);

  // Disconnect loop_phi and intermediate reduction nodes so they become no-ops
  loop_phi->set_req(LoopNode::EntryControl, nullptr);
  loop_phi->set_req(LoopNode::LoopBackControl, nullptr);
  for (int i = 0; i < red_chain.length() - 1; i++) {
    VTransformReductionVectorNode* r = red_chain.at(i);
    r->set_req(0, nullptr);
    r->set_req(1, nullptr);
  }
  if (red_chain.length() > 1) {
    // Also ensure last_red is marked as an out-of-loop reduction (single scalar reference node)
  }

  return true;
}

VTransformApplyResult VTransformReductionVectorNode::apply(VTransformApplyState& apply_state) const {
  PhaseIterGVN& igvn = apply_state.phase()->igvn();
  if (in_req(0) == nullptr && in_req(1) == nullptr) {
    // Disconnected intermediate reduction node after optimize()
    for (uint i = 0; i < _nodes.size(); i++) {
      if (_nodes.at(i) != nullptr) igvn._worklist.push(_nodes.at(i));
    }
    return VTransformApplyResult::make_empty();
  }

  Compile* C = apply_state.phase()->C;
  PhaseIdealLoop* phase = apply_state.phase();
  Node* init = apply_state.transformed_node(in_req(0));
  Node* vec  = apply_state.transformed_node(in_req(1));

  // Determine control: if this reduction has been moved outside the loop (its scalar input is not in the loop
  // and its uses are all Outer nodes), place it right after the loop exit; otherwise inside the loop!
  bool is_moved_out_of_loop = true;
  for (uint i = 0; i < outs(); i++) {
    if (out(i)->isa_Outer() == nullptr) {
      is_moved_out_of_loop = false;
      break;
    }
  }

  ReductionNode* red = ReductionNode::make(C, opcode(), nullptr, init, vec, element_basic_type());
  if (is_moved_out_of_loop && outs() > 0) {
    // Find control of the post-loop exit projection
    CountedLoopEndNode* cl_exit = apply_state.vloop().cl_exit();
    Node* exit_proj = cl_exit->proj_out(false);
    phase->register_new_node(red, exit_proj != nullptr ? exit_proj : (Node*)cl_exit);
    for (uint i = 0; i < _nodes.size(); i++) {
      if (_nodes.at(i) != nullptr) igvn._worklist.push(_nodes.at(i));
    }
  } else {
    register_new_node_from_vectorization_and_replace_scalar_nodes(apply_state, red, _nodes);
  }
  return VTransformApplyResult::make_vector(red, vlen(), _prototype.element_size());
}

VTransformApplyResult VTransformPhiVectorNode::apply(VTransformApplyState& apply_state) const {
  PhaseIdealLoop* phase = apply_state.phase();
  CountedLoopNode* cl = apply_state.vloop().cl();
  Node* entry_in = apply_state.transformed_node(in_req(LoopNode::EntryControl));
  PhiNode* phi = PhiNode::make_blank(cl, entry_in);

  phi->init_req(LoopNode::EntryControl, entry_in);
  phase->register_new_node(phi, cl);

  return VTransformApplyResult::make_vector(phi, vlen(), _prototype.element_size());
}

void VTransformPhiVectorNode::apply_backedge(VTransformApplyState& apply_state) const {
  PhiNode* phi = apply_state.transformed_node(this)->as_Phi();
  Node* back_in = apply_state.transformed_node(in_req(LoopNode::LoopBackControl));
  phi->init_req(LoopNode::LoopBackControl, back_in);
}

VTransformApplyResult VTransformReplicateVectorNode::apply(VTransformApplyState& apply_state) const {
  Compile* C = apply_state.phase()->C;
  PhaseIdealLoop* phase = apply_state.phase();
  Node* s = apply_state.transformed_node(in_req(0));
  VectorNode* vn = VectorNode::scalar2vector(C, s, vlen(), element_basic_type());

  // Place Replicate at the same control as scalar input s (or loop preheader if s is outside loop)
  Node* ctrl = apply_state.vloop().in_bb(s)
                 ? (s->is_CFG() ? s : phase->get_ctrl(s))
                 : apply_state.vloop().cl()->in(LoopNode::EntryControl);
  phase->register_new_node(vn, ctrl);
  return VTransformApplyResult::make_vector(vn, vlen(), _prototype.element_size());
}

VTransformApplyResult VTransformShiftCountVectorNode::apply(VTransformApplyState& apply_state) const {
  Compile* C = apply_state.phase()->C;
  PhaseIdealLoop* phase = apply_state.phase();
  Node* cnt = apply_state.transformed_node(in_req(0));
  Node* ctrl = apply_state.vloop().in_bb(cnt)
                 ? (cnt->is_CFG() ? cnt : phase->get_ctrl(cnt))
                 : apply_state.vloop().cl()->in(LoopNode::EntryControl);

  // Mask shift count by (element_bits - 1) or _mask
  Node* mask_con = phase->igvn().intcon(_mask);
  if (!phase->has_node(mask_con)) {
    phase->set_ctrl(mask_con, C->root());
  }
  Node* masked_cnt = new (C) AndINode(cnt, mask_con);
  phase->register_new_node(masked_cnt, ctrl);

  VectorNode* vn = VectorNode::shift_count(_shift_opcode, masked_cnt, vlen(), element_basic_type());
  phase->register_new_node(vn, ctrl);
  return VTransformApplyResult::make_vector(vn, vlen(), _prototype.element_size());
}

VTransformApplyResult VTransformPopulateIndexVectorNode::apply(VTransformApplyState& apply_state) const {
  Compile* C = apply_state.phase()->C;
  PhaseIdealLoop* phase = apply_state.phase();
  Node* iv = apply_state.transformed_node(in_req(0));
  Node* stride = phase->igvn().intcon(1);
  if (!phase->has_node(stride)) {
    phase->set_ctrl(stride, C->root());
  }
  const TypeVect* vt = TypeVect::make(_velt_type, vlen());
  VectorNode* vn = new (C) PopulateIndexNode(iv, stride, vt);
  phase->register_new_node(vn, apply_state.vloop().cl());
  return VTransformApplyResult::make_vector(vn, vlen(), _prototype.element_size());
}

VTransformApplyResult VTransformPackVectorNode::apply(VTransformApplyState& apply_state) const {
  Compile* C = apply_state.phase()->C;
  PhaseIdealLoop* phase = apply_state.phase();
  uint vl = vlen();
  BasicType bt = element_basic_type();

  PackNode* pack = PackNode::make(C, apply_state.transformed_node(in_req(0)), vl, bt);
  for (uint i = 1; i < vl; i++) {
    pack->add_opd(apply_state.transformed_node(in_req(i)));
  }

  // Convert flat PackNode into binary tree pack if needed by backend
  register_new_node_from_vectorization_and_replace_scalar_nodes(apply_state, pack, _nodes);
  return VTransformApplyResult::make_vector(pack, vl, _prototype.element_size());
}

VTransformApplyResult VTransformLoadVectorNode::apply(VTransformApplyState& apply_state) const {
  Compile* C = apply_state.phase()->C;
  MemNode* first_mem = _nodes.at(0)->as_Mem();
  Node* ctl = first_mem->in(MemNode::Control);
  Node* mem = apply_state.memory_state(first_mem);
  Node* adr = apply_state.transformed_node(in_req(MemNode::Address));

  LoadVectorNode* lvn = LoadVectorNode::make(C, opcode(), ctl, mem, adr, _adr_type, vlen(), element_basic_type(), _control_dependency);
  register_new_node_from_vectorization_and_replace_scalar_nodes(apply_state, lvn, _nodes);
  return VTransformApplyResult::make_vector(lvn, vlen(), _prototype.element_size());
}

VTransformApplyResult VTransformStoreVectorNode::apply(VTransformApplyState& apply_state) const {
  Compile* C = apply_state.phase()->C;
  MemNode* first_mem = _nodes.at(0)->as_Mem();
  Node* ctl = first_mem->in(MemNode::Control);
  Node* mem = apply_state.memory_state(first_mem);
  Node* adr = apply_state.transformed_node(in_req(MemNode::Address));
  Node* val = apply_state.transformed_node(in_req(MemNode::ValueIn));

  StoreVectorNode* svn = StoreVectorNode::make(C, opcode(), ctl, mem, adr, _adr_type, val, vlen());
  register_new_node_from_vectorization_and_replace_scalar_nodes(apply_state, svn, _nodes);

  // Update memory state for this slice to the new StoreVectorNode
  apply_state.set_memory_state(first_mem, svn);

  return VTransformApplyResult::make_vector(svn, vlen(), _prototype.element_size());
}

#ifndef PRODUCT
void VTransformApplyResult::trace(const VTransformNode* vtnode) const {
  tty->print("  apply ");
  vtnode->print();
  if (_node != nullptr) {
    tty->print("    -> ");
    _node->dump();
  }
}

void VTransformGraph::print() const {
  tty->print_cr("\nVTransformGraph::print (%d vtnodes, %d scheduled):", _vtnodes.length(), _schedule.length());
  const GrowableArray<VTransformNode*>& list = is_scheduled() ? _schedule : _vtnodes;
  for (int i = 0; i < list.length(); i++) {
    tty->print("  ");
    list.at(i)->print();
  }
}

void VTransformNode::print() const {
  tty->print("%3d %s (", _idx, name());
  for (uint i = 0; i < _req; i++) {
    if (i > 0) tty->print(", ");
    if (_in.at(i) != nullptr) {
      tty->print("%d", _in.at(i)->idx());
    } else {
      tty->print("_");
    }
  }
  if ((uint)_in.length() > _req) {
    tty->print(" | weak:");
    for (uint i = _req; i < (uint)_in.length(); i++) {
      tty->print(" %d", _in.at(i)->idx());
    }
  }
  tty->print(") ");
  print_spec();
  tty->print(" [outs:");
  for (uint i = 0; i < outs(); i++) {
    tty->print(" %d", out(i)->idx());
  }
  tty->print_cr("]");
}

void VTransformNode::print_node_idx(const Node* n) const {
  if (n == nullptr) {
    tty->print("nullptr");
  } else {
    tty->print("%d %s", n->_idx, n->Name());
  }
}

void VTransformNode::print_node_ids(const Node_List& nodes) const {
  tty->print("[");
  for (uint i = 0; i < nodes.size(); i++) {
    if (i > 0) tty->print(", ");
    print_node_idx(nodes.at(i));
  }
  tty->print("]");
}

void VTransformScalarNode::print_spec() const {
  tty->print("node=[");
  print_node_idx(_node);
  tty->print("]");
}

void VTransformVectorNode::print_spec() const {
  tty->print("vlen=%d bt=%s opc=%s nodes=",
             vlen(), type2name(element_basic_type()), NodeClassNames[opcode()]);
  print_node_ids(_nodes);
}

void VTransformBoolVectorNode::print_spec() const {
  VTransformVectorNode::print_spec();
  tty->print(" mask=%d%s", _test.mask(), _test.is_negated() ? " (negated)" : "");
}
#endif
