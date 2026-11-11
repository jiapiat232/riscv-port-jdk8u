/*
 * Copyright (c) 2007, 2026, Oracle and/or its affiliates. All rights reserved.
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

#ifndef SHARE_VM_OPTO_SUPERWORD_HPP
#define SHARE_VM_OPTO_SUPERWORD_HPP

#include "libadt/vectset.hpp"
#include "memory/allocation.hpp"
#include "opto/loopnode.hpp"
#include "opto/node.hpp"
#include "opto/phaseX.hpp"
#include "opto/vectorization.hpp"
#include "opto/vectornode.hpp"
#include "utilities/growableArray.hpp"

//
//                  S U P E R W O R D   V E C T O R I Z E R
//
// SuperWord is an algorithm for burden-free loop auto-vectorization.
// Refactored to use VLoopAnalyzer, VPointer, PackSet, VTransform, and Cost-Model.
//

class VTransform;

// Represent the set of packs in SuperWord:
// - Each pack is a Node_List* of size 2^k (elements are ordered by memory address / lane index).
// - Every scalar node in the loop belongs to at most one pack.
class PackSet : public StackObj {
private:
  const VLoop& _vloop;
  const VLoopBody& _body;

  // List of all packs
  GrowableArray<Node_List*> _packs;

  // Map from body_id -> pack (or nullptr if not in any pack)
  GrowableArray<Node_List*> _body_id_to_pack;

public:
  PackSet(Arena* arena, const VLoopAnalyzer& vloop_analyzer) :
    _vloop(vloop_analyzer.vloop()),
    _body(vloop_analyzer.body()),
    _packs(arena, 8, 0, nullptr),
    _body_id_to_pack(arena, vloop_analyzer.body().body().length(), vloop_analyzer.body().body().length(), nullptr) {}
  NONCOPYABLE(PackSet);

  const GrowableArray<Node_List*>& packs() const { return _packs; }
  bool is_empty() const { return _packs.is_empty(); }
  int length() const { return _packs.length(); }
  Node_List* at(int i) const { return _packs.at(i); }

  Node_List* get_pack(const Node* n) const {
    if (!_vloop.in_bb(n)) {
      return nullptr;
    }
    return _body_id_to_pack.at(_body.bb_idx(n));
  }

  void set_pack(const Node* n, Node_List* pack) {
    assert(get_pack(n) == nullptr, "cannot be in two packs");
    _body_id_to_pack.at_put(_body.bb_idx(n), pack);
  }

  void clear_pack(const Node* n) {
    assert(get_pack(n) != nullptr, "must be in a pack");
    _body_id_to_pack.at_put(_body.bb_idx(n), nullptr);
  }

  Node_List* strided_pack_input_at_index_or_null(const Node_List* pack, const int index, const int stride, const int offset) const;
  Node_List* pack_input_at_index_or_null(const Node_List* pack, const int index) const {
    return strided_pack_input_at_index_or_null(pack, index, 1, 0);
  }
  bool is_Simple_use_pack(const Node_List* pack_use, const Node_List* pack_def) const;

  void add_pack(Node_List* pack);
  void map_all_nodes_in_pack(Node_List* pack);
  void unmap_all_nodes_in_pack(Node_List* pack);
  void split_packs_at_use_def_boundaries(const VLoopAnalyzer& vloop_analyzer);

  template <typename FilterPredicate>
  void filter_packs(const char* filter_name,
                    const char* rejection_message,
                    FilterPredicate filter);

  void split_pack(int i, Node_List* pack, GrowableArray<uint>& split_tasks);

  NOT_PRODUCT( void print() const; )
  NOT_PRODUCT( static void print_pack(Node_List* pack); )
  DEBUG_ONLY( void verify() const; )
};

// PairSet represents an ordered set of pairs (s1, s2) that can be combined into packs.
// Because a node can be the left element of at most one pair and the right element of at most one pair,
// pairs form non-branching chains (s1 -> s2 -> s3 -> s4).
class PairSet : public StackObj {
private:
  const VLoop& _vloop;
  const VLoopBody& _body;

  // Map from body_id(u1) -> body_id(u2) (or -1)
  GrowableArray<int> _left_to_right;
  // Map from body_id(u2) -> body_id(u1) (or -1)
  GrowableArray<int> _right_to_left;

  // Ordered list of left body_ids in insertion order
  GrowableArray<int> _lefts_in_insertion_order;

public:
  PairSet(Arena* arena, const VLoopAnalyzer& vloop_analyzer) :
    _vloop(vloop_analyzer.vloop()),
    _body(vloop_analyzer.body()),
    _left_to_right(arena, _body.body().length(), _body.body().length(), -1),
    _right_to_left(arena, _body.body().length(), _body.body().length(), -1),
    _lefts_in_insertion_order(arena, 8, 0, 0) {}
  NONCOPYABLE(PairSet);

  bool is_empty() const { return _lefts_in_insertion_order.is_empty(); }

  bool is_left(int i)  const { return _left_to_right.at(i) != -1; }
  bool is_right(int i) const { return _right_to_left.at(i) != -1; }
  bool is_left(const Node* n)  const { return _vloop.in_bb(n) && is_left(_body.bb_idx(n)); }
  bool is_right(const Node* n) const { return _vloop.in_bb(n) && is_right(_body.bb_idx(n)); }
  bool is_pair(const Node* n1, const Node* n2) const {
    return is_left(n1) && get_right_for(n1) == n2;
  }
  bool is_left_of_a_chain(int i) const {
    return is_left(i) && !is_right(i);
  }

  int get_right_for(int i) const {
    assert(is_left(i), "must be left");
    return _left_to_right.at(i);
  }
  Node* get_right_for(const Node* n) const {
    return _body.body().at(get_right_for(_body.bb_idx(n)));
  }

  void add_pair(Node* s1, Node* s2) {
    int i1 = _body.bb_idx(s1);
    int i2 = _body.bb_idx(s2);
    assert(s1 != s2, "distinct nodes");
    assert(!is_left(i1) && !is_right(i2), "1-to-1 chain property");
    _left_to_right.at_put(i1, i2);
    _right_to_left.at_put(i2, i1);
    _lefts_in_insertion_order.push(i1);
  }

  class ChainIterator : public StackObj {
  private:
    const PairSet& _pairset;
    int _left_idx;
    int _end_idx;
    int _current;

    void advance_to_next_chain() {
      while (_left_idx < _end_idx) {
        int i = _pairset._lefts_in_insertion_order.at(_left_idx);
        if (_pairset.is_left_of_a_chain(i)) {
          _current = i;
          return;
        }
        _left_idx++;
      }
      _current = -1;
    }

  public:
    ChainIterator(const PairSet& pairset) :
      _pairset(pairset),
      _left_idx(0),
      _end_idx(pairset._lefts_in_insertion_order.length()),
      _current(-1)
    {
      advance_to_next_chain();
    }

    bool done() const { return _current == -1; }

    Node* current() const {
      assert(!done(), "not done");
      return _pairset._body.body().at(_current);
    }

    void next_in_chain() {
      assert(!done(), "not done");
      if (_pairset.is_left(_current)) {
        _current = _pairset.get_right_for(_current);
      } else {
        _current = -1;
      }
    }

    bool is_end_of_chain() const {
      return _current == -1;
    }

    void next_chain() {
      _left_idx++;
      advance_to_next_chain();
    }
  };
};

class SuperWord : public ResourceObj {
private:
  ResourceArea _arena;
  const VLoop& _vloop;
  VLoopAnalyzer _vloop_analyzer;

  PairSet _pairset;
  PackSet _packset;

public:
  SuperWord(const VLoop& vloop);
  NONCOPYABLE(SuperWord);

  bool transform_loop();
  void unrolling_analysis(int& local_loop_unroll_factor);
  static void unrolling_analysis(const VLoop& vloop, int& local_loop_unroll_factor);

  // Accessors for SuperWordVTransformBuilder
  const VLoop& vloop()                             const { return _vloop; }
  const VLoopAnalyzer& vloop_analyzer()             const { return _vloop_analyzer; }
  const PackSet& packset()                         const { return _packset; }
  PhaseIdealLoop* phase()                          const { return _vloop.phase(); }
  IdealLoopTree* lpt()                             const { return _vloop.lpt(); }
  CountedLoopNode* cl()                            const { return _vloop.cl(); }
  CountedLoopEndNode* cl_exit()                    const { return _vloop.cl_exit(); }
  PhiNode* iv()                                    const { return _vloop.iv(); }
  int iv_stride()                                  const { return _vloop.iv_stride(); }
  bool in_bb(const Node* n)                        const { return _vloop.in_bb(n); }

  const Type* velt_type(Node* s)                   const { return _vloop_analyzer.types().velt_type(s); }
  BasicType velt_basic_type(Node* s)               const { return _vloop_analyzer.types().velt_basic_type(s); }
  int data_size(Node* s)                           const { return _vloop_analyzer.types().data_size(s); }
  bool same_velt_type(Node* s1, Node* s2)          const { return _vloop_analyzer.types().same_velt_type(s1, s2); }

  const VPointer& vpointer(const MemNode* mem)     const { return _vloop_analyzer.vpointers().vpointer(mem); }
  bool is_marked_reduction(Node* s)                const { return _vloop_analyzer.reductions().is_marked_reduction(s); }

  bool is_populate_index(const Node_List* pack) const;
  bool is_populate_index_input(const Node_List* pack, int opd_idx) const;
  bool is_Bool_pack(const Node_List* pack) const;

private:
  bool SLP_extract();
  void find_adjacent_memop_pairs();
  void create_adjacent_memop_pairs(const GrowableArray<const VPointer*>& memops);
  bool can_pack_into_pair(const VPointer& p1, const VPointer& p2) const;

  void extend_pairset_with_more_pairs_by_following_use_and_def();
  bool extend_pairset_with_more_pairs_by_following_def(Node* s1, Node* s2);
  bool extend_pairset_with_more_pairs_by_following_use(Node* s1, Node* s2);
  int est_savings(const Node* u1, const Node* u2) const;

  void combine_pairs_to_longer_packs();
  void split_packs_for_max_vector_size_and_boundaries();
  void filter_packs();
  void filter_packs_for_Alignment();
  void filter_packs_for_implemented();
  void filter_packs_for_profitable();
  void filter_packs_for_mutual_independence();

  bool implemented(const Node_List* pack) const;
  bool profitable(const Node_List* pack) const;
  bool has_pack_inputs(const Node* s1, const Node* s2) const;
  bool is_pack_element_wise_input_available(const Node_List* pack, int opd_idx) const;

  bool isomorphic(Node* s1, Node* s2);
  bool independent(Node* s1, Node* s2) const { return _vloop_analyzer.dependency_graph().independent(s1, s2); }
  bool mutually_independent(const Node_List* nodes) const { return _vloop_analyzer.dependency_graph().mutually_independent(nodes); }
  bool stm_can_be_packed(Node* s) const;
  int max_vector_size_in_def_use_chain(MemNode* s) const;

  const AlignmentSolution* find_align_to_mem_ref(GrowableArray<MemNode*>& memops, GrowableArray<Node_List*>& packs) const;
  void align_initial_loop_index(const MemNode* align_to_mem_ref);
};

#endif // SHARE_VM_OPTO_SUPERWORD_HPP
