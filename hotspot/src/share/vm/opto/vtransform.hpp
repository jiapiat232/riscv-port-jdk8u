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

#ifndef SHARE_VM_OPTO_VTRANSFORM_HPP
#define SHARE_VM_OPTO_VTRANSFORM_HPP

#include "opto/node.hpp"
#include "opto/vectorization.hpp"
#include "utilities/growableArray.hpp"

// VTransform models the C2 optimization transformations for loop vectorization
// (modeled after LLVM's VPlan).
//
// Once an auto-vectorizer (such as SuperWord) has decided how to vectorize a loop,
// it constructs a VTransformGraph of VTransformNodes (vtnodes) representing both
// the scalar and vector operations in the transformed loop.
//
// Life-cycle of VTransform:
//   1. Construct VTransformGraph (e.g., via SuperWordVTransformBuilder).
//   2. Schedule: linearized topological ordering + store-to-load forwarding failure detection.
//   3. Cost-model & Profitability analysis: compare scalar loop cost vs VTransform cost.
//   4. Optimize VTransformGraph (e.g., move non-strict-order reductions out of the loop).
//   5. Apply: lower VTransformNodes back into C2 Ideal nodes (ONLY mutating the C2 graph at this final step!).

class VTransformNode;
class VTransformScalarNode;
class VTransformLoopPhiNode;
class VTransformDataScalarNode;
class VTransformMemopScalarNode;
class VTransformInputScalarNode;
class VTransformOuterNode;
class VTransformVectorNode;
class VTransformElementWiseVectorNode;
class VTransformMacroLogicVectorNode;
class VTransformBoolVectorNode;
class VTransformReductionVectorNode;
class VTransformPhiVectorNode;
class VTransformReplicateVectorNode;
class VTransformConvI2LVectorNode;
class VTransformShiftCountVectorNode;
class VTransformPopulateIndexVectorNode;
class VTransformPackVectorNode;
class VTransformLoadVectorNode;
class VTransformStoreVectorNode;

// Result of applying a VTransformNode to produce a C2 Node
class VTransformApplyResult : public StackObj {
private:
  Node* const _node;
  const uint _vector_length;
  const uint _element_size; // in bytes (0 for scalar)

  VTransformApplyResult(Node* node, uint vector_length, uint element_size) :
    _node(node),
    _vector_length(vector_length),
    _element_size(element_size) {}

public:
  static VTransformApplyResult make_empty() {
    return VTransformApplyResult(nullptr, 0, 0);
  }

  static VTransformApplyResult make_scalar(Node* n) {
    assert(n != nullptr, "must have node");
    return VTransformApplyResult(n, 0, 0);
  }

  static VTransformApplyResult make_vector(Node* vn, uint vector_length, uint element_size) {
    assert(vn != nullptr && (vn->is_Vector() || vn->is_LoadVector() || vn->is_StoreVector() || vn->is_Reduction() || vn->is_Phi()), "must be vector-like");
    assert(vector_length > 1 && element_size > 0, "valid vector dimensions");
    return VTransformApplyResult(vn, vector_length, element_size);
  }

  Node* node() const { return _node; }
  uint vector_length() const { return _vector_length; }
  uint element_size() const { return _element_size; }
  uint byte_width() const { return _vector_length * _element_size; }

#ifndef PRODUCT
  void trace(const VTransformNode* vtnode) const;
#endif
};

// State maintained while applying VTransformGraph to C2 Ideal graph
class VTransformApplyState : public StackObj {
private:
  const VLoopAnalyzer& _vloop_analyzer;

  // Map from vtnode->_idx to transformed C2 Node*
  GrowableArray<Node*> _vtnode_idx_to_transformed_node;

  // Current memory state for each alias_idx
  GrowableArray<Node*> _memory_states;

public:
  VTransformApplyState(const VLoopAnalyzer& vloop_analyzer, int num_vtnodes) :
    _vloop_analyzer(vloop_analyzer),
    _vtnode_idx_to_transformed_node(num_vtnodes, num_vtnodes, nullptr),
    _memory_states(vloop_analyzer.memory_slices().inputs().length(),
                   vloop_analyzer.memory_slices().inputs().length(),
                   nullptr)
  {
    const GrowableArray<Node*>& inputs = vloop_analyzer.memory_slices().inputs();
    for (int i = 0; i < inputs.length(); i++) {
      _memory_states.at_put(i, inputs.at(i));
    }
  }
  NONCOPYABLE(VTransformApplyState);

  const VLoopAnalyzer& vloop_analyzer() const { return _vloop_analyzer; }
  const VLoop& vloop()                  const { return _vloop_analyzer.vloop(); }
  PhaseIdealLoop* phase()               const { return vloop().phase(); }

  void set_transformed_node(const VTransformNode* vtn, Node* n);
  Node* transformed_node(const VTransformNode* vtn) const;

  Node* memory_state(int alias_idx) const {
    return _memory_states.at(alias_idx);
  }
  Node* memory_state(MemNode* mem) const {
    int alias_idx = phase()->C->get_alias_index(mem->adr_type());
    return memory_state(alias_idx);
  }
  void set_memory_state(MemNode* mem, Node* state) {
    int alias_idx = phase()->C->get_alias_index(mem->adr_type());
    _memory_states.at_put(alias_idx, state);
  }
};

struct VTransformVectorNodePrototype {
private:
  int _opcode;
  uint _vlen;
  BasicType _bt;

public:
  VTransformVectorNodePrototype(int opcode, uint vlen, BasicType bt) :
    _opcode(opcode), _vlen(vlen), _bt(bt) {}

  static VTransformVectorNodePrototype make_from_pack(const Node_List* pack, const VLoopTypes& types) {
    Node* p0 = pack->at(0);
    return VTransformVectorNodePrototype(p0->Opcode(), pack->size(), types.velt_basic_type(p0));
  }

  int opcode()      const { return _opcode; }
  uint vlen()       const { return _vlen; }
  BasicType bt()    const { return _bt; }
  int element_size() const { return type2aelembytes(_bt); }
};

class VTransformGraph : public StackObj {
private:
  Arena& _arena;
  int _next_vtnode_idx;
  GrowableArray<VTransformNode*> _vtnodes;
  GrowableArray<VTransformNode*> _schedule;

public:
  VTransformGraph(Arena& arena) :
    _arena(arena),
    _next_vtnode_idx(0),
    _vtnodes(&arena, 64, 0, nullptr),
    _schedule(&arena, 64, 0, nullptr) {}
  NONCOPYABLE(VTransformGraph);

  int new_vtnode_idx() { return _next_vtnode_idx++; }
  int num_vtnodes() const { return _next_vtnode_idx; }
  void add_vtnode(VTransformNode* vtnode);

  const GrowableArray<VTransformNode*>& vtnodes() const { return _vtnodes; }
  const GrowableArray<VTransformNode*>& get_schedule() const {
    assert(is_scheduled(), "must be scheduled already");
    return _schedule;
  }

  bool is_scheduled() const { return _schedule.is_nonempty(); }
  bool schedule();
  bool has_Store_to_Load_forwarding_failure(const VLoopAnalyzer& vloop_analyzer) const;
  float cost(const VLoopAnalyzer& vloop_analyzer, bool is_A_before_B_decided) const;

  void mark_vtnodes_in_loop(VectorSet& in_loop) const;

  NOT_PRODUCT( void print() const; )

private:
  void collect_nodes_Without_strong_in_edges(GrowableArray<VTransformNode*>& worklist,
                                             GrowableArray<int>& in_degrees) const;
};

class VTransform : public StackObj {
private:
  const VLoopAnalyzer& _vloop_analyzer;
  Arena _arena;
  VTransformGraph _graph;

public:
  VTransform(const VLoopAnalyzer& vloop_analyzer) :
    _vloop_analyzer(vloop_analyzer),
    _arena(mtCompiler),
    _graph(_arena) {}
  NONCOPYABLE(VTransform);

  Arena* arena()                        { return &_arena; }
  const VLoopAnalyzer& vloop_analyzer() const { return _vloop_analyzer; }
  VTransformGraph& graph()              { return _graph; }
  const VTransformGraph& graph()  const { return _graph; }

  bool schedule() { return _graph.schedule(); }
  bool has_Store_to_Load_forwarding_failure() const {
    return _graph.has_Store_to_Load_forwarding_failure(_vloop_analyzer);
  }
  bool is_profitable() const;
  void optimize();
  void apply();

private:
  const VLoop& vloop()            const { return _vloop_analyzer.vloop(); }
  PhaseIdealLoop* phase()         const { return vloop().phase(); }
  void apply_vectorization_for_each_vtnode(uint& max_vector_length, uint& max_byte_width) const;
};

// Base class for nodes in VTransformGraph
class VTransformNode : public ResourceObj {
private:
  const int _idx;
  GrowableArray<VTransformNode*> _in;
  GrowableArray<VTransformNode*> _out;
  uint _req; // Inputs [0, _req) are strong data/control edges; [_req, _in.length()) are weak/memory dependency edges

protected:
  VTransformNode(VTransform& vtransform, const uint req) :
    _idx(vtransform.graph().new_vtnode_idx()),
    _in(vtransform.arena(), req, req, nullptr),
    _out(vtransform.arena(), 4, 0, nullptr),
    _req(req)
  {
    vtransform.graph().add_vtnode(this);
  }
  NONCOPYABLE(VTransformNode);

  void register_new_node_from_vectorization(VTransformApplyState& apply_state, Node* vn, Node* original) const;
  void register_new_node_from_vectorization_and_replace_scalar_nodes(VTransformApplyState& apply_state, Node* vn, const Node_List& nodes) const;

public:
  int idx()  const { return _idx; }
  uint req() const { return _req; }
  uint len() const { return _in.length(); }

  void init_req(uint i, VTransformNode* n) {
    assert(i < _req, "must be strong edge");
    assert(_in.at(i) == nullptr, "not yet initialized");
    if (n != nullptr) {
      _in.at_put(i, n);
      n->add_out(this);
    }
  }

  void set_req(uint i, VTransformNode* n) {
    assert(i < _req, "must be strong edge");
    VTransformNode* old = _in.at(i);
    if (old != nullptr) {
      old->del_out(this);
    }
    _in.at_put(i, n);
    if (n != nullptr) {
      n->add_out(this);
    }
  }

  void swap_req(uint i, uint j) {
    assert(i < _req && j < _req, "must be strong edges");
    _in.swap(i, j);
  }

  void add_strong_edge(VTransformNode* n) {
    assert(n != nullptr, "not null");
    assert((uint)_in.length() == _req, "must add strong edges before weak edges");
    _in.push(n);
    _req++;
    n->add_out(this);
  }

  void add_weak_memory_edge(VTransformNode* n) {
    assert(n != nullptr, "not null");
    if (!has_in(n)) {
      _in.push(n);
      n->add_out(this);
    }
  }

  bool has_in(VTransformNode* n) const {
    return _in.contains(n);
  }

  VTransformNode* in_req(uint i) const {
    assert(i < _req, "in bounds");
    return _in.at(i);
  }

  VTransformNode* in_all(uint i) const {
    assert(i < (uint)_in.length(), "in bounds");
    return _in.at(i);
  }

  uint outs() const { return _out.length(); }
  VTransformNode* out(uint i) const { return _out.at(i); }

  void add_out(VTransformNode* n) { _out.push(n); }
  void del_out(VTransformNode* n) { _out.remove(n); }

  bool is_alive() const { return true; }

  virtual const char* name() const = 0;
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const = 0;
  virtual bool optimize(VTransform& vtransform, const VectorSet& in_loop) { return false; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const = 0;

  virtual VTransformScalarNode*        isa_Scalar()        { return nullptr; }
  virtual VTransformLoopPhiNode*       isa_LoopPhi()       { return nullptr; }
  virtual VTransformDataScalarNode*    isa_DataScalar()    { return nullptr; }
  virtual VTransformMemopScalarNode*   isa_MemopScalar()   { return nullptr; }
  virtual VTransformInputScalarNode*   isa_InputScalar()   { return nullptr; }
  virtual VTransformOuterNode*         isa_Outer()         { return nullptr; }
  virtual VTransformVectorNode*        isa_Vector()        { return nullptr; }
  virtual VTransformReductionVectorNode* isa_ReductionVector() { return nullptr; }
  virtual VTransformPhiVectorNode*     isa_PhiVector()     { return nullptr; }
  virtual VTransformBoolVectorNode*    isa_BoolVector()    { return nullptr; }
  virtual VTransformLoadVectorNode*    isa_LoadVector()    { return nullptr; }
  virtual VTransformStoreVectorNode*   isa_StoreVector()   { return nullptr; }

  virtual const VTransformScalarNode*        isa_Scalar()        const { return nullptr; }
  virtual const VTransformLoopPhiNode*       isa_LoopPhi()       const { return nullptr; }
  virtual const VTransformDataScalarNode*    isa_DataScalar()    const { return nullptr; }
  virtual const VTransformMemopScalarNode*   isa_MemopScalar()   const { return nullptr; }
  virtual const VTransformInputScalarNode*   isa_InputScalar()   const { return nullptr; }
  virtual const VTransformOuterNode*         isa_Outer()         const { return nullptr; }
  virtual const VTransformVectorNode*        isa_Vector()        const { return nullptr; }
  virtual const VTransformReductionVectorNode* isa_ReductionVector() const { return nullptr; }
  virtual const VTransformPhiVectorNode*     isa_PhiVector()     const { return nullptr; }
  virtual const VTransformBoolVectorNode*    isa_BoolVector()    const { return nullptr; }
  virtual const VTransformLoadVectorNode*    isa_LoadVector()    const { return nullptr; }
  virtual const VTransformStoreVectorNode*   isa_StoreVector()   const { return nullptr; }

  bool is_load_in_loop() const {
    return (isa_LoadVector() != nullptr) ||
           (isa_MemopScalar() != nullptr && node()->is_Load());
  }
  bool is_store_in_loop() const {
    return (isa_StoreVector() != nullptr) ||
           (isa_MemopScalar() != nullptr && node()->is_Store());
  }
  virtual Node* node() const { return nullptr; }
  virtual VPointer approximate_vpointer(const VLoopAnalyzer& vloop_analyzer) const {
    return VPointer::make_empty(vloop_analyzer.vloop());
  }

  NOT_PRODUCT( void print() const; )
  NOT_PRODUCT( virtual void print_spec() const {} )
  NOT_PRODUCT( void print_node_idx(const Node* n) const; )
  NOT_PRODUCT( void print_node_ids(const Node_List& nodes) const; )
};

// Base class for scalar nodes in the loop
class VTransformScalarNode : public VTransformNode {
protected:
  Node* const _node;

  VTransformScalarNode(VTransform& vtransform, Node* n, uint req) :
    VTransformNode(vtransform, req), _node(n)
  {
    assert(n != nullptr, "must have scalar node");
  }

  void apply_backedge(VTransformApplyState& apply_state) const;

public:
  virtual Node* node() const { return _node; }
  virtual VTransformScalarNode* isa_Scalar() { return this; }
  virtual const VTransformScalarNode* isa_Scalar() const { return this; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const {
    if (vloop_analyzer.has_zero_cost(_node)) {
      return 0.0f;
    }
    return vloop_analyzer.cost_for_scalar_node(_node->Opcode());
  }
  NOT_PRODUCT( virtual void print_spec() const; )
};

// Scalar Phi at loop head
class VTransformLoopPhiNode : public VTransformScalarNode {
public:
  VTransformLoopPhiNode(VTransform& vtransform, PhiNode* phi) :
    VTransformScalarNode(vtransform, phi, 3) {}

  virtual const char* name() const { return "LoopPhi"; }
  virtual VTransformLoopPhiNode* isa_LoopPhi() { return this; }
  virtual const VTransformLoopPhiNode* isa_LoopPhi() const { return this; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const { return 0.0f; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
  void apply_backedge(VTransformApplyState& apply_state) const;
};

// Non-memory, non-Phi scalar operation inside the loop
class VTransformDataScalarNode : public VTransformScalarNode {
public:
  VTransformDataScalarNode(VTransform& vtransform, Node* n) :
    VTransformScalarNode(vtransform, n, n->req()) {}

  virtual const char* name() const { return "DataScalar"; }
  virtual VTransformDataScalarNode* isa_DataScalar() { return this; }
  virtual const VTransformDataScalarNode* isa_DataScalar() const { return this; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// Scalar Load or Store inside the loop (unvectorized)
class VTransformMemopScalarNode : public VTransformScalarNode {
public:
  VTransformMemopScalarNode(VTransform& vtransform, MemNode* n) :
    VTransformScalarNode(vtransform, n, n->req()) {}

  virtual const char* name() const { return "MemopScalar"; }
  virtual VTransformMemopScalarNode* isa_MemopScalar() { return this; }
  virtual const VTransformMemopScalarNode* isa_MemopScalar() const { return this; }
  virtual VPointer approximate_vpointer(const VLoopAnalyzer& vloop_analyzer) const {
    return vloop_analyzer.vpointers().vpointer(_node->as_Mem());
  }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// Node outside the loop that serves as an input to nodes inside the loop
class VTransformInputScalarNode : public VTransformScalarNode {
public:
  VTransformInputScalarNode(VTransform& vtransform, Node* n) :
    VTransformScalarNode(vtransform, n, 0) {}

  virtual const char* name() const { return "InputScalar"; }
  virtual VTransformInputScalarNode* isa_InputScalar() { return this; }
  virtual const VTransformInputScalarNode* isa_InputScalar() const { return this; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const { return 0.0f; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// Node outside the loop that consumes outputs from inside the loop (e.g. after-loop uses of reductions)
class VTransformOuterNode : public VTransformScalarNode {
public:
  VTransformOuterNode(VTransform& vtransform, Node* n) :
    VTransformScalarNode(vtransform, n, n->req()) {}

  virtual const char* name() const { return "Outer"; }
  virtual VTransformOuterNode* isa_Outer() { return this; }
  virtual const VTransformOuterNode* isa_Outer() const { return this; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const { return 0.0f; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// Base class for vector nodes
class VTransformVectorNode : public VTransformNode {
protected:
  const VTransformVectorNodePrototype _prototype;
  Node_List _nodes; // Original scalar nodes packed into this vector node (empty for synthetic vector nodes like Replicate)

  VTransformVectorNode(VTransform& vtransform, uint req, const VTransformVectorNodePrototype& prototype) :
    VTransformNode(vtransform, req),
    _prototype(prototype),
    _nodes(vtransform.arena()) {}

  void init_nodes(const Node_List* pack) {
    assert(_nodes.size() == 0, "only init once");
    for (uint i = 0; i < pack->size(); i++) {
      _nodes.push(pack->at(i));
    }
  }

public:
  const VTransformVectorNodePrototype& prototype() const { return _prototype; }
  const Node_List& nodes() const { return _nodes; }
  int opcode() const { return _prototype.opcode(); }
  uint vlen() const { return _prototype.vlen(); }
  BasicType element_basic_type() const { return _prototype.bt(); }

  virtual VTransformVectorNode* isa_Vector() { return this; }
  virtual const VTransformVectorNode* isa_Vector() const { return this; }

  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const {
    return vloop_analyzer.cost_for_vector_node(opcode(), vlen(), element_basic_type());
  }

  NOT_PRODUCT( virtual void print_spec() const; )
};

// Standard element-wise vector operation (AddV, SubV, MulV, DivV, LShiftV, RShiftV, AndV, OrV, XorV, etc.)
class VTransformElementWiseVectorNode : public VTransformVectorNode {
  const bool _is_var_shift;
public:
  VTransformElementWiseVectorNode(VTransform& vtransform,
                                  const Node_List* pack,
                                  const VTransformVectorNodePrototype& prototype,
                                  uint req,
                                  bool is_var_shift = false) :
    VTransformVectorNode(vtransform, req, prototype),
    _is_var_shift(is_var_shift)
  {
    init_nodes(pack);
  }

  // Constructor for synthetic ElementWiseVectorNode (e.g., created during optimize() for vector accumulator)
  VTransformElementWiseVectorNode(VTransform& vtransform,
                                  uint req,
                                  const VTransformVectorNodePrototype& prototype) :
    VTransformVectorNode(vtransform, req, prototype),
    _is_var_shift(false)
  {
    _nodes.push(nullptr); // placeholder for register_new_node_from_vectorization
  }

  virtual const char* name() const { return "ElementWiseVector"; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// Vector Bool test (for CMove mask condition)
class VTransformBoolTest {
private:
  const BoolTest::mask _mask;
  const bool _is_negated;
public:
  VTransformBoolTest(BoolTest::mask mask, bool is_negated) : _mask(mask), _is_negated(is_negated) {}
  BoolTest::mask mask() const { return _mask; }
  bool is_negated() const { return _is_negated; }
};

class VTransformBoolVectorNode : public VTransformVectorNode {
private:
  const VTransformBoolTest _test;
public:
  VTransformBoolVectorNode(VTransform& vtransform,
                           const Node_List* pack,
                           const VTransformVectorNodePrototype& prototype,
                           VTransformBoolTest test) :
    VTransformVectorNode(vtransform, 2, prototype),
    _test(test)
  {
    init_nodes(pack);
  }

  VTransformBoolTest test() const { return _test; }
  virtual const char* name() const { return "BoolVector"; }
  virtual VTransformBoolVectorNode* isa_BoolVector() { return this; }
  virtual const VTransformBoolVectorNode* isa_BoolVector() const { return this; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const { return 0.0f; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
  NOT_PRODUCT( virtual void print_spec() const; )
};

// Vector Reduction node (AddReductionV, MulReductionV, MinReductionV, MaxReductionV, And/Or/XorReductionV)
class VTransformReductionVectorNode : public VTransformVectorNode {
public:
  VTransformReductionVectorNode(VTransform& vtransform,
                                const Node_List* pack,
                                const VTransformVectorNodePrototype& prototype) :
    VTransformVectorNode(vtransform, 2, prototype)
  {
    init_nodes(pack);
  }

  // Constructor for synthetic ReductionVectorNode moved outside loop during optimize()
  VTransformReductionVectorNode(VTransform& vtransform,
                                Node* first_scalar,
                                const VTransformVectorNodePrototype& prototype) :
    VTransformVectorNode(vtransform, 2, prototype)
  {
    _nodes.push(first_scalar);
  }

  int vector_reduction_opcode() const {
    return ReductionNode::opcode(opcode(), element_basic_type());
  }
  bool requires_strict_order() const {
    return ReductionNode::auto_vectorization_requires_strict_order(vector_reduction_opcode());
  }

  virtual const char* name() const { return "ReductionVector"; }
  virtual VTransformReductionVectorNode* isa_ReductionVector() { return this; }
  virtual const VTransformReductionVectorNode* isa_ReductionVector() const { return this; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const {
    if (in_req(0) == nullptr && in_req(1) == nullptr) {
      return 0.0f;
    }
    bool is_moved_out_of_loop = (outs() > 0);
    for (uint i = 0; i < outs(); i++) {
      if (out(i)->isa_Outer() == nullptr) {
        is_moved_out_of_loop = false;
        break;
      }
    }
    if (is_moved_out_of_loop) {
      return 0.0f;
    }
    return vloop_analyzer.cost_for_vector_reduction_node(opcode(), vlen(), element_basic_type(), requires_strict_order());
  }
  virtual bool optimize(VTransform& vtransform, const VectorSet& in_loop);
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;

private:
  bool optimize_move_non_strict_order_reductions_out_of_loop(VTransform& vtransform, const VectorSet& in_loop);
};

// Vector Phi at loop head (created when moving non-strict-order reduction out of loop)
class VTransformPhiVectorNode : public VTransformVectorNode {
public:
  VTransformPhiVectorNode(VTransform& vtransform,
                          const VTransformVectorNodePrototype& prototype) :
    VTransformVectorNode(vtransform, 3, prototype) {}

  virtual const char* name() const { return "PhiVector"; }
  virtual VTransformPhiVectorNode* isa_PhiVector() { return this; }
  virtual const VTransformPhiVectorNode* isa_PhiVector() const { return this; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const { return 0.0f; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
  void apply_backedge(VTransformApplyState& apply_state) const;
};

// Replicate scalar value into a vector (e.g. loop-invariant scalar operand)
class VTransformReplicateVectorNode : public VTransformVectorNode {
public:
  VTransformReplicateVectorNode(VTransform& vtransform,
                                const VTransformVectorNodePrototype& prototype,
                                VTransformNode* scalar_input) :
    VTransformVectorNode(vtransform, 1, prototype)
  {
    init_req(0, scalar_input);
  }

  virtual const char* name() const { return "ReplicateVector"; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const {
    // If scalar input is outside loop (InputScalar), Replicate will be hoisted out of loop -> 0 in-loop cost!
    if (in_req(0)->isa_InputScalar() != nullptr) {
      return 0.0f;
    }
    return VTransformVectorNode::cost(vloop_analyzer);
  }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// Vector ShiftCount node (LShiftCntV / RShiftCntV)
class VTransformShiftCountVectorNode : public VTransformVectorNode {
private:
  const juint _mask;
  const int _shift_opcode;
public:
  VTransformShiftCountVectorNode(VTransform& vtransform,
                                 const VTransformVectorNodePrototype& prototype,
                                 VTransformNode* shift_cnt_input,
                                 juint mask,
                                 int shift_opcode) :
    VTransformVectorNode(vtransform, 1, prototype),
    _mask(mask),
    _shift_opcode(shift_opcode)
  {
    init_req(0, shift_cnt_input);
  }

  virtual const char* name() const { return "ShiftCountVector"; }
  virtual float cost(const VLoopAnalyzer& vloop_analyzer) const {
    if (in_req(0)->isa_InputScalar() != nullptr) {
      return 0.0f;
    }
    return VTransformVectorNode::cost(vloop_analyzer);
  }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// PopulateIndexNode (vector of [iv, iv+1, iv+2, ...])
class VTransformPopulateIndexVectorNode : public VTransformVectorNode {
private:
  const Type* const _velt_type;
public:
  VTransformPopulateIndexVectorNode(VTransform& vtransform,
                                    const VTransformVectorNodePrototype& prototype,
                                    VTransformNode* iv_input,
                                    const Type* velt_type) :
    VTransformVectorNode(vtransform, 1, prototype),
    _velt_type(velt_type)
  {
    init_req(0, iv_input);
  }

  virtual const char* name() const { return "PopulateIndexVector"; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// Pack multiple scalar values into a vector
class VTransformPackVectorNode : public VTransformVectorNode {
public:
  VTransformPackVectorNode(VTransform& vtransform,
                           const Node_List* pack,
                           const VTransformVectorNodePrototype& prototype) :
    VTransformVectorNode(vtransform, pack->size(), prototype)
  {
    init_nodes(pack);
  }

  virtual const char* name() const { return "PackVector"; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// LoadVectorNode
class VTransformLoadVectorNode : public VTransformVectorNode {
private:
  const VPointer _vpointer;
  const TypePtr* const _adr_type;
  const LoadNode::ControlDependency _control_dependency;
public:
  VTransformLoadVectorNode(VTransform& vtransform,
                           const Node_List* pack,
                           const VTransformVectorNodePrototype& prototype,
                           const VPointer& vpointer,
                           const TypePtr* adr_type,
                           LoadNode::ControlDependency control_dependency) :
    VTransformVectorNode(vtransform, 3, prototype),
    _vpointer(vpointer.make_with_size(prototype.vlen() * prototype.element_size())),
    _adr_type(adr_type),
    _control_dependency(control_dependency)
  {
    init_nodes(pack);
  }

  virtual const char* name() const { return "LoadVector"; }
  virtual VTransformLoadVectorNode* isa_LoadVector() { return this; }
  virtual const VTransformLoadVectorNode* isa_LoadVector() const { return this; }
  virtual Node* node() const { return _nodes.at(0); }
  virtual VPointer approximate_vpointer(const VLoopAnalyzer& vloop_analyzer) const { return _vpointer; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

// StoreVectorNode
class VTransformStoreVectorNode : public VTransformVectorNode {
private:
  const VPointer _vpointer;
  const TypePtr* const _adr_type;
public:
  VTransformStoreVectorNode(VTransform& vtransform,
                            const Node_List* pack,
                            const VTransformVectorNodePrototype& prototype,
                            const VPointer& vpointer,
                            const TypePtr* adr_type) :
    VTransformVectorNode(vtransform, 4, prototype),
    _vpointer(vpointer.make_with_size(prototype.vlen() * prototype.element_size())),
    _adr_type(adr_type)
  {
    init_nodes(pack);
  }

  virtual const char* name() const { return "StoreVector"; }
  virtual VTransformStoreVectorNode* isa_StoreVector() { return this; }
  virtual const VTransformStoreVectorNode* isa_StoreVector() const { return this; }
  virtual Node* node() const { return _nodes.at(0); }
  virtual VPointer approximate_vpointer(const VLoopAnalyzer& vloop_analyzer) const { return _vpointer; }
  virtual VTransformApplyResult apply(VTransformApplyState& apply_state) const;
};

#endif // SHARE_VM_OPTO_VTRANSFORM_HPP
