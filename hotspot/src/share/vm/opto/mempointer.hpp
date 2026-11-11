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

#ifndef SHARE_VM_OPTO_MEMPOINTER_HPP
#define SHARE_VM_OPTO_MEMPOINTER_HPP

#include "opto/memnode.hpp"
#include "opto/mulnode.hpp"
#include "opto/node.hpp"
#include "opto/noOverflowInt.hpp"
#include "opto/subnode.hpp"
#include "utilities/growableArray.hpp"

// Following the MemPointer Lemma, a pointer can be decomposed into a linear expression of
// summands plus a constant:
//
//   pointer = SUM(scale_i * variable_i) + con
//
class MemPointerSummand : public StackObj {
private:
  Node* _variable;
  NoOverflowInt _scale; // NaN implies invalid summand

public:
  MemPointerSummand() :
      _variable(nullptr),
      _scale(NoOverflowInt::make_NaN()) {}
  MemPointerSummand(Node* variable, const NoOverflowInt& scale) :
      _variable(variable),
      _scale(scale)
  {
    assert(_variable != nullptr, "variable cannot be null");
    assert(!_scale.is_zero(), "non-zero scale");
  }

  Node* variable() const { return _variable; }
  NoOverflowInt scale() const { return _scale; }

  friend bool operator==(const MemPointerSummand& a, const MemPointerSummand& b) {
    if (a.variable() == nullptr && b.variable() == nullptr) {
      return true;
    }
    return a.variable() == b.variable() && a.scale() == b.scale();
  }

  friend bool operator!=(const MemPointerSummand& a, const MemPointerSummand& b) {
    return !(a == b);
  }

  // Sort by variable idx.
  static int cmp_by_variable_idx(MemPointerSummand* a, MemPointerSummand* b) {
    if (a->variable() == b->variable()) { return 0; }
    if (a->variable() == nullptr) { return  1; }
    if (b->variable() == nullptr) { return -1; }
    return (a->variable()->_idx < b->variable()->_idx) ? -1 : 1;
  }

#ifndef PRODUCT
  void print_on(outputStream* st) const {
    if (_variable == nullptr) {
      st->print("Empty");
    } else {
      st->print("MemPointerSummand[");
      _scale.print_on(st);
      st->print(" * [%d %s]]", _variable->_idx, _variable->Name());
    }
  }
#endif
};

class MemPointerRawSummand : public StackObj {
private:
  Node* _variable;
  NoOverflowInt _scaleI;
  NoOverflowInt _scaleL;
  int _int_group;

public:
  MemPointerRawSummand() :
      _variable(nullptr),
      _scaleI(NoOverflowInt::make_NaN()),
      _scaleL(NoOverflowInt::make_NaN()),
      _int_group(0) {}

  MemPointerRawSummand(Node* variable, const NoOverflowInt& scaleI, const NoOverflowInt& scaleL, int int_group) :
      _variable(variable),
      _scaleI(scaleI),
      _scaleL(scaleL),
      _int_group(int_group)
  {
    assert(_variable != nullptr, "must have variable");
    assert(!_scaleI.is_zero(), "non-zero scaleI");
    assert(!_scaleL.is_zero(), "non-zero scaleL");
  }

  Node* variable() const { return _variable; }
  NoOverflowInt scaleI() const { return _scaleI; }
  NoOverflowInt scaleL() const { return _scaleL; }
  int int_group() const { return _int_group; }

  // Sort first by int_group, then by variable idx, then by scaleL.
  static int cmp_for_sort(MemPointerRawSummand* a, MemPointerRawSummand* b) {
    if (a->int_group() != b->int_group()) {
      return (a->int_group() < b->int_group()) ? -1 : 1;
    }
    if (a->variable() != b->variable()) {
      if (a->variable() == nullptr) { return  1; }
      if (b->variable() == nullptr) { return -1; }
      return (a->variable()->_idx < b->variable()->_idx) ? -1 : 1;
    }
    return cmp(a->scaleL(), b->scaleL());
  }

#ifndef PRODUCT
  void print_on(outputStream* st) const {
    if (_variable == nullptr) {
      st->print("Empty");
    } else {
      st->print("MemPointerRawSummand[(");
      _scaleL.print_on(st);
      st->print(") * (");
      _scaleI.print_on(st);
      st->print(") * [%d %s], int_group=%d]", _variable->_idx, _variable->Name(), _int_group);
    }
  }
#endif
};

class MemPointerAliasing : public StackObj {
private:
  enum Aliasing {
    Unknown,
    Always,
    NotOrAtDistance
  };

  const Aliasing _aliasing;
  const NoOverflowInt _distance;

  MemPointerAliasing(const Aliasing aliasing, const NoOverflowInt distance) :
    _aliasing(aliasing),
    _distance(distance) {}

public:
  static MemPointerAliasing make_unknown() {
    return MemPointerAliasing(Unknown, NoOverflowInt::make_NaN());
  }

  static MemPointerAliasing make_always_at_distance(const NoOverflowInt distance) {
    assert(!distance.is_NaN(), "must be valid distance");
    return MemPointerAliasing(Always, distance);
  }

  static MemPointerAliasing make_not_or_at_distance(const NoOverflowInt distance) {
    assert(!distance.is_NaN(), "must be valid distance");
    return MemPointerAliasing(NotOrAtDistance, distance);
  }

  bool is_unknown() const {
    return _aliasing == Unknown;
  }

  // Check if the two MemPointers always alias at the given distance, i.e. the two
  // pointers have the same bases and variables, only their constants differ by distance.
  bool is_always_at_distance(const int distance) const {
    if (_aliasing == Always) {
      assert(!_distance.is_NaN(), "must be valid distance");
      return _distance == NoOverflowInt(distance);
    }
    return false;
  }

  // Use this query for speculative runtime checks. If the two pointers have the same
  // summands, except maybe for the object base, we cannot statically know if the two
  // pointers belong to the same object or not.
  bool is_not_or_at_distance(const int distance) const {
    if (_aliasing == Always || _aliasing == NotOrAtDistance) {
      assert(!_distance.is_NaN(), "must be valid distance");
      return _distance == NoOverflowInt(distance);
    }
    return false;
  }
};

class MemPointerParserCallback : public StackObj {
private:
  static MemPointerParserCallback _empty;
public:
  static MemPointerParserCallback& empty() { return _empty; }
  virtual void callback(Node* n) {}
};

// The "MemPointer" represents a decomposed pointer of a MemNode (Load or Store), or any general pointer node.
class MemPointer : public StackObj {
public:
  // Due to lack of constexpr, we define constants with enums:
  enum Constants {
    // At most 8 summands, more are unlikely to be useful.
    SUMMANDS_SIZE = 8,
    // A constant counts as a trivial summand in the worklist.
    WORKLIST_MAX_SIZE = 32
  };

  class Base : public StackObj {
  private:
    enum Kind {
      Unknown,
      Object,
      Native
    };

    Kind _kind;
    Node* _object;

    Base(Kind kind, Node* object) : _kind(kind), _object(object) {}

  public:
    Base() : _kind(Unknown), _object(nullptr) {}

    static Base make_unknown() {
      return Base(Unknown, nullptr);
    }

    static Base make_native() {
      return Base(Native, nullptr);
    }

    static Base make_object(Node* object) {
      assert(object != nullptr && !object->is_top(), "valid object node");
      return Base(Object, object);
    }

    bool is_unknown() const { return _kind == Unknown; }
    bool is_object()  const { return _kind == Object; }
    bool is_native()  const { return _kind == Native; }

    Node* object() const {
      assert(is_object(), "only call for object base");
      return _object;
    }

    // Two known bases are known to be equal when both are native, or both have the same object node.
    bool known_equal(const Base& other) const {
      if (is_native() && other.is_native()) { return true; }
      if (is_object() && other.is_object()) { return _object == other._object; }
      return false;
    }

    // Two known object bases could either alias (at runtime same object) or not alias (different objects).
    bool Speculatively_equal_or_not_in_same_object(const Base& other) const {
      return is_object() && other.is_object();
    }

#ifndef PRODUCT
    void print_on(outputStream* st) const {
      switch (_kind) {
      case Unknown:
        st->print("Unknown");
        break;
      case Native:
        st->print("Native");
        break;
      case Object:
        st->print("Object[%d %s]", _object->_idx, _object->Name());
        break;
      }
    }
#endif
  };

private:
  const MemNode* _mem; // May be null if parsed from general pointer node

  Base _base;

  // Constant offset in bytes. If it is NaN, then the MemPointer is invalid.
  NoOverflowInt _con;

  // Summands sorted by variable->_idx, without duplicates, and without zero scales.
  MemPointerSummand _summands[SUMMANDS_SIZE];

  // Raw summands that do not have the Base filtered out yet.
  MemPointerSummand _all_summands[SUMMANDS_SIZE];

  NOT_PRODUCT( const uint _trace_id; )

  MemPointer() :
    _mem(nullptr),
    _base(Base::make_unknown()),
    _con(NoOverflowInt::make_NaN())
    NOT_PRODUCT( COMMA _trace_id(0) ) {}

  MemPointer(const MemNode* mem,
             Node* pointer,
             MemPointerParserCallback& callback
             NOT_PRODUCT( COMMA bool trace )) :
    _mem(mem),
    _base(Base::make_unknown()),
    _con(NoOverflowInt::make_NaN())
    NOT_PRODUCT( COMMA _trace_id(init_trace_id()) )
  {
    assert(pointer != nullptr, "pointer cannot be null");
    MemPointerParser::parse(pointer, callback, *this NOT_PRODUCT( COMMA trace ));
  }

  static uint init_trace_id() {
    static uint next_trace_id = 0;
    return next_trace_id++;
  }

  class MemPointerParser : public StackObj {
  private:
    GrowableArray<MemPointerRawSummand> _worklist;
    GrowableArray<MemPointerRawSummand> _raw_summands;
    int _next_int_group;
    NoOverflowInt _con;
    MemPointerParserCallback& _callback;

    MemPointerParser(MemPointerParserCallback& callback) :
      _worklist(WORKLIST_MAX_SIZE),
      _raw_summands(SUMMANDS_SIZE),
      _next_int_group(1),
      _con(NoOverflowInt(0)),
      _callback(callback) {}

    void parse_sub_expression(const MemPointerRawSummand& s);
    bool is_safe_to_decompose_op(const int opc, const NoOverflowInt& scaleL) const;
    void canonicalize_raw_summands(MemPointer& mp);

  public:
    static void parse(Node* pointer,
                      MemPointerParserCallback& callback,
                      MemPointer& mp
                      NOT_PRODUCT( COMMA bool trace ));
  };

public:
  // Empty/invalid MemPointer
  static MemPointer make_empty() {
    return MemPointer();
  }

  // Construct a MemPointer from a MemNode (Load or Store).
  static MemPointer make(const MemNode* mem,
                         MemPointerParserCallback& callback = MemPointerParserCallback::empty()
                         NOT_PRODUCT( COMMA bool trace = false )) {
    assert(mem != nullptr, "mem cannot be null");
    Node* pointer = mem->in(MemNode::Address);
    if (pointer == nullptr || pointer->is_top()) {
      return make_empty();
    }
    return MemPointer(mem, pointer, callback NOT_PRODUCT( COMMA trace ));
  }

  // Construct a MemPointer from any pointer node.
  static MemPointer make(Node* pointer,
                         MemPointerParserCallback& callback = MemPointerParserCallback::empty()
                         NOT_PRODUCT( COMMA bool trace = false )) {
    if (pointer == nullptr || pointer->is_top()) {
      return make_empty();
    }
    if (pointer->is_Mem()) {
      return make(pointer->as_Mem(), callback NOT_PRODUCT( COMMA trace ));
    }
    return MemPointer(nullptr, pointer, callback NOT_PRODUCT( COMMA trace ));
  }

  bool is_empty() const { return _con.is_NaN(); }
  const MemNode* mem() const {
    assert(_mem != nullptr, "must be constructed from MemNode");
    return _mem;
  }

  const Base& base() const { return _base; }
  const NoOverflowInt con() const { return _con; }
  const MemPointerSummand& summands_at(uint i) const {
    assert(i < SUMMANDS_SIZE, "out of bounds");
    return _summands[i];
  }
  const MemPointerSummand& all_summands_at(uint i) const {
    assert(i < SUMMANDS_SIZE, "out of bounds");
    return _all_summands[i];
  }

  MemPointerAliasing get_aliasing_with(const MemPointer& other
                                       NOT_PRODUCT( COMMA bool trace = false )) const;

#ifndef PRODUCT
  void print_on(outputStream* st = tty) const {
    st->print("MemPointer[%d, ", _trace_id);
    if (_mem != nullptr) {
      st->print("mem: %d %s, ", _mem->_idx, _mem->Name());
    }
    if (is_empty()) {
      st->print_cr("EMPTY]");
      return;
    }
    st->print("base: ");
    _base.print_on(st);
    st->print(", con: ");
    _con.print_on(st);
    for (uint i = 0; i < SUMMANDS_SIZE; i++) {
      const MemPointerSummand& s = _summands[i];
      if (s.variable() != nullptr) {
        st->print(", ");
        s.print_on(st);
      }
    }
    st->print_cr("]");
  }
#endif
};

#endif // SHARE_VM_OPTO_MEMPOINTER_HPP
