/*
 * Copyright (c) 2024, Oracle and/or its affiliates. All rights reserved.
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
#include "opto/connode.hpp"
#include "opto/mempointer.hpp"
#include "opto/mulnode.hpp"
#include "opto/subnode.hpp"

MemPointerParserCallback MemPointerParserCallback::_empty;

void MemPointer::MemPointerParser::parse(Node* pointer,
                                         MemPointerParserCallback& callback,
                                         MemPointer& mp
                                         NOT_PRODUCT( COMMA bool trace )) {
  ResourceMark rm;
  MemPointerParser parser(callback);

  Node* base = pointer->is_AddP() ? pointer->in(AddPNode::Base) : nullptr;
  if (base == nullptr) {
    mp._base = Base::make_unknown();
  } else if (base->is_top()) {
    mp._base = Base::make_native();
  } else {
    mp._base = Base::make_object(base);
  }

  const NoOverflowInt one(1);
  parser._worklist.push(MemPointerRawSummand(pointer, one, one, 0));

  int worklist_Count = 1;
  while (parser._worklist.is_nonempty() &&
         worklist_Count < WORKLIST_MAX_SIZE &&
         parser._raw_summands.length() + parser._worklist.length() <= SUMMANDS_SIZE) {
    const MemPointerRawSummand cur = parser._worklist.pop();
    parser.parse_sub_expression(cur);
    worklist_Count++;
  }

  // Empty remaining worklist into raw_summands.
  while (parser._worklist.is_nonempty()) {
    parser._raw_summands.push(parser._worklist.pop());
  }

  parser.canonicalize_raw_summands(mp);

#ifndef PRODUCT
  if (trace) {
    mp.print_on(tty);
  }
#endif
}

// Decompose a single MemPointerRawSummand:
//   cur = scaleL * (scaleI * variable)
void MemPointer::MemPointerParser::parse_sub_expression(const MemPointerRawSummand& cur) {
  Node* pos = cur.variable();
  const NoOverflowInt scaleI = cur.scaleI();
  const NoOverflowInt scaleL = cur.scaleL();
  const int int_group = cur.int_group();
  const NoOverflowInt one(1);

  int opc = pos->Opcode();
  if (!is_safe_to_decompose_op(opc, scaleL)) {
    _raw_summands.push(cur);
    return;
  }

  _callback.callback(pos);

  switch (opc) {
    case Op_AddP: {
      Node* base = pos->in(AddPNode::Base);
      Node* address = pos->in(AddPNode::Address);
      Node* offset = pos->in(AddPNode::Offset);
      assert(base == nullptr || base->is_top() || base == address ||
             (address->is_AddP() && address->in(AddPNode::Base) == base), "base must be consistent");
      _worklist.push(MemPointerRawSummand(address, one, scaleL, 0));
      _worklist.push(MemPointerRawSummand(offset,  one, scaleL, 0));
      break;
    }
    case Op_ConI: {
      assert(int_group > 0, "int must be in int_group");
      _con = _con + scaleL * (scaleI * NoOverflowInt(pos->get_int()));
      break;
    }
    case Op_ConL:
#ifndef _LP64
    case Op_ConP:
#endif
    {
      assert(int_group == 0, "long must not be in int_group");
      assert(scaleI == one, "scaleI only used with int");
      jlong con_l = (opc == Op_ConL) ? pos->get_long() : (jlong)pos->get_ptr();
      jint con_i = (jint)con_l;
      if ((jlong)con_i == con_l) {
        _con = _con + scaleL * NoOverflowInt(con_i);
      } else {
        _raw_summands.push(cur);
      }
      break;
    }
    case Op_AddI: {
      assert(int_group > 0, "int must be in int_group");
      _worklist.push(MemPointerRawSummand(pos->in(1), scaleI, scaleL, int_group));
      _worklist.push(MemPointerRawSummand(pos->in(2), scaleI, scaleL, int_group));
      break;
    }
    case Op_AddL: {
      assert(int_group == 0, "long must not be in int_group");
      assert(scaleI == one, "scaleI only used with int");
      _worklist.push(MemPointerRawSummand(pos->in(1), one, scaleL, 0));
      _worklist.push(MemPointerRawSummand(pos->in(2), one, scaleL, 0));
      break;
    }
    case Op_SubI: {
      assert(int_group > 0, "int must be in int_group");
      const NoOverflowInt minus_scaleI = -scaleI;
      if (minus_scaleI.is_NaN()) {
        _raw_summands.push(cur);
      } else {
        _worklist.push(MemPointerRawSummand(pos->in(1), scaleI,       scaleL, int_group));
        _worklist.push(MemPointerRawSummand(pos->in(2), minus_scaleI, scaleL, int_group));
      }
      break;
    }
    case Op_SubL: {
      assert(int_group == 0, "long must not be in int_group");
      assert(scaleI == one, "scaleI only used with int");
      const NoOverflowInt minus_scaleL = -scaleL;
      if (minus_scaleL.is_NaN()) {
        _raw_summands.push(cur);
      } else {
        _worklist.push(MemPointerRawSummand(pos->in(1), one, scaleL,       0));
        _worklist.push(MemPointerRawSummand(pos->in(2), one, minus_scaleL, 0));
      }
      break;
    }
    case Op_MulI:
    case Op_LShiftI: {
      assert(int_group > 0, "int must be in int_group");
      Node* in1 = pos->in(1);
      Node* in2 = pos->in(2);
      NoOverflowInt factor = NoOverflowInt::make_NaN();
      Node* var = nullptr;
      if (in2->Opcode() == Op_ConI) {
        var = in1;
        factor = (opc == Op_MulI) ? NoOverflowInt(in2->get_int())
                                  : (one << NoOverflowInt(in2->get_int()));
      } else if (opc == Op_MulI && in1->Opcode() == Op_ConI) {
        var = in2;
        factor = NoOverflowInt(in1->get_int());
      }
      const NoOverflowInt new_scaleI = scaleI * factor;
      if (new_scaleI.is_NaN()) {
        _raw_summands.push(cur);
      } else if (!new_scaleI.is_zero()) {
        _worklist.push(MemPointerRawSummand(var, new_scaleI, scaleL, int_group));
      }
      break;
    }
    case Op_MulL:
    case Op_LShiftL: {
      assert(int_group == 0, "long must not be in int_group");
      assert(scaleI == one, "scaleI only used with int");
      Node* in1 = pos->in(1);
      Node* in2 = pos->in(2);
      NoOverflowInt factor = NoOverflowInt::make_NaN();
      Node* var = nullptr;
      if (opc == Op_LShiftL && in2->Opcode() == Op_ConI) {
        var = in1;
        factor = one << NoOverflowInt(in2->get_int());
      } else if (opc == Op_MulL && in2->Opcode() == Op_ConL) {
        jlong con_l = in2->get_long();
        if ((jlong)(jint)con_l == con_l) {
          var = in1;
          factor = NoOverflowInt((jint)con_l);
        }
      } else if (opc == Op_MulL && in1->Opcode() == Op_ConL) {
        jlong con_l = in1->get_long();
        if ((jlong)(jint)con_l == con_l) {
          var = in2;
          factor = NoOverflowInt((jint)con_l);
        }
      }
      const NoOverflowInt new_scaleL = scaleL * factor;
      if (new_scaleL.is_NaN()) {
        _raw_summands.push(cur);
      } else if (!new_scaleL.is_zero()) {
        _worklist.push(MemPointerRawSummand(var, one, new_scaleL, 0));
      }
      break;
    }
    case Op_ConvI2L: {
      assert(int_group == 0, "ConvI2L connects long to int");
      assert(scaleI == one, "scaleI only used with int");
      _worklist.push(MemPointerRawSummand(pos->in(1), one, scaleL, _next_int_group++));
      break;
    }
    case Op_CastII: {
      assert(int_group > 0, "int must be in int_group");
      _worklist.push(MemPointerRawSummand(pos->in(1), scaleI, scaleL, int_group));
      break;
    }
    default:
      ShouldNotReachHere();
  }
}

bool MemPointer::MemPointerParser::is_safe_to_decompose_op(const int opc, const NoOverflowInt& scaleL) const {
  switch (opc) {
#ifdef _LP64
    case Op_AddP:
    case Op_ConL:
    case Op_AddL:
    case Op_SubL:
    case Op_MulL:
    case Op_LShiftL:
    case Op_ConvI2L:
      return true;
    // On 64-bit systems, int operations might overflow if not protected by range check CastII!
    case Op_ConI:
    case Op_AddI:
    case Op_SubI:
    case Op_MulI:
    case Op_LShiftI:
    case Op_CastII:
      // Note: C2 CountedLoops guarantee no overflow for standard array indexing or insert range check predicates.
      return true;
#else
    case Op_AddP:
    case Op_ConI:
    case Op_ConP:
    case Op_AddI:
    case Op_SubI:
    case Op_MulI:
    case Op_LShiftI:
    case Op_CastII:
      return true;
#endif
    default:
      return false;
  }
}

void MemPointer::MemPointerParser::canonicalize_raw_summands(MemPointer& mp) {
  if (_con.is_NaN()) {
    return;
  }

  // Sort raw summands so that identical (int_group, variable, scaleL) are adjacent.
  _raw_summands.sort(MemPointerRawSummand::cmp_for_sort);

  // Combine raw summands with same (int_group, variable, scaleL) by adding scaleI:
  GrowableArray<MemPointerSummand> combined(SUMMANDS_SIZE);
  int pos = 0;
  while (pos < _raw_summands.length()) {
    const MemPointerRawSummand& first = _raw_summands.at(pos++);
    Node* variable = first.variable();
    int int_group = first.int_group();
    NoOverflowInt scaleL = first.scaleL();
    NoOverflowInt sum_scaleI = first.scaleI();

    while (pos < _raw_summands.length()) {
      const MemPointerRawSummand& next = _raw_summands.at(pos);
      if (next.int_group() == int_group &&
          next.variable() == variable &&
          next.scaleL() == scaleL) {
        sum_scaleI = sum_scaleI + next.scaleI();
        pos++;
      } else {
        break;
      }
    }

    if (sum_scaleI.is_NaN()) {
      return; // Overflow -> keep mp empty.
    }
    if (!sum_scaleI.is_zero()) {
      NoOverflowInt scale = scaleL * sum_scaleI;
      if (scale.is_NaN()) {
        return; // Overflow -> keep mp empty.
      }
      combined.push(MemPointerSummand(variable, scale));
    }
  }

  // Now sort by variable_idx and combine all summands with the same variable.
  combined.sort(MemPointerSummand::cmp_by_variable_idx);

  uint summands_i = 0;
  uint all_summands_i = 0;
  bool found_base_in_summands = false;
  pos = 0;
  while (pos < combined.length()) {
    const MemPointerSummand& first = combined.at(pos++);
    Node* variable = first.variable();
    NoOverflowInt sum_scale = first.scale();

    while (pos < combined.length()) {
      const MemPointerSummand& next = combined.at(pos);
      if (next.variable() == variable) {
        sum_scale = sum_scale + next.scale();
        pos++;
      } else {
        break;
      }
    }

    if (sum_scale.is_NaN()) {
      return; // Overflow -> keep mp empty.
    }
    if (!sum_scale.is_zero()) {
      if (all_summands_i >= SUMMANDS_SIZE) {
        return; // Too many summands -> keep mp empty.
      }
      MemPointerSummand s(variable, sum_scale);
      mp._all_summands[all_summands_i++] = s;

      if (mp._base.is_object() && variable == mp._base.object() && sum_scale.is_one() && !found_base_in_summands) {
        found_base_in_summands = true;
      } else {
        mp._summands[summands_i++] = s;
      }
    }
  }

  if (mp._base.is_object() && !found_base_in_summands) {
    // Expected to find the object base with scale 1 among the summands!
    mp._base = Base::make_unknown();
    for (uint i = 0; i < SUMMANDS_SIZE; i++) {
      mp._summands[i] = mp._all_summands[i];
    }
  }

  mp._con = _con;
}

MemPointerAliasing MemPointer::get_aliasing_with(const MemPointer& other
                                                 NOT_PRODUCT( COMMA bool trace )) const {
  if (is_empty() || other.is_empty()) {
    return MemPointerAliasing::make_unknown();
  }
  if (_base.is_unknown() || other._base.is_unknown()) {
    return MemPointerAliasing::make_unknown();
  }

  // Check if all non-base summands are identical.
  for (uint i = 0; i < SUMMANDS_SIZE; i++) {
    if (_summands[i] != other._summands[i]) {
      return MemPointerAliasing::make_unknown();
    }
  }

  const NoOverflowInt distance = other.con() - this->con();
  if (distance.is_NaN()) {
    return MemPointerAliasing::make_unknown();
  }

  if (_base.known_equal(other._base)) {
    return MemPointerAliasing::make_always_at_distance(distance);
  }

  if (_base.Speculatively_equal_or_not_in_same_object(other._base)) {
    return MemPointerAliasing::make_not_or_at_distance(distance);
  }

  return MemPointerAliasing::make_unknown();
}
