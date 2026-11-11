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

#ifndef SHARE_VM_OPTO_VECTORIZATION_HPP
#define SHARE_VM_OPTO_VECTORIZATION_HPP

#include "libadt/vectset.hpp"
#include "opto/loopnode.hpp"
#include "opto/matcher.hpp"
#include "opto/mempointer.hpp"
#include "utilities/growableArray.hpp"

// Code in this file and the correspondingcpp file is used for loop auto-vectorization,
// currently implemented with the SuperWord algorithm (opto/superword.hpp).

class VStatus : public StackObj {
private:
  const char* _failure_reason;

  explicit VStatus(const char* failure_reason) : _failure_reason(failure_reason) {}
public:
  static VStatus make_success() {
    return VStatus(nullptr);
  }

  static VStatus make_failure(const char* failure_reason) {
    assert(failure_reason != nullptr, "must have a reason");
    return VStatus(failure_reason);
  }

  bool is_success() const { return _failure_reason == nullptr; }
  const char* failure_reason() const {
    assert(!is_success(), "must be failure");
    return _failure_reason;
  }
};

// Analyze CountedLoop and prepare basic structures for auto-vectorization.
class VLoop : public StackObj {
private:
  PhaseIdealLoop* const _phase;
  IdealLoopTree* const _lpt;

  CountedLoopNode* _cl;
  CountedLoopEndNode* _cl_exit;
  CountedLoopEndNode* _pre_loop_end; // Might be null if no pre-loop found, or UseSubwordForMaxVector is disabled
  PhiNode* _iv;

  const bool _allow_cfg;

  // Nodes in the loop body (basic block)
  VectorSet _in_bb;

public:
  VLoop(IdealLoopTree* lpt, bool allow_cfg = false) :
    _phase(lpt->_phase),
    _lpt(lpt),
    _cl(nullptr),
    _cl_exit(nullptr),
    _pre_loop_end(nullptr),
    _iv(nullptr),
    _allow_cfg(allow_cfg),
    _in_bb(lpt->_phase->C->comp_arena())
  {
    assert(_lpt->is_counted(), "must be counted loop");
  }

  NONCOPYABLE(VLoop);

  PhaseIdealLoop* phase()         const { return _phase; }
  IdealLoopTree* lpt()            const { return _lpt; }
  CountedLoopNode* cl()           const { return _cl; }
  CountedLoopEndNode* cl_exit()   const { return _cl_exit; }
  PhiNode* iv()                   const { return _iv; }
  int iv_stride()                 const { return cl()->stride_con(); }
  bool allow_cfg()                const { return _allow_cfg; }

  bool is_pre_loop_end_found() const { return _pre_loop_end != nullptr; }
  CountedLoopEndNode* pre_loop_end() const {
    assert(is_pre_loop_end_found(), "must have found pre-loop");
    return _pre_loop_end;
  }
  CountedLoopNode* pre_loop_head() const {
    CountedLoopNode* head = pre_loop_end()->loopnode();
    assert(head != nullptr, "must find head");
    return head;
  }

  // Note: AlignVector requires that all vector references are aligned to the vector width
  // in memory. If the hardware allows misaligned vector memory references, then we do not
  // need to align the vectors in software.
  static bool vectors_should_be_aligned() { return !Matcher::misaligned_vectors_ok() || AlignVector; }

  // Is node in basic block (loop)
  bool in_bb(const Node* n) const {
    return n != nullptr && _in_bb.test(n->_idx) != 0;
  }

  bool is_trace_align_vector() const {
    NOT_PRODUCT(return TraceSuperWord;)
    return false;
  }

#ifndef PRODUCT
  bool is_trace_preconditions() const {
    return TraceSuperWord;
  }

  bool is_trace_loop_analyzer() const {
    return TraceSuperWord;
  }

  bool is_trace_memory_slices() const {
    return TraceSuperWord;
  }

  bool is_trace_body() const {
    return TraceSuperWord;
  }

  bool is_trace_types() const {
    return TraceSuperWord;
  }

  bool is_trace_speculative_aliasing_checks() const {
    return TraceSuperWord;
  }

  bool is_trace_speculative_runtime_checks() const {
    return TraceSuperWord;
  }

  bool is_trace_vpointers() const {
    return TraceSuperWord;
  }

  bool is_trace_dependency_graph() const {
    return TraceSuperWord;
  }

  bool is_trace_superword_packset() const {
    return TraceSuperWord;
  }

  bool is_trace_superword_info() const {
    return TraceSuperWord;
  }

  bool is_trace_superword_any() const {
    return TraceSuperWord;
  }

  bool is_trace_vtransform() const {
    return TraceSuperWord;
  }

  bool is_trace_cost() const {
    return TraceSuperWord;
  }

  bool is_trace_cost_verbose() const {
    return TraceSuperWord && Verbose;
  }
#endif

  // Check if the loop passes basic preconditions for auto-vectorization.
  bool check_preconditions();

private:
  VStatus check_preconditions_helper();
};

// Submodule of VLoopAnalyzer: find all memory slices in the loop.
// Every memory slice is indexed by alias_idx (0 .. C->num_alias_types()-1):
// - If a slice has stores in the loop, _heads.at(alias_idx) is the memory Phi at the loop head,
//   and _inputs.at(alias_idx) is the PhiNode itself (the initial memory state inside the loop body).
// - If a slice only has loads in the loop (read-only), _heads.at(alias_idx) is nullptr,
//   and _inputs.at(alias_idx) is the external memory input entering the loop.
// - If a slice is unused in the loop, both _heads.at(alias_idx) and _inputs.at(alias_idx) are nullptr.
class VLoopMemorySlices : public StackObj {
private:
  const VLoop& _vloop;

  GrowableArray<PhiNode*> _heads;
  GrowableArray<Node*>    _inputs;

public:
  VLoopMemorySlices(const VLoop& vloop, Arena* arena) :
    _vloop(vloop),
    _heads(arena, vloop.phase()->C->num_alias_types(), vloop.phase()->C->num_alias_types(), nullptr),
    _inputs(arena, vloop.phase()->C->num_alias_types(), vloop.phase()->C->num_alias_types(), nullptr) {}
  NONCOPYABLE(VLoopMemorySlices);

  VStatus find_memory_slices();

  const GrowableArray<PhiNode*>& heads()  const { return _heads; }
  const GrowableArray<Node*>&    inputs() const { return _inputs; }

  void get_slice_in_reverse_order(PhiNode* head, Node* tail, GrowableArray<MemNode*>& slice) const;
  bool same_memory_slice(MemNode* n1, MemNode* n2) const;

private:
  void inputs_in_loop_Watched(Unique_Node_List& memory_nodes) const;
};

// Submodule of VLoopAnalyzer: compute and cache the loop body.
class VLoopBody : public StackObj {
private:
  static const char* FAILURE_NODE_NOT_ALLOWED;
  static const char* FAILURE_CTRL_NOT_ALLOWED;
  static const char* FAILURE_UNEXPECTED_CTRL;

  const VLoop& _vloop;

  // Loop body nodes in a topological order (data + memory edges)
  GrowableArray<Node*> _body;
  // Map from node->_idx -> index in _body
  GrowableArray<int> _bb_idx;

public:
  VLoopBody(const VLoop& vloop, Arena* arena) :
    _vloop(vloop),
    _body(arena, 64, 0, nullptr),
    _bb_idx(arena, vloop.phase()->C->unique(), 0, -1) {}
  NONCOPYABLE(VLoopBody);

  VStatus construct();
  const GrowableArray<Node*>& body() const { return _body; }

  int bb_idx(const Node* n) const {
    assert(_vloop.in_bb(n), "must be in loop");
    int idx = _bb_idx.at(n->_idx);
    assert(idx >= 0 && idx < _body.length() && _body.at(idx) == n, "valid bb_idx");
    return idx;
  }

  // Apply lambda to every MemNode in the loop body
  template <typename Callback>
  void for_each_mem(Callback callback) const {
    for (int i = 0; i < _body.length(); i++) {
      Node* n = _body.at(i);
      if (n->is_Mem()) {
        callback(n->as_Mem(), i);
      }
    }
  }

  NOT_PRODUCT( void print() const; )
};

// Submodule of VLoopAnalyzer: find and mark reductions in the loop.
class VLoopReductions : public StackObj {
private:
  const VLoop& _vloop;
  const VLoopBody& _body;

  // Set of nodes that are part of a reduction cycle in the loop.
  VectorSet _loop_reductions;

public:
  VLoopReductions(const VLoop& vloop, const VLoopBody& body, Arena* arena) :
    _vloop(vloop),
    _body(body),
    _loop_reductions(arena) {}
  NONCOPYABLE(VLoopReductions);

  void mark_reductions();

  bool is_reduction(const Node* n) const {
    return _loop_reductions.test(n->_idx) != 0;
  }

  bool is_marked_reduction(const Node* n) const {
    return is_reduction(n);
  }

  bool is_marked_reduction_pair(const Node* s1, const Node* s2) const {
    return is_marked_reduction(s1) &&
           is_marked_reduction(s2) &&
           s1 != s2 &&
           s1->Opcode() == s2->Opcode() &&
           find_phi_for_reduction(const_cast<Node*>(s1)) == find_phi_for_reduction(const_cast<Node*>(s2));
  }

  static bool is_reduction_operator(int opc);
  static Node* find_phi_for_reduction(Node* n);

private:
  // Bounds on path search to prevent exponential blowup in pathological graphs.
  enum { PathLengthLimit = 256 };

  static bool in_reduction_cycle(const VLoop& vloop, const Node* phi, const Node* s,
                                 Node_Stack& stack, VectorSet& visited);
};

// Submodule of VLoopAnalyzer: compute and cache the vector element type of each node.
// Narrow integer types (byte, short, char) are promoted to int in scalar Java bytecode,
// so we have to propagate the narrow types from memory operations through the loop body.
class VLoopTypes : public StackObj {
private:
  const VLoop& _vloop;
  const VLoopBody& _body;

  // Type for each node in _body, indexed by node->_idx
  GrowableArray<const Type*> _velt_type;

public:
  VLoopTypes(const VLoop& vloop, const VLoopBody& body, Arena* arena) :
    _vloop(vloop),
    _body(body),
    _velt_type(arena, vloop.phase()->C->unique(), 0, nullptr) {}
  NONCOPYABLE(VLoopTypes);

  void compute_vector_element_type();

  const Type* velt_type(const Node* n) const {
    assert(_vloop.in_bb(n), "must be in basic block");
    const Type* t = _velt_type.at(n->_idx);
    assert(t != nullptr, "must have type");
    return t;
  }

  BasicType velt_basic_type(const Node* n) const {
    return velt_type(n)->array_element_basic_type();
  }

  int data_size(const Node* s) const {
    int bsize = type2aelembytes(velt_basic_type(s));
    assert(bsize != 0, "valid size");
    return bsize;
  }

  bool same_velt_type(Node* n1, Node* n2) const;

private:
  void set_velt_type(Node* n, const Type* t) {
    assert(n != nullptr && t != nullptr, "not null");
    _velt_type.at_put_grow(n->_idx, t, nullptr);
  }
  const Type* container_type(Node* n) const;
  static bool is_velt_basic_type_compatible_use_def(Node* use, Node* def, const BasicType bt_use);

  NOT_PRODUCT( void print() const; )
};

// The VPointer represents a pointer in a loop, decomposed with MemPointer into a linear form
// with respect to the induction variable (iv):
//
//   pointer = adr + iv_scale * iv + invar + offset
//
// where:
//   - adr = base (either object base or 0 for native memory)
//   - iv_scale = constant stride factor for iv
//   - invar = sum of loop-invariant summands: SUM(scale_i * variable_i)
//   - offset = con (constant offset in bytes)
class VPointer : public StackObj {
private:
  const VLoop& _vloop;
  const MemPointer _mem_pointer;

  // Decomposed with respect to loop:
  NoOverflowInt _iv_scale; // Zero if iv is not present in summands; NaN if invalid
  NoOverflowInt _extra_con; // Extra constant offset added by make_with_iv_offset
  jint _size;               // Size in bytes of memory access

  // Invariant summands (all summands of _mem_pointer except iv).
  // If any non-iv summand is NOT loop-invariant, then VPointer is invalid (_iv_scale = NaN).
  MemPointerSummand _invar_summands[MemPointer::SUMMANDS_SIZE];

  // Constructors
  VPointer(const VLoop& vloop) :
    _vloop(vloop),
    _mem_pointer(MemPointer::make_empty()),
    _iv_scale(NoOverflowInt::make_NaN()),
    _extra_con(0),
    _size(0) {}

  VPointer(const MemNode* mem, const VLoop& vloop);

  VPointer(const VPointer& other, jint new_size, NoOverflowInt extra_con) :
    _vloop(other._vloop),
    _mem_pointer(other._mem_pointer),
    _iv_scale(other._iv_scale),
    _extra_con(other._extra_con + extra_con),
    _size(new_size)
  {
    for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
      _invar_summands[i] = other._invar_summands[i];
    }
    if (_extra_con.is_NaN() || (_mem_pointer.con() + _extra_con).is_NaN() || _size <= 0) {
      _iv_scale = NoOverflowInt::make_NaN();
    }
  }

  class CheckCastPPAndCastIISkipCallback : public MemPointerParserCallback {
  private:
    const VLoop& _vloop;
  public:
    CheckCastPPAndCastIISkipCallback(const VLoop& vloop) : _vloop(vloop) {}
    virtual void callback(Node* n) {}
  };

  void init_from_mem_pointer();
  bool is_loop_invariant(Node* n) const;
  bool is_safe_iv_summand(Node* pointer) const;

public:
  // Empty/invalid VPointer
  static VPointer make_empty(const VLoop& vloop) {
    return VPointer(vloop);
  }

  static VPointer make(const MemNode* mem, const VLoop& vloop) {
    return VPointer(mem, vloop);
  }

  VPointer make_with_size(jint new_size) const {
    assert(is_valid(), "must be valid");
    return VPointer(*this, new_size, NoOverflowInt(0));
  }

  VPointer make_with_iv_offset(jint iv_offset) const {
    assert(is_valid(), "must be valid");
    return VPointer(*this, _size, _iv_scale * NoOverflowInt(iv_offset));
  }

  bool is_valid() const {
    return !_iv_scale.is_NaN() && !_mem_pointer.is_empty() && !_mem_pointer.base().is_unknown() &&
           !_iv_scale.is_zero() && !(_mem_pointer.con() + _extra_con).is_NaN() && _size > 0;
  }

  const VLoop& vloop() const { return _vloop; }
  const MemPointer& mem_pointer() const { return _mem_pointer; }
  const MemNode* mem() const { return _mem_pointer.mem(); }
  int size() const { return _size; }

  const MemPointer::Base& base() const {
    assert(is_valid(), "must be valid");
    return _mem_pointer.base();
  }

  jint offset() const {
    assert(is_valid(), "must be valid");
    return (_mem_pointer.con() + _extra_con).value();
  }

  jint con() const {
    return offset();
  }

  jint iv_scale() const {
    assert(is_valid(), "must be valid");
    return _iv_scale.value();
  }

  jint iv_stride() const {
    assert(is_valid(), "must be valid");
    return _vloop.iv_stride();
  }

  // How many bytes does the pointer advance per loop iteration?
  NoOverflowInt byte_stride() const {
    assert(is_valid(), "must be valid");
    return _iv_scale * NoOverflowInt(iv_stride());
  }

  bool has_invar() const {
    assert(is_valid(), "must be valid");
    return _invar_summands[0].variable() != nullptr;
  }

  bool has_invar_summands() const {
    return has_invar();
  }

  const MemPointerSummand& invar_summands_at(uint i) const {
    assert(is_valid(), "must be valid");
    assert(i < MemPointer::SUMMANDS_SIZE, "in bounds");
    return _invar_summands[i];
  }

  template <typename Callback>
  void for_each_invar_summand(Callback callback) const {
    assert(is_valid(), "must be valid");
    for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
      const MemPointerSummand& s = _invar_summands[i];
      if (s.variable() == nullptr) {
        break;
      }
      callback(s);
    }
  }

  jint compute_invar_factor() const {
    assert(is_valid(), "must be valid");
    jint factor = 0;
    for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
      const MemPointerSummand& s = _invar_summands[i];
      if (s.variable() == nullptr) {
        break;
      }
      jint scale_abs = ABS(s.scale().value());
      jint pow2 = scale_abs & -scale_abs;
      factor = (factor == 0) ? pow2 : MIN2(factor, pow2);
    }
    return factor;
  }

  bool invar_equals(const VPointer& other) const {
    assert(is_valid() && other.is_valid(), "both must be valid");
    for (uint i = 0; i < MemPointer::SUMMANDS_SIZE; i++) {
      if (_invar_summands[i] != other._invar_summands[i]) {
        return false;
      }
    }
    return true;
  }

  bool has_same_invar_summands_and_iv_scale_as(const VPointer& other) const {
    assert(is_valid() && other.is_valid(), "both must be valid");
    return _iv_scale == other._iv_scale && invar_equals(other);
  }

  Node* make_in_loop_invar_summands(Node* ctrl) const;

  NoOverflowInt total_con() const {
    return _mem_pointer.con() + _extra_con;
  }

  // Distance in bytes: other - this, if they have identical base, invar, and iv_scale.
  NoOverflowInt distance_to(const VPointer& other) const {
    if (!is_valid() || !other.is_valid()) {
      return NoOverflowInt::make_NaN();
    }
    if (!_mem_pointer.base().known_equal(other._mem_pointer.base())) {
      return NoOverflowInt::make_NaN();
    }
    if (_iv_scale != other._iv_scale || !invar_equals(other)) {
      return NoOverflowInt::make_NaN();
    }
    return other.total_con() - this->total_con();
  }

  bool is_adjacent_to_and_before(const VPointer& other) const {
    const NoOverflowInt dist = distance_to(other);
    return !dist.is_NaN() && dist.value() == this->size();
  }

  // Check if two VPointers can never alias (e.g. different offset with same base/invar/iv_scale and non-overlapping ranges).
  // Note: In Java, two Object bases either refer to distinct heap objects (never alias) or the exact same heap object
  // (where non-overlapping offsets with identical iv_scale and invar never alias).
  bool never_alias_with(const VPointer& other) const {
    if (!is_valid() || !other.is_valid()) {
      return false;
    }
    const bool comparable_base = _mem_pointer.base().known_equal(other._mem_pointer.base()) ||
                                 (_mem_pointer.base().is_object() && other._mem_pointer.base().is_object());
    if (!comparable_base || _iv_scale != other._iv_scale || !invar_equals(other)) {
      return false;
    }
    const NoOverflowInt distance = other.total_con() - this->total_con();
    if (distance.is_NaN()) {
      return false;
    }
    return distance.value() <= -other.size() || distance.value() >= this->size();
  }

  bool never_overlaps_with(const VPointer& other) const {
    return never_alias_with(other);
  }

  bool always_overlaps_with(const VPointer& other) const {
    const NoOverflowInt distance = distance_to(other);
    if (distance.is_NaN()) {
      return false;
    }
    return distance.value() > -other.size() && distance.value() < this->size();
  }

  // Used to sort VPointers into groups that can be packed together:
  // Group by: base, invar, iv_scale, then sort by offset.
  static int cmp_for_sort_by_group(const VPointer** a, const VPointer** b) {
    return cmp_for_sort(**a, **b, true);
  }
  static int cmp_for_sort(const VPointer& a, const VPointer& b, bool include_offset = true);

#ifndef PRODUCT
  void print_on(outputStream* st = tty) const;
#endif
};

// Submodule of VLoopAnalyzer: compute and cache VPointer for every MemNode in the loop.
class VLoopVPointers : public StackObj {
private:
  Arena* _arena;
  const VLoop& _vloop;
  const VLoopBody& _body;

  // Array of VPointers, compactly allocated
  VPointer* _vpointers;
  int _vpointers_length;

  // Map from body_id -> index in _vpointers (or -1)
  GrowableArray<int> _body_id_to_vpointer;

public:
  VLoopVPointers(const VLoop& vloop, const VLoopBody& body, Arena* arena) :
    _arena(arena),
    _vloop(vloop),
    _body(body),
    _vpointers(nullptr),
    _vpointers_length(0),
    _body_id_to_vpointer(arena, 64, 0, -1) {}
  NONCOPYABLE(VLoopVPointers);

  void compute_vpointers();

  const VPointer& vpointer(const MemNode* mem) const;
  uint vpointers_length() const { return _vpointers_length; }
  const VPointer& vpointer_at(uint i) const {
    assert((int)i < _vpointers_length, "in bounds");
    return _vpointers[i];
  }

private:
  void count_vpointers();
  void populate_vpointers();
  NOT_PRODUCT( void print() const; )
};

// Submodule of VLoopAnalyzer: Dependency graph of loop body nodes.
// Combines data dependencies (already in C2 graph) with memory dependencies (Load/Store edges within a memory slice).
class VLoopDependencyGraph : public StackObj {
public:
  class DependencyNode : public ResourceObj {
  private:
    MemNode* _node;
    uint _mem_pred_length;
    MemNode** _mem_preds; // Filtered memory predecessors inside the loop
    int _depth;           // Max distance from loop inputs in DAG

  public:
    DependencyNode(MemNode* node, GrowableArray<MemNode*>& mem_preds, Arena* arena) :
      _node(node),
      _mem_pred_length(mem_preds.length()),
      _mem_preds(nullptr),
      _depth(0)
    {
      if (_mem_pred_length > 0) {
        _mem_preds = NEW_ARENA_ARRAY(arena, MemNode*, _mem_pred_length);
        for (uint i = 0; i < _mem_pred_length; i++) {
          _mem_preds[i] = mem_preds.at(i);
        }
      }
    }
    NONCOPYABLE(DependencyNode);

    uint mem_pred_length() const { return _mem_pred_length; }
    MemNode* mem_pred_at(uint i) const {
      assert(i < _mem_pred_length, "in bounds");
      return _mem_preds[i];
    }
  };

  // Iterator over all predecessors (data + memory) of a node in the loop body
  class PredsIterator : public StackObj {
  private:
    const VLoopDependencyGraph& _dependency_graph;
    const Node* _node;
    const DependencyNode* _dependency_node;

    Node* _current;

    uint _next_data_edge;
    uint _end_data_edge;

    uint _next_mem_edge;
    uint _end_mem_edge;

  public:
    PredsIterator(const VLoopDependencyGraph& dependency_graph, const Node* node);
    void next();
    bool done() const { return _current == nullptr; }
    Node* current() const {
      assert(!done(), "not done");
      return _current;
    }
  };

private:
  Arena* _arena;
  const VLoop& _vloop;
  const VLoopBody& _body;
  const VLoopMemorySlices& _memory_slices;
  const VLoopVPointers& _vpointers;

  // Map from node->_idx to DependencyNode* (only for MemNodes in loop)
  GrowableArray<DependencyNode*> _dependency_nodes;

  // Depth of each node in _body, indexed by node->_idx
  GrowableArray<int> _depths;

public:
  VLoopDependencyGraph(const VLoop& vloop,
                       const VLoopBody& body,
                       const VLoopMemorySlices& memory_slices,
                       const VLoopVPointers& vpointers,
                       Arena* arena) :
    _arena(arena),
    _vloop(vloop),
    _body(body),
    _memory_slices(memory_slices),
    _vpointers(vpointers),
    _dependency_nodes(arena, vloop.phase()->C->unique(), 0, nullptr),
    _depths(arena, vloop.phase()->C->unique(), 0, 0) {}
  NONCOPYABLE(VLoopDependencyGraph);

  VStatus construct();

  const DependencyNode* dependency_node(const Node* n) const {
    if (n->_idx < (uint)_dependency_nodes.length()) {
      return _dependency_nodes.at(n->_idx);
    }
    return nullptr;
  }

  int depth(const Node* n) const {
    assert(_vloop.in_bb(n), "must be in loop");
    return _depths.at(n->_idx);
  }

  bool independent(Node* s1, Node* s2) const;
  bool mutually_independent(const Node_List* nodes) const;

private:
  void add_node(MemNode* n, GrowableArray<MemNode*>& mem_preds);
  void set_depth(const Node* n, int d) { _depths.at_put_grow(n->_idx, d, 0); }
  void compute_depth();
  NOT_PRODUCT( void print() const; )
};

// Combines all analysis submodules for a VLoop.
class VLoopAnalyzer : public StackObj {
private:
  ResourceArea _arena; // Arena for all VLoopAnalyzer submodules
  const VLoop& _vloop;
  bool _success;

  VLoopMemorySlices    _memory_slices;
  VLoopBody            _body;
  VLoopReductions      _reductions;
  VLoopTypes           _types;
  VLoopVPointers       _vpointers;
  VLoopDependencyGraph _dependency_graph;

public:
  VLoopAnalyzer(const VLoop& vloop) :
    _arena(mtCompiler),
    _vloop(vloop),
    _success(false),
    _memory_slices(vloop, &_arena),
    _body(vloop, &_arena),
    _reductions(vloop, _body, &_arena),
    _types(vloop, _body, &_arena),
    _vpointers(vloop, _body, &_arena),
    _dependency_graph(vloop, _body, _memory_slices, _vpointers, &_arena)
  {
    _success = setup_submodules();
  }
  NONCOPYABLE(VLoopAnalyzer);

  bool success() const { return _success; }

  const VLoop& vloop()                               const { return _vloop; }
  const VLoopMemorySlices& memory_slices()           const { return _memory_slices; }
  const VLoopBody& body()                            const { return _body; }
  const VLoopReductions& reductions()                const { return _reductions; }
  const VLoopTypes& types()                          const { return _types; }
  const VLoopVPointers& vpointers()                  const { return _vpointers; }
  const VLoopDependencyGraph& dependency_graph()     const { return _dependency_graph; }

  // Cost-model helpers:
  bool has_zero_cost(Node* s) const;
  float cost_for_scalar_node(int opcode) const;
  float cost_for_vector_node(int opcode, int vlen, BasicType bt) const;
  float cost_for_vector_reduction_node(int opcode, int vlen, BasicType bt, bool requires_strict_order) const;
  float cost_for_scalar_loop() const;

private:
  bool setup_submodules();
  VStatus setup_submodules_helper();
};

class AlignmentSolution : public CHeapObj<mtCompiler> {
protected:
  const char* const _empty_reason;
public:
  AlignmentSolution(const char* empty_reason = nullptr) : _empty_reason(empty_reason) {}
  virtual ~AlignmentSolution() {}
  bool is_empty() const { return _empty_reason != nullptr; }
  virtual bool is_trivial() const { return false; }
  virtual bool is_constrained() const { return false; }
  virtual Node* align_initial_loop_index(const VPointer& mem_ref_p,
                                         Node* old_limit,
                                         CountedLoopEndNode* pre_loop_end,
                                         Node* init,
                                         PhaseIdealLoop* phase) const = 0;

  static int mod(int i, int m) {
    assert(is_power_of_2(m), "must be power of 2");
    return i & (m - 1);
  }

  static const AlignmentSolution* filter_out_partially_vectorized_packs(GrowableArray<Node_List*>& packs,
                                                                        GrowableArray<MemNode*>& memops,
                                                                        const VLoopVPointers& vpointers,
                                                                        const int aw,
                                                                        const bool trace);
#ifndef PRODUCT
  virtual void print() const = 0;
#endif
};

class EmptyAlignmentSolution : public AlignmentSolution {
public:
  EmptyAlignmentSolution(const char* empty_reason) : AlignmentSolution(empty_reason) {
    assert(empty_reason != nullptr, "must have empty_reason");
  }
  virtual Node* align_initial_loop_index(const VPointer& mem_ref_p,
                                         Node* old_limit,
                                         CountedLoopEndNode* pre_loop_end,
                                         Node* init,
                                         PhaseIdealLoop* phase) const {
    ShouldNotReachHere();
    return nullptr;
  }
#ifndef PRODUCT
  virtual void print() const {
    tty->print_cr("EmptyAlignmentSolution: %s", _empty_reason);
  }
#endif
};

class TrivialAlignmentSolution : public AlignmentSolution {
public:
  TrivialAlignmentSolution() : AlignmentSolution() {}
  virtual bool is_trivial() const { return true; }
  virtual Node* align_initial_loop_index(const VPointer& mem_ref_p,
                                         Node* old_limit,
                                         CountedLoopEndNode* pre_loop_end,
                                         Node* init,
                                         PhaseIdealLoop* phase) const {
    return old_limit;
  }
#ifndef PRODUCT
  virtual void print() const {
    tty->print_cr("TrivialAlignmentSolution");
  }
#endif
};

class ConstrainedAlignmentSolution : public AlignmentSolution {
private:
  const MemNode* _mem_ref;
  const int _aw;
  const int _r;
  const int _q;
public:
  ConstrainedAlignmentSolution(const MemNode* mem_ref, const int aw, const int r, const int q) :
    AlignmentSolution(), _mem_ref(mem_ref), _aw(aw), _r(r), _q(q) {}
  virtual bool is_constrained() const { return true; }
  virtual Node* align_initial_loop_index(const VPointer& mem_ref_p,
                                         Node* old_limit,
                                         CountedLoopEndNode* pre_loop_end,
                                         Node* init,
                                         PhaseIdealLoop* phase) const;
#ifndef PRODUCT
  virtual void print() const {
    tty->print_cr("ConstrainedAlignmentSolution: aw=%d, r=%d, q=%d, mem_ref=%d %s",
                  _aw, _r, _q, _mem_ref->_idx, _mem_ref->Name());
  }
#endif
};

class AlignmentSolver : public StackObj {
private:
  const VPointer& _mem_ref_p;
  const uint _vector_length;
  Node* const _init_node;
  const int _init_offset;
  const int _limit_offset;
  const int _aw;
  const bool _trace;

public:
  AlignmentSolver(const VPointer& mem_ref_p,
                  const uint vector_length,
                  Node* const init_node,
                  const int init_offset,
                  const int limit_offset,
                  const int aw,
                  const bool trace) :
    _mem_ref_p(mem_ref_p),
    _vector_length(vector_length),
    _init_node(init_node),
    _init_offset(init_offset),
    _limit_offset(limit_offset),
    _aw(aw),
    _trace(trace) {}

  AlignmentSolution* solve() const;
};

#endif // SHARE_VM_OPTO_VECTORIZATION_HPP
