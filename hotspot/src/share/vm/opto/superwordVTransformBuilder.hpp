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

#ifndef SHARE_VM_OPTO_SUPERWORDVTRANSFORMBUILDER_HPP
#define SHARE_VM_OPTO_SUPERWORDVTRANSFORMBUILDER_HPP

#include "opto/superword.hpp"
#include "opto/vtransform.hpp"

class SuperWordVTransformBuilder : public StackObj {
private:
  const SuperWord& _sw;
  const VLoopAnalyzer& _vloop_analyzer;
  const PackSet& _packset;
  VTransform& _vtransform;

  // Map from scalar Node::_idx -> VTransformNode*
  GrowableArray<VTransformNode*> _vtnode_map;

public:
  SuperWordVTransformBuilder(const SuperWord& sw, VTransform& vtransform) :
    _sw(sw),
    _vloop_analyzer(sw.vloop_analyzer()),
    _packset(sw.packset()),
    _vtransform(vtransform),
    _vtnode_map(vtransform.arena(), sw.phase()->C->unique(), sw.phase()->C->unique(), nullptr)
  {
    assert(!_packset.is_empty(), "must have packs");
    build();
  }
  NONCOPYABLE(SuperWordVTransformBuilder);

private:
  void build();

  VTransformVectorNode* make_vector_vtnode_for_pack(const Node_List* pack) const;
  VTransformScalarNode* make_scalar_vtnode_for_node(Node* n) const;
  void build_inputs_for_vector_vtnodes(GrowableArray<VTransformNode*>& vtnodes_for_packs);
  void build_inputs_for_scalar_and_outer_vtnodes();

  VTransformNode* get_vtnode(const Node* n) const {
    VTransformNode* vtn = (n->_idx < (uint)_vtnode_map.length()) ? _vtnode_map.at(n->_idx) : nullptr;
    assert(vtn != nullptr, "must have vtnode");
    return vtn;
  }

  VTransformNode* get_or_make_vtnode_vector_input_at_index(const Node_List* pack, const int index);

  void map_node_to_vtnode(Node* n, VTransformNode* vtnode) {
    assert(n->_idx >= (uint)_vtnode_map.length() || _vtnode_map.at(n->_idx) == nullptr, "only map once");
    _vtnode_map.at_put_grow(n->_idx, vtnode, nullptr);
  }

  void map_all_nodes_in_pack_to_vtnode(const Node_List* pack, VTransformVectorNode* vtnode) {
    for (uint i = 0; i < pack->size(); i++) {
      map_node_to_vtnode(pack->at(i), vtnode);
    }
  }

  void init_req_with_scalar(Node* n, VTransformNode* vtn, const int index);
  void add_memory_dependencies_of_node_to_vtnode(Node* n, VTransformNode* vtnode, VectorSet& mapped_vtnodes);
};

#endif // SHARE_VM_OPTO_SUPERWORDVTRANSFORMBUILDER_HPP
