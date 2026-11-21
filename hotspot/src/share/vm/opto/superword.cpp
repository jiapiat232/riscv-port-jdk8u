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

#include "precompiled.hpp"
#include "compiler/compileLog.hpp"
#include "libadt/vectset.hpp"
#include "memory/allocation.inline.hpp"
#include "opto/addnode.hpp"
#include "opto/callnode.hpp"
#include "opto/cfgnode.hpp"
#include "opto/connode.hpp"
#include "opto/divnode.hpp"
#include "opto/loopnode.hpp"
#include "opto/matcher.hpp"
#include "opto/memnode.hpp"
#include "opto/mulnode.hpp"
#include "opto/opcodes.hpp"
#include "opto/subnode.hpp"
#include "opto/superword.hpp"
#include "opto/superwordVTransformBuilder.hpp"
#include "opto/vectorization.hpp"
#include "opto/vectornode.hpp"
#include "opto/vtransform.hpp"

// ------------------------------ PackSet ------------------------------

void PackSet::add_pack(Node_List* pack) {
  assert(pack->size() >= 2 && is_power_of_2(pack->size()), "pack size must be power of 2 >= 2");
  _packs.append(pack);
  map_all_nodes_in_pack(pack);
}

void PackSet::map_all_nodes_in_pack(Node_List* pack) {
  for (uint i = 0; i < pack->size(); i++) {
    set_pack(pack->at(i), pack);
  }
}

void PackSet::unmap_all_nodes_in_pack(Node_List* pack) {
  for (uint i = 0; i < pack->size(); i++) {
    clear_pack(pack->at(i));
  }
}

Node_List* PackSet::strided_pack_input_at_index_or_null(const Node_List* pack,
                                                        const int index,
                                                        const int stride,
                                                        const int offset) const {
  Node* p0 = pack->at(0);
  if ((uint)index >= p0->req()) {
    return nullptr;
  }
  Node* def0 = p0->in(index);
  if (def0 == nullptr) {
    return nullptr;
  }
  Node_List* def_pack = get_pack(def0);
  if (def_pack == nullptr) {
    return nullptr;
  }
  if (def_pack->size() != pack->size() * (uint)stride) {
    return nullptr;
  }
  for (uint i = 0; i < pack->size(); i++) {
    Node* pi = pack->at(i);
    if ((uint)index >= pi->req() || pi->in(index) != def_pack->at(i * stride + offset)) {
      return nullptr;
    }
  }
  return def_pack;
}

bool PackSet::is_Simple_use_pack(const Node_List* pack_use, const Node_List* pack_def) const {
  if (pack_use == nullptr || pack_def == nullptr || pack_use->size() != pack_def->size()) {
    return false;
  }
  Node* u0 = pack_use->at(0);
  for (uint j = 1; j < u0->req(); j++) {
    if (pack_input_at_index_or_null(pack_use, j) == pack_def) {
      return true;
    }
  }
  return false;
}

template <typename FilterPredicate>
void PackSet::filter_packs(const char* filter_name,
                           const char* rejection_message,
                           FilterPredicate filter) {
  bool changed = true;
  while (changed) {
    changed = false;
    int new_len = 0;
    for (int i = 0; i < _packs.length(); i++) {
      Node_List* pack = _packs.at(i);
      if (filter(pack)) {
        _packs.at_put(new_len++, pack);
      } else {
#ifndef PRODUCT
        if (_vloop.is_trace_superword_packset()) {
          tty->print_cr("\n%s: %s", filter_name, rejection_message);
          print_pack(pack);
        }
#endif
        unmap_all_nodes_in_pack(pack);
        changed = true;
      }
    }
    _packs.trunc_to(new_len);
  }
}

void PackSet::split_pack(int i, Node_List* pack, GrowableArray<uint>& split_tasks) {
  uint total = 0;
  for (int k = 0; k < split_tasks.length(); k++) {
    uint sz = split_tasks.at(k);
    assert(sz == 1 || is_power_of_2(sz), "split size must be power of 2 or 1");
    total += sz;
  }
  assert(total == pack->size(), "split sizes must sum to pack size");

  unmap_all_nodes_in_pack(pack);

  Arena* arena = _packs.adr_at(0) != nullptr ? Compile::current()->comp_arena() : Compile::current()->comp_arena();
  uint pos = 0;
  bool replaced_first = false;
  for (int k = 0; k < split_tasks.length(); k++) {
    uint sz = split_tasks.at(k);
    if (sz >= 2) {
      Node_List* sub_pack = new (arena) Node_List(arena);
      for (uint j = 0; j < sz; j++) {
        sub_pack->push(pack->at(pos + j));
      }
      map_all_nodes_in_pack(sub_pack);
      if (!replaced_first) {
        _packs.at_put(i, sub_pack);
        replaced_first = true;
      } else {
        _packs.append(sub_pack);
      }
    }
    pos += sz;
  }

  if (!replaced_first) {
    // All pieces were size 1 -> remove pack at i
    _packs.at_put(i, nullptr);
  }
}

void PackSet::split_packs_at_use_def_boundaries(const VLoopAnalyzer& vloop_analyzer) {
  ResourceMark rm;
  GrowableArray<uint> split_tasks;

  bool changed = true;
  while (changed) {
    changed = false;
    int orig_len = _packs.length();
    for (int i = 0; i < orig_len; i++) {
      Node_List* pack = _packs.at(i);
      if (pack == nullptr || pack->size() <= 2) {
        continue;
      }
      Node* p0 = pack->at(0);
      if (p0->is_Load() || vloop_analyzer.reductions().is_marked_reduction(p0)) {
        continue;
      }

      // Check if inputs of the first half vs second half come from different packs of size pack->size()/2
      uint half = pack->size() / 2;
      bool needs_split = false;
      uint start = 1, end = p0->req();
      if (p0->is_Store()) {
        start = MemNode::ValueIn;
        end = MemNode::ValueIn + 1;
      } else {
        VectorNode::vector_operands(p0, &start, &end);
      }

      for (uint opd = start; opd < end; opd++) {
        Node* in0 = p0->in(opd);
        if (in0 == nullptr) continue;
        Node_List* in_pack0 = get_pack(in0);
        if (in_pack0 != nullptr && in_pack0->size() < pack->size()) {
          needs_split = true;
          break;
        }
      }

      if (needs_split) {
        split_tasks.clear();
        split_tasks.push(half);
        split_tasks.push(half);
        split_pack(i, pack, split_tasks);
        changed = true;
      }
    }

    // Compact any nulls
    int new_len = 0;
    for (int i = 0; i < _packs.length(); i++) {
      if (_packs.at(i) != nullptr) {
        _packs.at_put(new_len++, _packs.at(i));
      }
    }
    _packs.trunc_to(new_len);
  }
}

#ifndef PRODUCT
void PackSet::print() const {
  tty->print_cr("\nPackSet::print: %d packs", _packs.length());
  for (int i = 0; i < _packs.length(); i++) {
    tty->print("Pack[%d]:\n", i);
    print_pack(_packs.at(i));
  }
}

void PackSet::print_pack(Node_List* pack) {
  for (uint i = 0; i < pack->size(); i++) {
    tty->print("  [%d] ", i);
    pack->at(i)->dump();
  }
}
#endif

#ifdef ASSERT
void PackSet::verify() const {
  for (int i = 0; i < _packs.length(); i++) {
    Node_List* pack = _packs.at(i);
    assert(pack != nullptr, "not null");
    assert(pack->size() >= 2 && is_power_of_2(pack->size()), "valid pack size");
    for (uint j = 0; j < pack->size(); j++) {
      Node* n = pack->at(j);
      assert(get_pack(n) == pack, "consistent mapping");
    }
  }
}
#endif

// ------------------------------ SuperWord ------------------------------

SuperWord::SuperWord(const VLoop& vloop) :
  _arena(mtCompiler),
  _vloop(vloop),
  _vloop_analyzer(vloop),
  _pairset(&_arena, _vloop_analyzer),
  _packset(&_arena, _vloop_analyzer)
{
}

bool SuperWord::transform_loop() {
  if (!_vloop_analyzer.success()) {
    return false;
  }

  assert(!cl()->is_vectorized_loop(), "must not be vectorized yet");

#ifndef PRODUCT
  if (_vloop.is_trace_superword_any()) {
    tty->print_cr("\nSuperWord::transform_loop:Trying to vectorize loop:");
    lpt()->dump_head();
  }
#endif

  if (SLP_extract()) {
    cl()->mark_was_slp();
    cl()->mark_passed_slp();
    return true;
  }
  cl()->mark_was_slp();
  return false;
}

void SuperWord::unrolling_analysis(const VLoop& vloop, int& local_loop_unroll_factor) {
  SuperWord sw(vloop);
  sw.unrolling_analysis(local_loop_unroll_factor);
}

void SuperWord::unrolling_analysis(int& local_loop_unroll_factor) {
  if (!_vloop_analyzer.success()) {
    return;
  }

  bool is_slp = true;
  ResourceMark rm;
  const GrowableArray<Node*>& body = _vloop_analyzer.body().body();
  int max_vector = Matcher::max_vector_size(T_BYTE);

  // Scan the loop body for memory operations and reductions to determine the minimal
  // data element type and the corresponding maximum vector lane count.
  bool found_mem_or_red = false;
  for (int i = 0; i < body.length(); i++) {
    Node* n = body.at(i);
    if (n->is_Mem()) {
      MemNode* mem = n->as_Mem();
      BasicType bt = velt_basic_type(mem);
      if (!is_java_primitive(bt)) {
        continue;
      }
      const VPointer& vp = vpointer(mem);
      if (!vp.is_valid()) {
        continue;
      }
      int cur_max_vector = max_vector_size_in_def_use_chain(mem);
      if (cur_max_vector < 2) {
        continue;
      }
      found_mem_or_red = true;
      if (cur_max_vector < max_vector) {
        max_vector = cur_max_vector;
      }
    } else if (is_marked_reduction(n)) {
      BasicType bt = velt_basic_type(n);
      if (!is_java_primitive(bt)) {
        continue;
      }
      int cur_max_vector = Matcher::max_vector_size_auto_vectorization(bt);
      if (cur_max_vector < 2) {
        continue;
      }
      found_mem_or_red = true;
      if (cur_max_vector < max_vector) {
        max_vector = cur_max_vector;
      }
    }
  }

  if (!found_mem_or_red) {
    is_slp = false;
  }

  if (is_slp) {
    local_loop_unroll_factor = max_vector;
    cl()->mark_passed_slp();
    cl()->set_slp_max_unroll(max_vector);
#ifndef PRODUCT
    if (TraceSuperWordLoopUnrollAnalysis) {
      tty->print_cr("SuperWord::unrolling_analysis: passed slp, max_vector = %d", max_vector);
    }
#endif
  }
  cl()->mark_was_slp();
}

int SuperWord::max_vector_size_in_def_use_chain(MemNode* s) const {
  BasicType bt = velt_basic_type(s);
  int max_vec = Matcher::max_vector_size_auto_vectorization(bt);
  return max_vec;
}

bool SuperWord::SLP_extract() {
  // Step 1: Find adjacent memory reference pairs and seed _pairset
  find_adjacent_memop_pairs();
  if (_pairset.is_empty()) {
#ifndef PRODUCT
    if (_vloop.is_trace_superword_info()) {
      tty->print_cr("\nSuperWord::SLP_extract: no adjacent memop pairs found");
    }
#endif
    return false;
  }

  // Step 2: Extend _pairset by following def-use and use-def chains
  extend_pairset_with_more_pairs_by_following_use_and_def();

  // Step 3: Combine pairs into power-of-2 packs in _packset
  combine_pairs_to_longer_packs();

  // Step 4: Split packs that exceed max_vector_size or cross use-def pack boundaries
  split_packs_for_max_vector_size_and_boundaries();

  // Step 5: Filter out packs that are unaligned (if AlignVector), unimplemented, unprofitable, or dependent
  filter_packs();
  if (_packset.is_empty()) {
#ifndef PRODUCT
    if (_vloop.is_trace_superword_info()) {
      tty->print_cr("\nSuperWord::SLP_extract: packset is empty after filtering");
    }
#endif
    return false;
  }

  DEBUG_ONLY( _packset.verify(); )
#ifndef PRODUCT
  if (_vloop.is_trace_superword_packset()) {
    _packset.print();
  }
#endif

  // Step 6: Build VTransformGraph from _packset
  VTransform vtransform(_vloop_analyzer);
  SuperWordVTransformBuilder builder(*this, vtransform);

  // Step 7: Schedule VTransformGraph (detects any cycles introduced by packing)
  if (!vtransform.schedule()) {
    return false;
  }

  // Step 8: Optimize VTransformGraph (e.g., move non-strict-order reductions out of the loop)
  vtransform.optimize();

  // Step 9: Check profitability (Store-to-Load forwarding failure + Cost Model comparison)
  if (!vtransform.is_profitable()) {
    return false;
  }

  // Step 10: Apply pre-loop alignment (if needed) and VTransformGraph to C2 Ideal graph!
  if (VLoop::vectors_should_be_aligned()) {
    for (int i = 0; i < _packset.length(); i++) {
      Node* p0 = _packset.at(i)->at(0);
      if (p0->is_Mem()) {
        align_initial_loop_index(p0->as_Mem());
        break;
      }
    }
  }
  vtransform.apply();
  return true;
}

void SuperWord::find_adjacent_memop_pairs() {
  ResourceMark rm;
  GrowableArray<const VPointer*> memops;

  for (uint i = 0; i < _vloop_analyzer.vpointers().vpointers_length(); i++) {
    const VPointer& vp = _vloop_analyzer.vpointers().vpointer_at(i);
    if (vp.is_valid() && stm_can_be_packed(const_cast<MemNode*>(vp.mem()))) {
      memops.push(&vp);
    }
  }

  if (memops.length() < 2) {
    return;
  }

  // Sort valid VPointers by group (base, iv_scale, invar_summands, size) and then by offset
  memops.sort(VPointer::cmp_for_sort_by_group);

  // Partition into groups that share identical (base, iv_scale, invar_summands, size)
  int group_start = 0;
  while (group_start < memops.length()) {
    int group_end = group_start + 1;
    while (group_end < memops.length() &&
           VPointer::cmp_for_sort(*memops.at(group_start), *memops.at(group_end), false) == 0) {
      group_end++;
    }
    if (group_end - group_start >= 2) {
      GrowableArray<const VPointer*> group(group_end - group_start);
      for (int i = group_start; i < group_end; i++) {
        group.push(memops.at(i));
      }
      create_adjacent_memop_pairs(group);
    }
    group_start = group_end;
  }
}

void SuperWord::create_adjacent_memop_pairs(const GrowableArray<const VPointer*>& memops) {
  // Within a group of compatible VPointers sorted by offset, find adjacent pairs (p1, p2)
  // where p2.offset() - p1.offset() == p1.size().
  for (int i = 0; i < memops.length() - 1; i++) {
    const VPointer& p1 = *memops.at(i);
    MemNode* s1 = const_cast<MemNode*>(p1.mem());
    if (_pairset.is_left(s1)) {
      continue;
    }
    for (int j = i + 1; j < memops.length(); j++) {
      const VPointer& p2 = *memops.at(j);
      MemNode* s2 = const_cast<MemNode*>(p2.mem());
      if (_pairset.is_right(s2)) {
        continue;
      }
      NoOverflowInt dist = p1.distance_to(p2);
      if (dist.is_NaN() || dist.value() > p1.size()) {
        break; // Since sorted by offset, no later p2 can be adjacent to p1
      }
      if (can_pack_into_pair(p1, p2)) {
        _pairset.add_pair(s1, s2);
        break;
      }
    }
  }
}

bool SuperWord::can_pack_into_pair(const VPointer& p1, const VPointer& p2) const {
  MemNode* s1 = const_cast<MemNode*>(p1.mem());
  MemNode* s2 = const_cast<MemNode*>(p2.mem());
  if (!p1.is_adjacent_to_and_before(p2)) {
    return false;
  }
  if (!const_cast<SuperWord*>(this)->isomorphic(s1, s2)) {
    return false;
  }
  if (!_vloop_analyzer.memory_slices().same_memory_slice(s1, s2)) {
    return false;
  }
  if (!independent(s1, s2)) {
    return false;
  }
  return true;
}

void SuperWord::extend_pairset_with_more_pairs_by_following_use_and_def() {
  bool changed = true;
  while (changed) {
    changed = false;
    for (PairSet::ChainIterator it(_pairset); !it.done(); it.next_chain()) {
      while (!it.is_end_of_chain()) {
        Node* s1 = it.current();
        it.next_in_chain();
        if (it.is_end_of_chain()) {
          break;
        }
        Node* s2 = it.current();
        if (extend_pairset_with_more_pairs_by_following_def(s1, s2)) {
          changed = true;
        }
        if (extend_pairset_with_more_pairs_by_following_use(s1, s2)) {
          changed = true;
        }
      }
    }
  }
}

// Follow inputs of pair (s1, s2) to pack their definitions (u1, u2)
bool SuperWord::extend_pairset_with_more_pairs_by_following_def(Node* s1, Node* s2) {
  assert(_pairset.is_pair(s1, s2), "must be pair");
  bool added = false;

  uint start = 1, end = s1->req();
  if (s1->is_Store()) {
    start = MemNode::ValueIn;
    end = MemNode::ValueIn + 1;
  } else if (s1->is_Load()) {
    return false;
  } else {
    VectorNode::vector_operands(s1, &start, &end);
  }

  for (uint j = start; j < end; j++) {
    Node* u1 = s1->in(j);
    Node* u2 = s2->in(j);
    if (u1 == nullptr || u2 == nullptr || u1 == u2) {
      continue;
    }
    if (!in_bb(u1) || !in_bb(u2)) {
      continue;
    }
    if (_pairset.is_pair(u1, u2)) {
      continue;
    }
    if (_pairset.is_left(u1) || _pairset.is_right(u2)) {
      continue;
    }
    // Check if commutative operation on s1/s2 has swapped operands
    if (!isomorphic(u1, u2) || (!independent(u1, u2) && !_vloop_analyzer.reductions().is_marked_reduction_pair(u1, u2))) {
      continue;
    }
    if (u1->is_Mem()) {
      // Memory operations should only be paired if they are adjacent in memory
      const VPointer& vp1 = vpointer(u1->as_Mem());
      const VPointer& vp2 = vpointer(u2->as_Mem());
      if (!can_pack_into_pair(vp1, vp2)) {
        continue;
      }
    }
    _pairset.add_pair(u1, u2);
    added = true;
  }

  // Also check if s1/s2 is commutative (e.g. AddI, MulI) and swapping s2's operands allows pairing defs
  if (!added && s1->is_Add() || s1->is_Mul()) {
    if (s1->req() == 3 && !is_marked_reduction(s1)) {
      Node* u1_1 = s1->in(1);
      Node* u1_2 = s1->in(2);
      Node* u2_1 = s2->in(1);
      Node* u2_2 = s2->in(2);
      // If u1_1 and u2_2 are already paired, or u1_2 and u2_1 are already paired, swap s2's inputs!
      if ((_pairset.is_pair(u1_1, u2_2) && !_pairset.is_pair(u1_1, u2_1)) ||
          (_pairset.is_pair(u1_2, u2_1) && !_pairset.is_pair(u1_2, u2_2)) ||
          (u1_1 == u2_2 && u1_1 != u2_1) ||
          (u1_2 == u2_1 && u1_2 != u2_2)) {
        s2->swap_edges(1, 2);
        return extend_pairset_with_more_pairs_by_following_def(s1, s2);
      }
    }
  }

  return added;
}

// Follow uses of pair (s1, s2) to pack their users (u1, u2)
bool SuperWord::extend_pairset_with_more_pairs_by_following_use(Node* s1, Node* s2) {
  assert(_pairset.is_pair(s1, s2), "must be pair");
  if (s1->is_Store()) {
    return false;
  }

  bool added = false;

  // Direct scan over uses of s1 and s2 in loop body with highest estimated savings first:
  int best_savings = -1;
  Node* best_u1 = nullptr;
  Node* best_u2 = nullptr;
  bool swap_u2_inputs = false;

  for (DUIterator_Fast imax, i = s1->fast_outs(imax); i < imax; i++) {
    Node* u1 = s1->fast_out(i);
    if (!in_bb(u1) || u1->is_Mem() || _pairset.is_left(u1)) {
      continue;
    }
    for (DUIterator_Fast jmax, j = s2->fast_outs(jmax); j < jmax; j++) {
      Node* u2 = s2->fast_out(j);
      if (!in_bb(u2) || u2->is_Mem() || u1 == u2 || _pairset.is_right(u2)) {
        continue;
      }
      if (!isomorphic(u1, u2)) {
        continue;
      }
      if (!independent(u1, u2) && !_vloop_analyzer.reductions().is_marked_reduction_pair(u1, u2)) {
        continue;
      }

      // Check operand position compatibility
      bool pos_match = false;
      bool need_swap = false;
      for (uint k = 1; k < u1->req(); k++) {
        if (u1->in(k) == s1 && u2->in(k) == s2) {
          pos_match = true;
          break;
        }
      }
      if (!pos_match && (u1->is_Add() || u1->is_Mul()) && u1->req() == 3 && !is_marked_reduction(u1)) {
        if ((u1->in(1) == s1 && u2->in(2) == s2) || (u1->in(2) == s1 && u2->in(1) == s2)) {
          pos_match = true;
          need_swap = true;
        }
      }
      if (!pos_match) {
        continue;
      }

      int sav = est_savings(u1, u2);
      if (sav > best_savings) {
        best_savings = sav;
        best_u1 = u1;
        best_u2 = u2;
        swap_u2_inputs = need_swap;
      }
    }
  }

  if (best_u1 != nullptr && best_u2 != nullptr) {
    if (swap_u2_inputs) {
      best_u2->swap_edges(1, 2);
    }
    _pairset.add_pair(best_u1, best_u2);
    added = true;
  }

  return added;
}

int SuperWord::est_savings(const Node* u1, const Node* u2) const {
  int save = 1;
  for (uint i = 1; i < u1->req(); i++) {
    Node* in1 = u1->in(i);
    Node* in2 = u2->in(i);
    if (in1 != nullptr && in2 != nullptr) {
      if (_pairset.is_pair(in1, in2) || in1 == in2) {
        save += 2;
      }
    }
  }
  return save;
}

void SuperWord::combine_pairs_to_longer_packs() {
  for (PairSet::ChainIterator it(_pairset); !it.done(); it.next_chain()) {
    Node_List* pack = new (&_arena) Node_List(&_arena);
    while (!it.is_end_of_chain()) {
      pack->push(it.current());
      it.next_in_chain();
    }

    // Split non-power-of-2 chain into power-of-2 packs (discarding any trailing single node)
    uint total = pack->size();
    uint pos = 0;
    while (total - pos >= 2) {
      uint p2 = 1U << log2_uint(total - pos);
      if (p2 == total && pos == 0) {
        _packset.add_pack(pack);
        break;
      } else {
        Node_List* sub_pack = new (&_arena) Node_List(&_arena);
        for (uint k = 0; k < p2; k++) {
          sub_pack->push(pack->at(pos + k));
        }
        _packset.add_pack(sub_pack);
        pos += p2;
      }
    }
  }
}

void SuperWord::split_packs_for_max_vector_size_and_boundaries() {
  ResourceMark rm;
  GrowableArray<uint> split_tasks;

  int orig_len = _packset.length();
  for (int i = 0; i < orig_len; i++) {
    Node_List* pack = _packset.at(i);
    Node* p0 = pack->at(0);
    BasicType bt = velt_basic_type(p0);
    uint max_vlen = MAX2(2, Matcher::max_vector_size_auto_vectorization(bt));
    if (!is_power_of_2(max_vlen)) {
      max_vlen = 1U << log2_uint(max_vlen);
    }
    if (pack->size() > max_vlen && max_vlen >= 2) {
      split_tasks.clear();
      for (uint k = 0; k < pack->size(); k += max_vlen) {
        split_tasks.push(max_vlen);
      }
      _packset.split_pack(i, pack, split_tasks);
    }
  }

  _packset.split_packs_at_use_def_boundaries(_vloop_analyzer);
}

void SuperWord::filter_packs() {
  // 1. Filter for alignment (if AlignVector or hardware requires aligned vectors)
  filter_packs_for_Alignment();

  // 2. Filter for mutual independence (except marked reductions)
  filter_packs_for_mutual_independence();

  // 3. Iteratively filter for implemented vector operations and profitable packs until fixed point
  bool changed = true;
  while (changed) {
    int old_len = _packset.length();
    filter_packs_for_implemented();
    filter_packs_for_profitable();
    changed = (_packset.length() != old_len);
  }
}

void SuperWord::filter_packs_for_Alignment() {
  if (!VLoop::vectors_should_be_aligned()) {
    return;
  }

  ResourceMark rm;
  GrowableArray<MemNode*> memops;
  GrowableArray<Node_List*> mem_packs;
  for (int i = 0; i < _packset.length(); i++) {
    Node_List* pack = _packset.at(i);
    if (pack->at(0)->is_Mem()) {
      memops.push(pack->at(0)->as_Mem());
      mem_packs.push(pack);
    }
  }
  if (memops.is_empty()) {
    return;
  }

  const AlignmentSolution* sol = find_align_to_mem_ref(memops, mem_packs);
  if (sol == nullptr || sol->is_empty()) {
    // Reject all packs if we cannot align memory references
    _packset.filter_packs("filter_packs_for_Alignment", "could not find alignment solution",
                          [&](const Node_List* pack) { return false; });
    return;
  }

  // Filter out any memory pack that is not compatible with the chosen alignment reference
  const MemNode* align_ref = memops.at(0);
  const VPointer& align_vp = vpointer(align_ref);
  int aw = (int)ObjectAlignmentInBytes;
  for (int i = 0; i < mem_packs.length(); i++) {
    Node_List* pack = mem_packs.at(i);
    int vw = pack->size() * data_size(pack->at(0));
    aw = MAX2(aw, MIN2(vw, (int)ObjectAlignmentInBytes));
  }

  _packset.filter_packs("filter_packs_for_Alignment", "not aligned with align_to_mem_ref",
                        [&](const Node_List* pack) {
    Node* p0 = pack->at(0);
    if (!p0->is_Mem()) {
      return true;
    }
    const VPointer& vp = vpointer(p0->as_Mem());
    if (!vp.has_same_invar_summands_and_iv_scale_as(align_vp)) {
      return false;
    }
    int vw = pack->size() * data_size(p0);
    int req_align = MIN2(vw, (int)ObjectAlignmentInBytes);
    if (AlignmentSolution::mod(vp.con() - align_vp.con(), req_align) != 0) {
      return false;
    }
    return true;
  });
}

const AlignmentSolution* SuperWord::find_align_to_mem_ref(GrowableArray<MemNode*>& memops,
                                                          GrowableArray<Node_List*>& packs) const {
  if (!_vloop.is_pre_loop_end_found()) {
    return new EmptyAlignmentSolution("no pre-loop end found");
  }
  MemNode* mem_ref = memops.at(0);
  Node_List* pack0 = packs.at(0);
  const VPointer& vp = vpointer(mem_ref);
  int vw = pack0->size() * data_size(mem_ref);
  int aw = MIN2(vw, (int)ObjectAlignmentInBytes);
  AlignmentSolver solver(vp, pack0->size(), cl()->init_trip(), 0, 0, aw, _vloop.is_trace_align_vector());
  return solver.solve();
}

void SuperWord::align_initial_loop_index(const MemNode* align_to_mem_ref) {
  if (!_vloop.is_pre_loop_end_found()) {
    return;
  }
  CountedLoopEndNode* pre_end = _vloop.pre_loop_end();
  Node* cmp = pre_end->cmp_node();
  assert(cmp != nullptr, "must have cmp");
  Node* old_limit = cmp->in(2);
  if (old_limit->Opcode() == Op_Opaque1) {
    old_limit = old_limit->in(1);
  }
  const VPointer& vp = vpointer(align_to_mem_ref);
  Node_List* pack = _packset.get_pack(align_to_mem_ref);
  uint vlen = pack != nullptr ? pack->size() : 2;
  int vw = vlen * data_size(const_cast<MemNode*>(align_to_mem_ref));
  int aw = MIN2(vw, (int)ObjectAlignmentInBytes);
  AlignmentSolver solver(vp, vlen, cl()->init_trip(), 0, 0, aw, _vloop.is_trace_align_vector());
  AlignmentSolution* sol = solver.solve();
  if (!sol->is_empty() && sol->is_constrained()) {
    Node* new_limit = sol->align_initial_loop_index(vp, old_limit, pre_end, cl()->init_trip(), phase());
    if (new_limit != old_limit) {
      if (cmp->in(2)->Opcode() == Op_Opaque1) {
        phase()->igvn().replace_input_of(cmp->in(2), 1, new_limit);
      } else {
        phase()->igvn().replace_input_of(cmp, 2, new_limit);
      }
    }
  }
}

void SuperWord::filter_packs_for_mutual_independence() {
  _packset.filter_packs("filter_packs_for_mutual_independence",
                        "nodes in pack are not mutually independent",
                        [&](const Node_List* pack) {
    if (is_marked_reduction(pack->at(0))) {
      return true;
    }
    return mutually_independent(pack);
  });
}

void SuperWord::filter_packs_for_implemented() {
  _packset.filter_packs("filter_packs_for_implemented",
                        "vector operation or input not implemented",
                        [&](const Node_List* pack) {
    return implemented(pack);
  });
}

void SuperWord::filter_packs_for_profitable() {
  _packset.filter_packs("filter_packs_for_profitable",
                        "pack has unpacked scalar uses or no packed consumers",
                        [&](const Node_List* pack) {
    return profitable(pack);
  });
}

bool SuperWord::implemented(const Node_List* pack) const {
  Node* p0 = pack->at(0);
  uint vlen = pack->size();
  BasicType bt = velt_basic_type(p0);

  if (p0->is_Load()) {
    return Matcher::vector_size_supported(bt, vlen);
  }

  if (p0->is_Store()) {
    if (!Matcher::vector_size_supported(bt, vlen)) {
      return false;
    }
    return is_pack_element_wise_input_available(pack, MemNode::ValueIn);
  }

  if (is_marked_reduction(p0)) {
    if (!ReductionNode::implemented(p0->Opcode(), vlen, bt)) {
      return false;
    }
    // Check that the reduction chain is contiguous in pack:
    // pack[1] uses pack[0], pack[2] uses pack[1], ..., and the non-chain input is a valid vector input!
    int chain_idx = (pack->at(1)->in(1) == p0) ? 1 : ((pack->at(1)->in(2) == p0) ? 2 : 0);
    if (chain_idx == 0) {
      return false;
    }
    for (uint i = 1; i < vlen; i++) {
      if (pack->at(i)->in(chain_idx) != pack->at(i - 1)) {
        return false;
      }
    }
    int vec_idx = (chain_idx == 1) ? 2 : 1;
    return is_pack_element_wise_input_available(pack, vec_idx);
  }

  if (is_Bool_pack(pack)) {
    return false;
  }

  if (VectorNode::is_shift(p0)) {
    Node* cnt0 = p0->in(2);
    if (cnt0 == nullptr || _packset.get_pack(cnt0) != nullptr) {
      return false;
    }
    // Scalar shift count must be identical across all elements of pack
    for (uint i = 1; i < vlen; i++) {
      if (pack->at(i)->in(2) != cnt0) {
        return false;
      }
    }
    if (!VectorNode::implemented(p0->Opcode(), vlen, bt)) {
      return false;
    }
    int cnt_opc = VectorNode::shift_count_opcode(p0->Opcode());
    if (!Matcher::match_rule_supported_auto_vectorization(cnt_opc, vlen, bt)) {
      return false;
    }
    return is_pack_element_wise_input_available(pack, 1);
  }

  if (!VectorNode::implemented(p0->Opcode(), vlen, bt)) {
    return false;
  }

  uint start = 1, end = p0->req();
  VectorNode::vector_operands(p0, &start, &end);
  for (uint j = start; j < end; j++) {
    if (!is_pack_element_wise_input_available(pack, j)) {
      return false;
    }
  }
  return true;
}

bool SuperWord::is_pack_element_wise_input_available(const Node_List* pack, int opd_idx) const {
  // Case 1: Input comes from another pack of identical size and lane order
  Node_List* in_pack = _packset.pack_input_at_index_or_null(pack, opd_idx);
  if (in_pack != nullptr) {
    // Do not allow a Reduction pack to be used as an element-wise vector input!
    if (is_marked_reduction(in_pack->at(0))) {
      return false;
    }
    // Verify element type size matches
    if (data_size(in_pack->at(0)) != data_size(pack->at(0))) {
      return false;
    }
    return true;
  }

  // Case 2: All elements in pack share the exact same scalar input (ReplicateVector)
  Node* def0 = pack->at(0)->in(opd_idx);
  if (def0 == nullptr) {
    return false;
  }
  bool same_scalar = true;
  for (uint i = 1; i < pack->size(); i++) {
    if (pack->at(i)->in(opd_idx) != def0) {
      same_scalar = false;
      break;
    }
  }
  if (same_scalar) {
    // Cannot replicate a node that itself was packed into a vector!
    if (_packset.get_pack(def0) != nullptr) {
      return false;
    }
    return true;
  }

  // Case 3: Input is [iv, iv+1, iv+2, ...] and PopulateIndex is supported
  if (is_populate_index_input(pack, opd_idx)) {
    return true;
  }

  return false;
}

bool SuperWord::is_populate_index_input(const Node_List* pack, int opd_idx) const {
  Node* p0 = pack->at(0);
  BasicType bt = velt_basic_type(p0);
  if (!VectorNode::is_populate_index_supported(bt)) {
    return false;
  }
  if (p0->in(opd_idx) != iv()) {
    return false;
  }
  for (uint i = 1; i < pack->size(); i++) {
    Node* in_i = pack->at(i)->in(opd_idx);
    if (in_i == nullptr || in_i->Opcode() != Op_AddI) {
      return false;
    }
    if (in_i->in(1) != iv() || !in_i->in(2)->is_Con() || in_i->in(2)->get_int() != (int)i) {
      return false;
    }
    if (_packset.get_pack(in_i) != nullptr) {
      return false;
    }
  }
  return true;
}

bool SuperWord::is_populate_index(const Node_List* pack) const {
  return false;
}

bool SuperWord::is_Bool_pack(const Node_List* pack) const {
  return pack->at(0)->is_Bool();
}

bool SuperWord::profitable(const Node_List* pack) const {
  Node* p0 = pack->at(0);
  if (p0->is_Store()) {
    return true;
  }

  if (is_marked_reduction(p0)) {
    // For a reduction pack [r0, r1, ..., r_{k-1}]:
    // - r0..r_{k-2} must only be used by the next node in the reduction pack.
    // - r_{k-1} must only be used by the loop Phi, the next reduction pack, or outside the loop.
    // - And the first input to r0 on the reduction chain must either be the loop Phi or the tail of another reduction pack!
    int chain_idx = (pack->at(1)->in(1) == p0) ? 1 : 2;
    Node* chain_in = p0->in(chain_idx);
    if (!chain_in->is_Phi()) {
      Node_List* prev_pack = _packset.get_pack(chain_in);
      if (prev_pack == nullptr || !is_marked_reduction(prev_pack->at(0)) ||
          prev_pack->at(prev_pack->size() - 1) != chain_in ||
          prev_pack->size() != pack->size()) {
        return false;
      }
    }
    for (uint i = 0; i < pack->size() - 1; i++) {
      Node* ri = pack->at(i);
      if (ri->outcnt() != 1 || ri->unique_out() != pack->at(i + 1)) {
        return false;
      }
    }
    Node* last = pack->at(pack->size() - 1);
    for (DUIterator_Fast imax, u = last->fast_outs(imax); u < imax; u++) {
      Node* user = last->fast_out(u);
      if (in_bb(user)) {
        if (user->is_Phi()) {
          continue;
        }
        Node_List* next_pack = _packset.get_pack(user);
        if (next_pack == nullptr || !is_marked_reduction(next_pack->at(0)) ||
            next_pack->at(0) != user || next_pack->size() != pack->size()) {
          return false;
        }
      }
    }
    return true;
  }

  // For non-Store, non-Reduction packs (Load, Arithmetic, Shift, etc.):
  // Every use of every scalar node in `pack` MUST belong to a packed consumer `use_pack`
  // at a lane-matching vector input! (Otherwise, an unpacked scalar node would still need the scalar value).
  bool has_packed_use = false;
  for (uint i = 0; i < pack->size(); i++) {
    Node* n = pack->at(i);
    for (DUIterator_Fast imax, u = n->fast_outs(imax); u < imax; u++) {
      Node* user = n->fast_out(u);
      if (!in_bb(user)) {
        // Used outside loop -> cannot replace scalar node with vector without extracting
        return false;
      }
      Node_List* use_pack = _packset.get_pack(user);
      if (use_pack == nullptr || use_pack->size() != pack->size() || use_pack->at(i) != user) {
        return false;
      }
      // Verify that n is only used at valid vector operand input indices of user
      if (user->is_Load()) {
        return false;
      }
      if (is_marked_reduction(user)) {
        Node* u0 = use_pack->at(0);
        int chain_idx = (use_pack->at(1)->in(1) == u0) ? 1 : 2;
        int vec_idx   = (chain_idx == 1) ? 2 : 1;
        for (uint j = 1; j < user->req(); j++) {
          if (user->in(j) == n && (int)j != vec_idx) {
            return false;
          }
        }
      } else {
        uint start = 1, end = user->req();
        VectorNode::vector_operands(user, &start, &end);
        for (uint j = 1; j < user->req(); j++) {
          if (user->in(j) == n && (j < start || j >= end)) {
            return false;
          }
        }
      }
      has_packed_use = true;
    }
  }
  return has_packed_use;
}

bool SuperWord::isomorphic(Node* s1, Node* s2) {
  if (s1->Opcode() != s2->Opcode()) {
    return false;
  }
  if (s1->req() != s2->req()) {
    return false;
  }
  if (!same_velt_type(s1, s2)) {
    return false;
  }
  if (!stm_can_be_packed(s1) || !stm_can_be_packed(s2)) {
    return false;
  }
  if (is_marked_reduction(s1) != is_marked_reduction(s2)) {
    return false;
  }
  if (is_marked_reduction(s1) && !_vloop_analyzer.reductions().is_marked_reduction_pair(s1, s2)) {
    return false;
  }
  if (s1->is_Bool() && s1->as_Bool()->_test._test != s2->as_Bool()->_test._test) {
    return false;
  }
  if (s1->in(0) != s2->in(0)) {
    return false;
  }
  if (!s1->is_Mem() && !s1->is_Bool()) {
    uint start = 1, end = s1->req();
    VectorNode::vector_operands(s1, &start, &end);
    bool is_comm = (s1->is_Add() || s1->is_Mul()) && (end - start == 2) && !is_marked_reduction(s1);
    for (uint j = start; j < end; j++) {
      Node* in1 = s1->in(j);
      Node* in2 = s2->in(j);
      if (in1 != nullptr && in2 != nullptr && !in_bb(in1) && !in_bb(in2) && in1 != in2) {
        if (!is_comm) {
          return false;
        }
        uint other_j = (j == start) ? (start + 1) : start;
        if (s2->in(other_j) != in1) {
          return false;
        }
      }
    }
  }
  return true;
}

bool SuperWord::stm_can_be_packed(Node* s) const {
  if (!in_bb(s)) {
    return false;
  }
  if (s->is_CFG() || s->is_Phi() || s->is_AddP() || s->is_Con() || s->is_Bool() || s->is_Cmp()) {
    return false;
  }
  if (s == cl()->incr() || s == cl_exit()->cmp_node() || s == cl_exit()->in(CountedLoopEndNode::TestValue)) {
    return false;
  }
  if (s->is_Mem()) {
    if (!s->is_Load() && !s->is_Store()) {
      return false;
    }
    if ((s->is_Load() && s->as_Load()->is_acquire()) ||
        (s->is_Store() && s->as_Store()->is_release())) {
      return false;
    }
    BasicType bt = velt_basic_type(s);
    if (!is_java_primitive(bt)) {
      return false;
    }
  }
  return true;
}
