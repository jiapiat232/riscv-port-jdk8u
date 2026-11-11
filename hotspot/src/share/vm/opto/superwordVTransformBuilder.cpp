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
 */

#include "precompiled.hpp"
#include "opto/addnode.hpp"
#include "opto/callnode.hpp"
#include "opto/cfgnode.hpp"
#include "opto/connode.hpp"
#include "opto/loopnode.hpp"
#include "opto/memnode.hpp"
#include "opto/subnode.hpp"
#include "opto/superwordVTransformBuilder.hpp"
#include "opto/vectornode.hpp"

void SuperWordVTransformBuilder::build() {
  ResourceMark rm;
  const GrowableArray<Node_List*>& packs = _packset.packs();
  const GrowableArray<Node*>& body = _vloop_analyzer.body().body();

  // Step 1: Create a VTransformVectorNode for each pack in _packset
  GrowableArray<VTransformNode*> vtnodes_for_packs(packs.length());
  for (int i = 0; i < packs.length(); i++) {
    Node_List* pack = packs.at(i);
    VTransformVectorNode* vtn = make_vector_vtnode_for_pack(pack);
    map_all_nodes_in_pack_to_vtnode(pack, vtn);
    vtnodes_for_packs.push(vtn);
  }

  // Step 2: Create a VTransformScalarNode for each remaining (unpacked) node in the loop body
  for (int i = 0; i < body.length(); i++) {
    Node* n = body.at(i);
    if (_packset.get_pack(n) != nullptr) {
      continue; // Already packed
    }
    if (n->is_Phi() && n->is_memory_phi()) {
      continue; // Memory Phis are handled by VTransformApplyState::_memory_states
    }
    if (n->is_MergeMem()) {
      continue; // MergeMem nodes are handled by VTransform::apply_vectorization_for_each_vtnode
    }
    if (n->is_CFG() && n != _sw.cl()) {
      continue; // Skip CFG nodes in body except loop head if needed
    }
    if (n == _sw.cl()) {
      continue;
    }
    VTransformScalarNode* vtn = make_scalar_vtnode_for_node(n);
    map_node_to_vtnode(n, vtn);
  }

  // Step 3: Wire up inputs (data + memory dependencies) for all VTransformVectorNodes
  build_inputs_for_vector_vtnodes(vtnodes_for_packs);

  // Step 4: Wire up inputs for all unpacked scalar nodes in the loop and outer nodes outside the loop
  build_inputs_for_scalar_and_outer_vtnodes();
}

VTransformVectorNode* SuperWordVTransformBuilder::make_vector_vtnode_for_pack(const Node_List* pack) const {
  Node* p0 = pack->at(0);
  const VTransformVectorNodePrototype prototype = VTransformVectorNodePrototype::make_from_pack(pack, _vloop_analyzer.types());
  Arena* arena = _vtransform.arena();

  if (p0->is_Load()) {
    const VPointer& vp = _sw.vpointer(p0->as_Load());
    const TypePtr* adr_type = p0->adr_type();
    LoadNode::ControlDependency control_dependency = LoadNode::DependsOnlyOnTest;
    return new (arena) VTransformLoadVectorNode(_vtransform, pack, prototype, vp, adr_type, control_dependency);
  }

  if (p0->is_Store()) {
    const VPointer& vp = _sw.vpointer(p0->as_Store());
    const TypePtr* adr_type = p0->adr_type();
    return new (arena) VTransformStoreVectorNode(_vtransform, pack, prototype, vp, adr_type);
  }

  if (_sw.is_marked_reduction(p0)) {
    return new (arena) VTransformReductionVectorNode(_vtransform, pack, prototype);
  }

  if (_sw.is_Bool_pack(pack)) {
    BoolTest::mask mask = p0->as_Bool()->_test._test;
    return new (arena) VTransformBoolVectorNode(_vtransform, pack, prototype, VTransformBoolTest(mask, false));
  }

  // Element-wise vector operation (arithmetic, bitwise, shift, etc.)
  bool is_var_shift = false;
  if (VectorNode::is_shift(p0)) {
    Node* cnt = p0->in(2);
    if (_packset.get_pack(cnt) != nullptr) {
      is_var_shift = true;
    }
  }
  return new (arena) VTransformElementWiseVectorNode(_vtransform, pack, prototype, p0->req(), is_var_shift);
}

VTransformScalarNode* SuperWordVTransformBuilder::make_scalar_vtnode_for_node(Node* n) const {
  Arena* arena = _vtransform.arena();
  if (n->is_Phi()) {
    return new (arena) VTransformLoopPhiNode(_vtransform, n->as_Phi());
  }
  if (n->is_Mem()) {
    return new (arena) VTransformMemopScalarNode(_vtransform, n->as_Mem());
  }
  return new (arena) VTransformDataScalarNode(_vtransform, n);
}

void SuperWordVTransformBuilder::build_inputs_for_vector_vtnodes(GrowableArray<VTransformNode*>& vtnodes_for_packs) {
  ResourceMark rm;
  VectorSet mapped_vtnodes;
  const GrowableArray<Node_List*>& packs = _packset.packs();

  for (int i = 0; i < packs.length(); i++) {
    Node_List* pack = packs.at(i);
    Node* p0 = pack->at(0);
    VTransformVectorNode* vtn = vtnodes_for_packs.at(i)->isa_Vector();

    if (p0->is_Load()) {
      // LoadVector needs Address input (MemNode::Address) plus weak memory dependency edges
      init_req_with_scalar(p0, vtn, MemNode::Address);
      mapped_vtnodes.clear();
      for (uint k = 0; k < pack->size(); k++) {
        add_memory_dependencies_of_node_to_vtnode(pack->at(k), vtn, mapped_vtnodes);
      }
    } else if (p0->is_Store()) {
      // StoreVector needs Address input (MemNode::Address), ValueIn vector input, plus weak memory edges
      init_req_with_scalar(p0, vtn, MemNode::Address);
      VTransformNode* val_vtn = get_or_make_vtnode_vector_input_at_index(pack, MemNode::ValueIn);
      vtn->init_req(MemNode::ValueIn, val_vtn);
      mapped_vtnodes.clear();
      for (uint k = 0; k < pack->size(); k++) {
        add_memory_dependencies_of_node_to_vtnode(pack->at(k), vtn, mapped_vtnodes);
      }
    } else if (_sw.is_marked_reduction(p0)) {
      // ReductionVector:
      // One input (1 or 2) is the scalar reduction chain (from Phi or previous reduction pack),
      // and the other input is the vector operand being reduced!
      Node* in1 = p0->in(1);
      Node* in2 = p0->in(2);
      // Determine which input index (1 or 2) is the reduction chain vs the vector input:
      // In a reduction pack [r0, r1, ..., r_{k-1}], r0's chain input is NOT in pack,
      // while r1's chain input IS r0!
      int chain_idx = (pack->at(1)->in(1) == p0) ? 1 : 2;
      int vec_idx   = (chain_idx == 1) ? 2 : 1;

      Node* scalar_init = p0->in(chain_idx);
      VTransformNode* init_vtn = nullptr;
      if (_sw.in_bb(scalar_init)) {
        init_vtn = get_vtnode(scalar_init);
      } else {
        if (_vtnode_map.at(scalar_init->_idx) == nullptr) {
          map_node_to_vtnode(scalar_init, new (_vtransform.arena()) VTransformInputScalarNode(_vtransform, scalar_init));
        }
        init_vtn = get_vtnode(scalar_init);
      }
      VTransformNode* vec_vtn = get_or_make_vtnode_vector_input_at_index(pack, vec_idx);
      vtn->init_req(0, init_vtn);
      vtn->init_req(1, vec_vtn);
    } else if (VectorNode::is_shift(p0)) {
      // Shift vector: input 1 is shifted vector, input 2 is either a shift count pack or a scalar shift count
      VTransformNode* in1_vtn = get_or_make_vtnode_vector_input_at_index(pack, 1);
      vtn->init_req(1, in1_vtn);

      Node* cnt = p0->in(2);
      Node_List* cnt_pack = _packset.pack_input_at_index_or_null(pack, 2);
      if (cnt_pack != nullptr) {
        vtn->init_req(2, get_vtnode(cnt));
      } else {
        // Scalar shift count (same for all elements in pack) -> wrap in VTransformShiftCountVectorNode
        VTransformNode* cnt_scalar_vtn = nullptr;
        if (_sw.in_bb(cnt)) {
          cnt_scalar_vtn = get_vtnode(cnt);
        } else {
          if (_vtnode_map.at(cnt->_idx) == nullptr) {
            map_node_to_vtnode(cnt, new (_vtransform.arena()) VTransformInputScalarNode(_vtransform, cnt));
          }
          cnt_scalar_vtn = get_vtnode(cnt);
        }
        BasicType bt = _sw.velt_basic_type(p0);
        juint mask = (bt == T_LONG) ? (BitsPerLong - 1) : (BitsPerInt - 1);
        VTransformShiftCountVectorNode* shift_cnt_vtn = new (_vtransform.arena()) VTransformShiftCountVectorNode(
            _vtransform, vtn->prototype(), cnt_scalar_vtn, mask, p0->Opcode());
        vtn->init_req(2, shift_cnt_vtn);
      }
    } else {
      // General element-wise vector operation
      uint start = 1;
      uint end = p0->req();
      VectorNode::vector_operands(p0, &start, &end);
      for (uint j = start; j < end; j++) {
        VTransformNode* opd_vtn = get_or_make_vtnode_vector_input_at_index(pack, j);
        vtn->init_req(j, opd_vtn);
      }
    }
  }
}

void SuperWordVTransformBuilder::build_inputs_for_scalar_and_outer_vtnodes() {
  ResourceMark rm;
  VectorSet mapped_vtnodes;
  const GrowableArray<Node*>& body = _vloop_analyzer.body().body();

  for (int i = 0; i < body.length(); i++) {
    Node* n = body.at(i);
    if (_packset.get_pack(n) != nullptr) {
      // Check if any packed data node (such as the tail of a reduction pack) has uses OUTSIDE the loop!
      // Note: Store nodes have memory uses outside the loop (e.g. post-loop memory Phis), which must NOT
      // be wrapped in VTransformOuterNode because memory slice tails are updated to the final last_mem in
      // VTransform::apply_vectorization_for_each_vtnode after all StoreVectors in the schedule are applied.
      if (!n->is_Store()) {
        for (DUIterator_Fast imax, u = n->fast_outs(imax); u < imax; u++) {
          Node* user = n->fast_out(u);
          if (!_sw.in_bb(user)) {
            VTransformNode* user_vtn = _vtnode_map.at(user->_idx);
            if (user_vtn == nullptr) {
              user_vtn = new (_vtransform.arena()) VTransformOuterNode(_vtransform, user);
              map_node_to_vtnode(user, user_vtn);
            }
            for (uint j = 1; j < user->req(); j++) {
              if (user->in(j) == n && user_vtn->in_req(j) == nullptr) {
                user_vtn->init_req(j, get_vtnode(n));
              }
            }
          }
        }
      }
      continue;
    }

    VTransformNode* vtn = _vtnode_map.at(n->_idx);
    if (vtn == nullptr) {
      continue;
    }

    if (n->is_Phi()) {
      init_req_with_scalar(n, vtn, LoopNode::EntryControl);
      init_req_with_scalar(n, vtn, LoopNode::LoopBackControl);
    } else if (n->is_Mem()) {
      for (uint j = MemNode::Address; j < n->req(); j++) {
        init_req_with_scalar(n, vtn, j);
      }
      mapped_vtnodes.clear();
      add_memory_dependencies_of_node_to_vtnode(n, vtn, mapped_vtnodes);
    } else {
      for (uint j = 1; j < n->req(); j++) {
        init_req_with_scalar(n, vtn, j);
      }
    }
  }
}

VTransformNode* SuperWordVTransformBuilder::get_or_make_vtnode_vector_input_at_index(const Node_List* pack, const int index) {
  Node_List* in_pack = _packset.pack_input_at_index_or_null(pack, index);
  if (in_pack != nullptr) {
    return get_vtnode(in_pack->at(0));
  }

  Node* p0 = pack->at(0);
  Node* def0 = p0->in(index);

  // Check if all elements of pack have the exact same scalar input def0 -> Replicate!
  bool same_input = true;
  for (uint i = 1; i < pack->size(); i++) {
    if (pack->at(i)->in(index) != def0) {
      same_input = false;
      break;
    }
  }

  const VTransformVectorNodePrototype prototype = VTransformVectorNodePrototype::make_from_pack(pack, _vloop_analyzer.types());

  if (same_input) {
    VTransformNode* scalar_vtn = nullptr;
    if (_sw.in_bb(def0)) {
      scalar_vtn = get_vtnode(def0);
    } else {
      if (_vtnode_map.at(def0->_idx) == nullptr) {
        map_node_to_vtnode(def0, new (_vtransform.arena()) VTransformInputScalarNode(_vtransform, def0));
      }
      scalar_vtn = get_vtnode(def0);
    }
    return new (_vtransform.arena()) VTransformReplicateVectorNode(_vtransform, prototype, scalar_vtn);
  }

  // Check if input is PopulateIndex: [iv, iv+1, iv+2, ...]
  if (_sw.is_populate_index_input(pack, index)) {
    VTransformNode* iv_vtn = get_vtnode(def0);
    return new (_vtransform.arena()) VTransformPopulateIndexVectorNode(_vtransform, prototype, iv_vtn, _sw.velt_type(p0));
  }

  // Otherwise pack distinct scalar inputs into a PackVectorNode
  Node_List* scalar_inputs = new (_vtransform.arena()) Node_List(_vtransform.arena());
  for (uint i = 0; i < pack->size(); i++) {
    scalar_inputs->push(pack->at(i)->in(index));
  }
  VTransformPackVectorNode* pack_vtn = new (_vtransform.arena()) VTransformPackVectorNode(_vtransform, scalar_inputs, prototype);
  for (uint i = 0; i < pack->size(); i++) {
    Node* s = pack->at(i)->in(index);
    VTransformNode* s_vtn = nullptr;
    if (_sw.in_bb(s)) {
      s_vtn = get_vtnode(s);
    } else {
      if (_vtnode_map.at(s->_idx) == nullptr) {
        map_node_to_vtnode(s, new (_vtransform.arena()) VTransformInputScalarNode(_vtransform, s));
      }
      s_vtn = get_vtnode(s);
    }
    pack_vtn->init_req(i, s_vtn);
  }
  return pack_vtn;
}

void SuperWordVTransformBuilder::init_req_with_scalar(Node* n, VTransformNode* vtn, const int index) {
  Node* def = n->in(index);
  if (def == nullptr) {
    return;
  }
  VTransformNode* def_vtn = _vtnode_map.at(def->_idx);
  if (def_vtn == nullptr) {
    def_vtn = new (_vtransform.arena()) VTransformInputScalarNode(_vtransform, def);
    map_node_to_vtnode(def, def_vtn);
  }
  vtn->init_req(index, def_vtn);
}

void SuperWordVTransformBuilder::add_memory_dependencies_of_node_to_vtnode(Node* n,
                                                                           VTransformNode* vtnode,
                                                                           VectorSet& mapped_vtnodes) {
  const VLoopDependencyGraph::DependencyNode* dn = _vloop_analyzer.dependency_graph().dependency_node(n);
  if (dn == nullptr) {
    return;
  }
  for (uint i = 0; i < dn->mem_pred_length(); i++) {
    MemNode* pred = dn->mem_pred_at(i);
    if (_sw.in_bb(pred)) {
      VTransformNode* pred_vtn = get_vtnode(pred);
      if (pred_vtn != vtnode && !mapped_vtnodes.test_set(pred_vtn->idx())) {
        vtnode->add_weak_memory_edge(pred_vtn);
      }
    }
  }
}
