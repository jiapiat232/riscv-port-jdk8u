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

#ifndef SHARE_VM_OPTO_NOOVERFLOWINT_HPP
#define SHARE_VM_OPTO_NOOVERFLOWINT_HPP

#include "memory/allocation.hpp"
#include "utilities/globalDefinitions.hpp"

#ifndef NONCOPYABLE
#define NONCOPYABLE(C) C(C const&) = delete; C& operator=(C const&) = delete
#endif
#include "utilities/ostream.hpp"

// The NoOverflowInt class represents values of type jint.
// All operations checks for overflow; if it overflows the resulting NoOverflowInt is set to NaN.
// Every operator handles the NaN entries explicitly.
class NoOverflowInt : public StackObj {
private:
  bool _is_NaN;
  jint _value;

public:
  constexpr NoOverflowInt() : _is_NaN(true), _value(0) {}
  explicit constexpr NoOverflowInt(jint value) : _is_NaN(false), _value(value) {}

  static constexpr NoOverflowInt make_NaN() { return NoOverflowInt(); }

  bool is_NaN() const { return _is_NaN; }

  jint value() const {
    assert(!is_NaN(), "Cannot read value directly when is_NaN.");
    return _value;
  }

  bool is_zero() const { return !is_NaN() && value() == 0; }
  bool is_one()  const { return !is_NaN() && value() == 1; }

  friend NoOverflowInt operator+(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return make_NaN(); }
    jlong res = (jlong)a.value() + (jlong)b.value();
    if ((jlong)(jint)res != res) {
      return make_NaN();
    }
    return NoOverflowInt((jint)res);
  }

  friend NoOverflowInt operator-(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return make_NaN(); }
    jlong res = (jlong)a.value() - (jlong)b.value();
    if ((jlong)(jint)res != res) {
      return make_NaN();
    }
    return NoOverflowInt((jint)res);
  }

  friend NoOverflowInt operator*(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return make_NaN(); }
    jlong res = (jlong)a.value() * (jlong)b.value();
    if ((jlong)(jint)res != res) {
      return make_NaN();
    }
    return NoOverflowInt((jint)res);
  }

  friend NoOverflowInt operator<<(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return make_NaN(); }
    jint shift = b.value();
    if (shift < 0 || shift >= 31) { return make_NaN(); }
    return a * NoOverflowInt(1 << shift);
  }

  friend NoOverflowInt operator-(const NoOverflowInt& a) {
    return NoOverflowInt(0) - a;
  }

  friend bool operator==(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return false; }
    return a.value() == b.value();
  }

  friend bool operator!=(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return false; }
    return a.value() != b.value();
  }

  friend bool operator<(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return false; }
    return a.value() < b.value();
  }

  friend bool operator<=(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return false; }
    return a.value() <= b.value();
  }

  friend bool operator>(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return false; }
    return a.value() > b.value();
  }

  friend bool operator>=(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN() || b.is_NaN()) { return false; }
    return a.value() >= b.value();
  }

  NoOverflowInt abs() const {
    if (is_NaN()) { return make_NaN(); }
    if (value() < 0) {
      return -(*this);
    }
    return *this;
  }

  bool is_power_of_2() const {
    return !is_NaN() && value() > 0 && ::is_power_of_2(value());
  }

  int exact_log2() const {
    assert(is_power_of_2(), "exact_log2 is only supported for power of 2 values");
    return ::exact_log2(value());
  }

  friend int cmp(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN()) {
      return b.is_NaN() ? 0 : -1;
    } else if (b.is_NaN()) {
      return 1;
    }
    if (a.value() < b.value()) { return -1; }
    if (a.value() > b.value()) { return  1; }
    return 0;
  }

  //Modulo which behaves well with negative numbers, the result is always in [0, abs(b)).
  // Returns NaN if b is 0 or min_jint, or if a or b is NaN.
  friend NoOverflowInt positive_modulo(const NoOverflowInt& a, const NoOverflowInt& b) {
    if (a.is_NaN()) { return make_NaN(); }
    NoOverflowInt b_abs = b.abs();
    if (b_abs.is_NaN() || b_abs.is_zero()) { return make_NaN(); }
    jint m = a.value() % b_abs.value();
    if (m < 0) {
      m += b_abs.value();
    }
    assert(0 <= m && m < b_abs.value(), "post-condition: positive modulo");
    return NoOverflowInt(m);
  }

  NOT_PRODUCT(void print_on(outputStream* st = tty) const {
    if (is_NaN()) {
      st->print("NaN");
    } else {
      st->print("%d", value());
    }
  })
};

#endif // SHARE_VM_OPTO_NOOVERFLOWINT_HPP
