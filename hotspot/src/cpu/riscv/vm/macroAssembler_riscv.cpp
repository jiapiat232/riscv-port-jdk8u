/*
 * Copyright (c) 1997, 2026, Oracle and/or its affiliates. All rights reserved.
 * Copyright (c) 2020, 2022, Huawei Technologies Co., Ltd. All rights reserved.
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
#include "asm/assembler.hpp"
#include "asm/assembler.inline.hpp"
#include "code/codeCache.hpp"
#include "code/compiledIC.hpp"
#include "compiler/jitPmuProfiler.hpp"
#include "memory/barrierSet.hpp"
#include "memory/cardTableModRefBS.hpp"
#include "memory/metaspace.hpp"
#include "memory/resourceArea.hpp"
#include "memory/universe.hpp"
#include "nativeInst_riscv.hpp"
#include "oops/instanceKlass.hpp"
#include "oops/klass.inline.hpp"
#include "oops/method.hpp"
#include "runtime/biasedLocking.hpp"
#include "runtime/jniHandles.hpp"
#include "runtime/os.hpp"
#include "runtime/sharedRuntime.hpp"
#include "runtime/stubRoutines.hpp"
#include "runtime/thread.hpp"
#ifdef COMPILER2
#include "vmreg_riscv.inline.hpp"
#include "opto/compile.hpp"
#include "opto/g1BarrierSetC2.hpp"
#include "opto/subnode.hpp"
#endif

#ifdef PRODUCT
#define BLOCK_COMMENT(str) /* nothing */
#else
#define BLOCK_COMMENT(str) block_comment(str)
#endif

// -------------------------------------------------------------
// 64-bit Pointer and Constant Loading (movptr vs li)
// -------------------------------------------------------------
// Architectural Note:
// - movptr(dst, val) MUST emit a fixed-length 6-instruction (24-byte) patchable
//   sequence (lui + addi + slli(11) + addi + slli(6) + addi) so that runtime
//   relocations and NativeMovConstReg::set_data can safely patch 48-bit pointers
//   even when compiled initially with NULL/0 placeholders.
// - li(dst, val) emits variable-length (1..6 instructions) optimized immediate
//   loading for non-patchable constants.
void MacroAssembler::movptr_with_offset(Register Rd, address addr, int32_t &offset) {
  NoCompressibleRegion ncr(this);
  int64_t imm64 = (int64_t)addr;
  #ifndef PRODUCT
  {
    // Check that address fits in 48-bit unsigned range (below 0x0000fffff0000000 where lui bit 31 is 0)
    // or is -1 (Universe::non_oop_word)
    assert((uint64_t)imm64 < (0x7ffff800ULL << 17) || imm64 == (int64_t)-1,
           "48-bit address constant overflow in movptr");
  }
  #endif
  // Load upper 31 bits (use signed shift so imm64 == -1 produces imm = -1, upper = 0, lower = -1)
  int64_t imm = imm64 >> 17;
  int64_t upper = imm, lower = imm;
  lower = (lower << 52) >> 52;
  upper -= lower;
  upper = (int32_t)upper;
  lui(Rd, upper);
  addi(Rd, Rd, lower);

  // Load the rest 17 bits.
  slli(Rd, Rd, 11);
  addi(Rd, Rd, (imm64 >> 6) & 0x7ff);
  slli(Rd, Rd, 6);

  // This 6-bit offset will be used by following addi/jalr/ld.
  offset = imm64 & 0x3f;
}

void MacroAssembler::movptr(Register dst, intptr_t val) {
  NoCompressibleRegion ncr(this);
  int32_t offset = 0;
  movptr_with_offset(dst, (address)val, offset);
  addi(dst, dst, offset);
}

void MacroAssembler::li(Register Rd, int64_t imm) {
  // int64_t is in range -2048 ~ 2047 (12 bits)
  if (is_simm12(imm)) {
    addi(Rd, zr, (int32_t)imm);
    return;
  }

  // int64_t is in range -2147483648 ~ 2147483647 (32 bits)
  if (is_simm32(imm)) {
    int32_t upper = (int32_t)imm, lower = (int32_t)imm;
    lower = (lower << 20) >> 20;
    upper -= lower;
    lui(Rd, upper);
    if (lower != 0) {
      addiw(Rd, Rd, lower);
    }
    return;
  }

  // Full 64-bit constant decomposition (matches JDK 19 Assembler::_li)
  int64_t upper = imm, lower = imm;
  lower = ((int32_t)imm << 20) >> 20;
  upper -= lower;

  int shift = 12;
  while (((upper >> shift) & 1) == 0) {
    shift++;
  }

  li(Rd, upper >> shift);
  slli(Rd, Rd, shift);
  if (lower != 0) {
    addi(Rd, Rd, lower);
  }
}

void MacroAssembler::mv(Register Rd, Address dest) {
  assert(dest.getMode() == Address::literal, "address mode should be literal");
  NoCompressibleRegion ncr(this);
  InstructionMark im(this);
  code_section()->relocate(pc(), dest.rspec());
  movptr(Rd, (intptr_t)dest.target());
}

// -------------------------------------------------------------
// Memory Operations using Address
// -------------------------------------------------------------
void MacroAssembler::ld(Register dst, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(dst, adr, offset);
    Assembler::ld(dst, dst, offset);
  } else if (adr.is_simm12()) {
    Assembler::ld(dst, adr.base(), adr.offset());
  } else {
    Register scratch = (dst == adr.base()) ? tmp : dst;
    assert_different_registers(scratch, adr.base());
    li(scratch, adr.offset());
    add(scratch, adr.base(), scratch);
    Assembler::ld(dst, scratch, 0);
  }
}

void MacroAssembler::sd(Register src, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    assert_different_registers(src, tmp);
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::sd(src, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::sd(src, adr.base(), adr.offset());
  } else {
    assert_different_registers(src, tmp);
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::sd(src, tmp, 0);
  }
}

void MacroAssembler::lw(Register dst, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(dst, adr, offset);
    Assembler::lw(dst, dst, offset);
  } else if (adr.is_simm12()) {
    Assembler::lw(dst, adr.base(), adr.offset());
  } else {
    Register scratch = (dst == adr.base()) ? tmp : dst;
    assert_different_registers(scratch, adr.base());
    li(scratch, adr.offset());
    add(scratch, adr.base(), scratch);
    Assembler::lw(dst, scratch, 0);
  }
}

void MacroAssembler::sw(Register src, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    assert_different_registers(src, tmp);
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::sw(src, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::sw(src, adr.base(), adr.offset());
  } else {
    assert_different_registers(src, tmp);
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::sw(src, tmp, 0);
  }
}

void MacroAssembler::lh(Register dst, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(dst, adr, offset);
    Assembler::lh(dst, dst, offset);
  } else if (adr.is_simm12()) {
    Assembler::lh(dst, adr.base(), adr.offset());
  } else {
    Register scratch = (dst == adr.base()) ? tmp : dst;
    assert_different_registers(scratch, adr.base());
    li(scratch, adr.offset());
    add(scratch, adr.base(), scratch);
    Assembler::lh(dst, scratch, 0);
  }
}

void MacroAssembler::sh(Register src, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    assert_different_registers(src, tmp);
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::sh(src, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::sh(src, adr.base(), adr.offset());
  } else {
    assert_different_registers(src, tmp);
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::sh(src, tmp, 0);
  }
}

void MacroAssembler::lb(Register dst, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(dst, adr, offset);
    Assembler::lb(dst, dst, offset);
  } else if (adr.is_simm12()) {
    Assembler::lb(dst, adr.base(), adr.offset());
  } else {
    Register scratch = (dst == adr.base()) ? tmp : dst;
    assert_different_registers(scratch, adr.base());
    li(scratch, adr.offset());
    add(scratch, adr.base(), scratch);
    Assembler::lb(dst, scratch, 0);
  }
}

void MacroAssembler::sb(Register src, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    assert_different_registers(src, tmp);
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::sb(src, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::sb(src, adr.base(), adr.offset());
  } else {
    assert_different_registers(src, tmp);
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::sb(src, tmp, 0);
  }
}

void MacroAssembler::lbu(Register rd, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(rd, adr, offset);
    Assembler::lbu(rd, rd, offset);
  } else if (adr.is_simm12()) {
    Assembler::lbu(rd, adr.base(), adr.offset());
  } else {
    Register scratch = (rd == adr.base()) ? tmp : rd;
    assert_different_registers(scratch, adr.base());
    li(scratch, adr.offset());
    add(scratch, adr.base(), scratch);
    Assembler::lbu(rd, scratch, 0);
  }
}

void MacroAssembler::lhu(Register rd, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(rd, adr, offset);
    Assembler::lhu(rd, rd, offset);
  } else if (adr.is_simm12()) {
    Assembler::lhu(rd, adr.base(), adr.offset());
  } else {
    Register scratch = (rd == adr.base()) ? tmp : rd;
    assert_different_registers(scratch, adr.base());
    li(scratch, adr.offset());
    add(scratch, adr.base(), scratch);
    Assembler::lhu(rd, scratch, 0);
  }
}

void MacroAssembler::lwu(Register rd, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(rd, adr, offset);
    Assembler::lwu(rd, rd, offset);
  } else if (adr.is_simm12()) {
    Assembler::lwu(rd, adr.base(), adr.offset());
  } else {
    Register scratch = (rd == adr.base()) ? tmp : rd;
    assert_different_registers(scratch, adr.base());
    li(scratch, adr.offset());
    add(scratch, adr.base(), scratch);
    Assembler::lwu(rd, scratch, 0);
  }
}

void MacroAssembler::fld(FloatRegister dst, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::fld(dst, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::fld(dst, adr.base(), adr.offset());
  } else {
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::fld(dst, tmp, 0);
  }
}

void MacroAssembler::fsd(FloatRegister src, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::fsd(src, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::fsd(src, adr.base(), adr.offset());
  } else {
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::fsd(src, tmp, 0);
  }
}

void MacroAssembler::flw(FloatRegister dst, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::flw(dst, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::flw(dst, adr.base(), adr.offset());
  } else {
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::flw(dst, tmp, 0);
  }
}

void MacroAssembler::fsw(FloatRegister src, Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    Assembler::fsw(src, tmp, offset);
  } else if (adr.is_simm12()) {
    Assembler::fsw(src, adr.base(), adr.offset());
  } else {
    assert_different_registers(adr.base(), tmp);
    li(tmp, adr.offset());
    add(tmp, adr.base(), tmp);
    Assembler::fsw(src, tmp, 0);
  }
}

void MacroAssembler::prefetch_r(Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    if ((offset & 0x1f) == 0 && is_simm12(offset)) {
      Assembler::prefetch_r(tmp, offset);
    } else {
      addi(tmp, tmp, offset);
      Assembler::prefetch_r(tmp, 0);
    }
  } else {
    int32_t off = adr.offset();
    if (is_simm12(off) && (off & 0x1f) == 0) {
      Assembler::prefetch_r(adr.base(), off);
    } else if (is_simm12(off)) {
      addi(tmp, adr.base(), off);
      Assembler::prefetch_r(tmp, 0);
    } else {
      assert_different_registers(adr.base(), tmp);
      li(tmp, off);
      add(tmp, adr.base(), tmp);
      Assembler::prefetch_r(tmp, 0);
    }
  }
}

void MacroAssembler::prefetch_w(Address adr, Register tmp) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    int32_t offset = 0;
    la_patchable(tmp, adr, offset);
    if ((offset & 0x1f) == 0 && is_simm12(offset)) {
      Assembler::prefetch_w(tmp, offset);
    } else {
      addi(tmp, tmp, offset);
      Assembler::prefetch_w(tmp, 0);
    }
  } else {
    int32_t off = adr.offset();
    if (is_simm12(off) && (off & 0x1f) == 0) {
      Assembler::prefetch_w(adr.base(), off);
    } else if (is_simm12(off)) {
      addi(tmp, adr.base(), off);
      Assembler::prefetch_w(tmp, 0);
    } else {
      assert_different_registers(adr.base(), tmp);
      li(tmp, off);
      add(tmp, adr.base(), tmp);
      Assembler::prefetch_w(tmp, 0);
    }
  }
}

// -------------------------------------------------------------
// Stack Frame Construction
// -------------------------------------------------------------
void MacroAssembler::build_frame(int framesize) {
  assert(framesize >= 16 && (framesize % 16) == 0, "frame size must be 16-byte aligned");
  if (is_simm12(framesize)) {
    addi(sp, sp, -framesize);
    sd(ra, Address(sp, framesize - 8));
    sd(fp, Address(sp, framesize - 16));
    addi(fp, sp, framesize);
  } else {
    li(t0, framesize);
    sub(sp, sp, t0);
    add(t0, sp, t0);
    sd(ra, Address(t0, -8));
    sd(fp, Address(t0, -16));
    mv(fp, t0);
  }
}

void MacroAssembler::remove_frame(int framesize) {
  assert(framesize >= 16 && (framesize % 16) == 0, "frame size must be 16-byte aligned");
  if (is_simm12(framesize)) {
    ld(ra, Address(sp, framesize - 8));
    ld(fp, Address(sp, framesize - 16));
    addi(sp, sp, framesize);
  } else {
    li(t0, framesize);
    add(t0, sp, t0);
    ld(ra, Address(t0, -8));
    ld(fp, Address(t0, -16));
    mv(sp, t0);
  }
}

void MacroAssembler::bang_stack_with_offset(int offset) {
  // stack grows down, caller passes positive offset
  assert(offset > 0, "must bang with positive offset");
  if (offset <= 2048) {
    sd(zr, Address(sp, -offset));
  } else {
    li(t0, offset);
    sub(t0, sp, t0);
    sd(zr, Address(t0, 0));
  }
}

// Writes to stack successive pages until offset reached to check for
// stack overflow + shadow pages. This clobbers tmp.
void MacroAssembler::bang_stack_size(Register size, Register tmp) {
  assert_different_registers(tmp, size, t0);
  mv(tmp, sp);
  Label loop;
  li(t0, os::vm_page_size());
  bind(loop);
  sub(tmp, tmp, t0);
  subw(size, size, t0);
  sd(size, Address(tmp, 0));
  bgtz(size, loop);

  // Bang down shadow pages too.
  // The -1 because we already subtracted 1 page.
  for (int i = 0; i < StackShadowPages - 1; i++) {
    sub(tmp, tmp, t0);
    sd(size, Address(tmp, 0));
  }
}

// Java expression stack operations (esp)
// Conforms to AArch64 port design and HotSpot interpreter conventions:
// push/pop on registers manipulate Java expression stack (esp).
// C stack (sp) operations require explicit 16-byte alignment under RISC-V ABI.
void MacroAssembler::push(Register r) {
  addi(esp, esp, -wordSize);
  sd(r, Address(esp, 0));
}

void MacroAssembler::pop(Register r) {
  ld(r, Address(esp, 0));
  addi(esp, esp, wordSize);
}

void MacroAssembler::push(FloatRegister r) {
  addi(esp, esp, -wordSize);
  fsd(r, Address(esp, 0));
}

void MacroAssembler::pop(FloatRegister r) {
  fld(r, Address(esp, 0));
  addi(esp, esp, wordSize);
}

void MacroAssembler::push_reg(Register r) {
  push(r);
}

void MacroAssembler::pop_reg(Register r) {
  pop(r);
}

int MacroAssembler::bitset_to_regs(unsigned int bitset, unsigned char* regs) {
  int count = 0;
  // Scan bitset to accumulate register indices (0..31)
  for (int reg = 31; reg >= 0; reg--) {
    if ((1U << 31) & bitset) {
      regs[count++] = reg;
    }
    bitset <<= 1;
  }
  return count;
}

// Push registers in the bitset supplied to the specified stack (e.g., sp).
// Reserves an extra word slot when count is odd to guarantee 16-byte stack alignment per RISC-V psABI.
int MacroAssembler::push_reg(unsigned int bitset, Register stack) {
  DEBUG_ONLY(int words_pushed = 0;)

  unsigned char regs[32];
  int count = bitset_to_regs(bitset, regs);
  int offset = is_even(count) ? 0 : wordSize;

  if (count) {
    subi(stack, stack, count * wordSize + offset);
  }
  for (int i = count - 1; i >= 0; i--) {
    sd(as_Register(regs[i]), Address(stack, (count - 1 - i) * wordSize + offset));
    DEBUG_ONLY(words_pushed++;)
  }

  assert(words_pushed == count, "oops, pushed != count");
  return count;
}

int MacroAssembler::pop_reg(unsigned int bitset, Register stack) {
  DEBUG_ONLY(int words_popped = 0;)

  unsigned char regs[32];
  int count = bitset_to_regs(bitset, regs);
  int offset = is_even(count) ? 0 : wordSize;

  for (int i = count - 1; i >= 0; i--) {
    ld(as_Register(regs[i]), Address(stack, (count - 1 - i) * wordSize + offset));
    DEBUG_ONLY(words_popped++;)
  }

  if (count) {
    addi(stack, stack, count * wordSize + offset);
  }
  assert(words_popped == count, "oops, popped != count");
  return count;
}

void MacroAssembler::push_call_clobbered_registers_except(RegSet exclude) {
  // Push integer registers x7, x10-x17, x28-x31.
  push_reg(RegSet::of(x7) + RegSet::range(x10, x17) + RegSet::range(x28, x31) - exclude, sp);

  // Push float registers f0-f7, f10-f17, f28-f31 (20 caller-saved float regs).
  subi(sp, sp, wordSize * 20);
  int offset = 0;
  for (int i = 0; i < 32; i++) {
    if (i <= f7->encoding() || i >= f28->encoding() || (i >= f10->encoding() && i <= f17->encoding())) {
      fsd(as_FloatRegister(i), Address(sp, wordSize * (offset++)));
    }
  }
}

void MacroAssembler::pop_call_clobbered_registers_except(RegSet exclude) {
  int offset = 0;
  for (int i = 0; i < 32; i++) {
    if (i <= f7->encoding() || i >= f28->encoding() || (i >= f10->encoding() && i <= f17->encoding())) {
      fld(as_FloatRegister(i), Address(sp, wordSize * (offset++)));
    }
  }
  addi(sp, sp, wordSize * 20);

  pop_reg(RegSet::of(x7) + RegSet::range(x10, x17) + RegSet::range(x28, x31) - exclude, sp);
}

void MacroAssembler::push_CPU_state() {
  // integer registers, except zr(x0) & ra(x1) & sp(x2) & gp(x3) & tp(x4)
  push_reg(0xffffffe0, sp);

  // float registers
  subi(sp, sp, 32 * wordSize);
  for (int i = 0; i < 32; i++) {
    fsd(as_FloatRegister(i), Address(sp, i * wordSize));
  }
}

void MacroAssembler::pop_CPU_state() {
  // float registers
  for (int i = 0; i < 32; i++) {
    fld(as_FloatRegister(i), Address(sp, i * wordSize));
  }
  addi(sp, sp, 32 * wordSize);

  // integer registers, except zr(x0) & ra(x1) & sp(x2) & gp(x3) & tp(x4)
  pop_reg(0xffffffe0, sp);
}

void MacroAssembler::enter() {
  build_frame(16);
}

void MacroAssembler::leave() {
  mv(sp, fp);
  ld(ra, Address(sp, -8));
  ld(fp, Address(sp, -16));
}

// -------------------------------------------------------------
// Calls, Far Branches, Trampolines, and Inline Cache Calls
// -------------------------------------------------------------
void MacroAssembler::call(address entry) {
  movptr(t0, (intptr_t)entry);
  jalr(ra, t0, 0);
}

void MacroAssembler::jmp(address entry) {
  movptr(t0, (intptr_t)entry);
  jalr(zr, t0, 0);
}

void MacroAssembler::la_patchable(Register reg1, const Address &dest, int32_t &offset) {
  relocInfo::relocType rtype = dest.rspec().reloc()->type();
  assert(dest.getMode() == Address::literal, "la_patchable must be applied to a literal address");
  NoCompressibleRegion ncr(this);
  InstructionMark im(this);
  code_section()->relocate(pc(), dest.rspec());
  if ((rtype == relocInfo::internal_word_type ||
       (rtype != relocInfo::none && CodeCache::contains(dest.target()))) &&
      is_offset_in_range(dest.target() - pc(), 32)) {
    int64_t distance = dest.target() - pc();
    auipc(reg1, (int32_t)distance + 0x800);
    offset = ((int32_t)distance << 20) >> 20;
  } else {
    movptr_with_offset(reg1, dest.target(), offset);
  }
}

void MacroAssembler::far_jump(const Address& entry, CodeBuffer* cbuf, Register tmp) {
  assert(ReservedCodeCacheSize < 4*G, "branch out of range");
  NoCompressibleRegion ncr(this);
  if (entry.getMode() == Address::literal) {
    assert(CodeCache::find_blob(entry.target()) != NULL || !far_branches() || entry.target() != NULL,
           "destination of far jump must be valid");
    int32_t offset = 0;
    if (far_branches() || !CodeCache::contains(entry.target()) || !reachable_from_branch_at(pc(), entry.target())) {
      la_patchable(tmp, entry, offset);
      if (cbuf != NULL) { cbuf->set_insts_mark(); }
      jalr(zr, tmp, offset);
    } else {
      if (cbuf != NULL) { cbuf->set_insts_mark(); }
      InstructionMark im(this);
      code_section()->relocate(pc(), entry.rspec());
      int32_t distance = (int32_t)(entry.target() - pc());
      Assembler::jal(zr, distance);
    }
  } else {
    movptr(tmp, entry.offset());
    add(tmp, entry.base(), tmp);
    if (cbuf != NULL) { cbuf->set_insts_mark(); }
    jalr(zr, tmp, 0);
  }
}

void MacroAssembler::far_call(const Address& entry, CodeBuffer* cbuf, Register tmp) {
  assert(ReservedCodeCacheSize < 4*G, "branch out of range");
  NoCompressibleRegion ncr(this);
  if (entry.getMode() == Address::literal) {
    int32_t offset = 0;
    if (far_branches() || !CodeCache::contains(entry.target()) || !reachable_from_branch_at(pc(), entry.target())) {
      la_patchable(tmp, entry, offset);
      if (cbuf != NULL) { cbuf->set_insts_mark(); }
      jalr(ra, tmp, offset);
    } else {
      if (cbuf != NULL) { cbuf->set_insts_mark(); }
      InstructionMark im(this);
      code_section()->relocate(pc(), entry.rspec());
      int32_t distance = (int32_t)(entry.target() - pc());
      Assembler::jal(ra, distance);
    }
  } else {
    movptr(tmp, entry.offset());
    add(tmp, entry.base(), tmp);
    if (cbuf != NULL) { cbuf->set_insts_mark(); }
    jalr(ra, tmp, 0);
  }
}

static bool is_always_within_branch_range(Address entry) {
  // Check if a runtime call target inside CodeCache is guaranteed to be
  // reachable from anywhere in CodeCache without needing a trampoline stub.
  if (entry.rspec().type() != relocInfo::runtime_call_type) {
    return false;
  }
  address target = entry.target();
  if (!CodeCache::contains(target)) {
    return false;
  }
  if (!MacroAssembler::far_branches()) {
    return true;
  }
  return Assembler::reachable_from_branch_at(CodeCache::low_bound(), target) &&
         Assembler::reachable_from_branch_at(CodeCache::high_bound() - NativeInstruction::instruction_size, target);
}

address MacroAssembler::trampoline_call(Address entry, CodeBuffer* cbuf) {
  assert(entry.rspec().type() == relocInfo::runtime_call_type ||
         entry.rspec().type() == relocInfo::opt_virtual_call_type ||
         entry.rspec().type() == relocInfo::static_call_type ||
         entry.rspec().type() == relocInfo::virtual_call_type, "wrong reloc type");
  NoCompressibleRegion ncr(this);

  if (cbuf == NULL) {
    cbuf = code();
  }

  bool need_trampoline = far_branches() && !is_always_within_branch_range(entry);

  // Look up current Compile/C1 stub section if a trampoline is needed
  if (need_trampoline) {
    bool in_scratch_emit_size = false;
#ifdef COMPILER2
    // Do not emit a trampoline stub when C2 is computing instruction sizes
    // in a scratch buffer during Compile::shorten_branches!
    if (JavaThread::current()->is_Compiler_thread()) {
      CompileTask* task = ciEnv::current()->task();
      in_scratch_emit_size =
        (task != NULL && is_c2_compile(task->comp_level()) &&
         Compile::current()->in_scratch_emit_size());
    }
#endif
    if (!in_scratch_emit_size) {
      if (cbuf != NULL && cbuf->finalize_stubs_enabled() &&
          entry.rspec().type() == relocInfo::runtime_call_type) {
        cbuf->share_trampoline_for(entry.target(), offset());
      } else {
        address stub = emit_trampoline_stub(offset(), entry.target());
        if (stub == NULL) {
          return NULL; // CodeCache / stub section is full
        }
      }
    }
  }

  InstructionMark im(this);
  if (cbuf != NULL) {
    cbuf->set_insts_mark();
  }
  relocate(entry.rspec());
  if (!need_trampoline && reachable_from_branch_at(pc(), entry.target())) {
    Assembler::jal(ra, (int32_t)(entry.target() - pc()));
  } else {
    // Emit a self-jump placeholder; Relocation::pd_call_destination and
    // fix_relocation_after_move will link it to the trampoline stub.
    Assembler::jal(ra, (int32_t)0);
  }
  return pc();
}

address MacroAssembler::ic_call(address entry, jint method_index) {
  RelocationHolder rh = virtual_call_Relocation::spec(pc());
  movptr(xmethod, (intptr_t)Universe::non_oop_word());
  return trampoline_call(Address(entry, rh));
}

// Emit a trampoline stub for a call to dest at insts_call_instruction_offset.
address MacroAssembler::emit_trampoline_stub(int insts_call_instruction_offset, address dest) {
  NoCompressibleRegion ncr(this);
  // Start the stub: reserve space for alignment nop (4B) + trampoline stub (20B) = 24B
  address stub = start_a_stub(NativeInstruction::instruction_size +
                              NativeCallTrampolineStub::instruction_size);
  if (stub == NULL) {
    return NULL;  // CodeBuffer::expand failed
  }

  // Create a trampoline stub relocation which relates this trampoline stub
  // with the call instruction at insts_call_instruction_offset in the
  // instructions code-section.
  // Make sure the 64-bit destination address is 8-byte aligned after 3 instructions (12 bytes).
  align(wordSize, NativeCallTrampolineStub::data_offset);
  relocate(trampoline_stub_Relocation::spec(code()->insts()->start() +
                                            insts_call_instruction_offset));
  const int stub_start_offset = offset();

  // Layout (20 bytes total = 3 instructions + 8-byte embedded 64-bit target):
  //   0: auipc t0, 0
  //   4: ld    t0, 12(t0)
  //   8: jr    t0
  //  12: .dword dest (guaranteed 8-byte aligned in CodeBuffer)
  Label target_addr;
  ld(t0, target_addr);
  jr(t0);
  bind(target_addr);
  assert(offset() - stub_start_offset == NativeCallTrampolineStub::data_offset,
         "should be at data_offset");
  assert(offset() % wordSize == 0, "target_addr must be 8-byte aligned");
  emit_int64((int64_t)dest);

  assert(offset() - stub_start_offset == NativeCallTrampolineStub::instruction_size,
         "stub_size should be NativeCallTrampolineStub::instruction_size");
  const address stub_start_addr = addr_at(stub_start_offset);
  assert(is_NativeCallTrampolineStub_at(stub_start_addr), "doesn't look like a trampoline");

  end_a_stub();
  return stub_start_addr;
}

void MacroAssembler::emit_static_call_stub() {
  NoCompressibleRegion ncr(this);
  // CompiledStaticCall::set_to_interpreted knows the exact layout of this stub:
  //   0: fence.i                           (4 bytes)
  //   4: movptr(xmethod, 0)                (24 bytes, 6 instructions)
  //  28: movptr_with_offset(t0, 0) + jalr  (24 bytes, 6 instructions)
  ifence();
  mov_metadata(xmethod, (Metadata*)NULL);

  // Jump to the entry point of the i2c stub.
  int32_t offset = 0;
  movptr_with_offset(t0, 0, offset);
  jalr(zr, t0, offset);
}

int MacroAssembler::static_call_stub_size() {
  // (1 or 2 for ifence) + 6 (mov_metadata) + 6 (movptr_with_offset + jalr) = 13 or 14 instructions
  return (NativeFenceI::instruction_size() +
          2 * NativeMovConstReg::movptr_instruction_size);
}

void MacroAssembler::ld(Register Rd, Label& L) {
  NoCompressibleRegion ncr(this);
  if (L.is_bound()) {
    int64_t distance = target(L) - pc();
    assert(is_offset_in_range(distance, 32), "distance out of 32-bit pc-relative range");
    auipc(Rd, (int32_t)distance + 0x800);
    int32_t offset = ((int32_t)distance << 20) >> 20;
    Assembler::ld(Rd, Rd, offset);
  } else {
    L.add_patch_at(code(), locator());
    auipc(Rd, 0);
    Assembler::ld(Rd, Rd, 0);
  }
}

void MacroAssembler::la(Register Rd, const Address& adr) {
  if (adr.getMode() == Address::literal) {
    NoCompressibleRegion ncr(this);
    InstructionMark im(this);
    code_section()->relocate(pc(), adr.rspec());
    movptr(Rd, (intptr_t)adr.target());
  } else {
    if (adr.is_simm12()) {
      addi(Rd, adr.base(), adr.offset());
    } else if (Rd == adr.base()) {
      assert_different_registers(Rd, t0);
      li(t0, adr.offset());
      add(Rd, adr.base(), t0);
    } else {
      li(Rd, adr.offset());
      add(Rd, adr.base(), Rd);
    }
  }
}

void MacroAssembler::la(Register Rd, const address addr) {
  int64_t offset = addr - pc();
  if (is_offset_in_range(offset, 32)) {
    auipc(Rd, (int32_t)offset + 0x800);
    addi(Rd, Rd, ((int64_t)offset << 52) >> 52);
  } else {
    movptr(Rd, (intptr_t)addr);
  }
}

void MacroAssembler::la(Register Rd, Label& L) {
  NoCompressibleRegion ncr(this);
  if (L.is_bound()) {
    int64_t distance = target(L) - pc();
    auipc(Rd, (int32_t)distance + 0x800);
    int32_t offset = ((int32_t)distance << 20) >> 20;
    addi(Rd, Rd, offset);
  } else {
    L.add_patch_at(code(), locator());
    auipc(Rd, 0);
    addi(Rd, Rd, 0);
  }
}

// -------------------------------------------------------------
// Branch and Jump with Labels
// -------------------------------------------------------------
void MacroAssembler::beq(Register rs1, Register rs2, Label& L, bool is_far) {
  if (is_far) {
    NoCompressibleRegion ncr(this);
    Label done;
    Assembler::bne(rs1, rs2, 8);
    j(L);
    bind(done);
    return;
  }
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::beq(rs1, rs2, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::beq(rs1, rs2, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::beq(rs1, rs2, 0);
    }
  }
}

void MacroAssembler::bne(Register rs1, Register rs2, Label& L, bool is_far) {
  if (is_far) {
    NoCompressibleRegion ncr(this);
    Label done;
    Assembler::beq(rs1, rs2, 8);
    j(L);
    bind(done);
    return;
  }
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::bne(rs1, rs2, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::bne(rs1, rs2, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::bne(rs1, rs2, 0);
    }
  }
}

void MacroAssembler::blt(Register rs1, Register rs2, Label& L, bool is_far) {
  if (is_far) {
    NoCompressibleRegion ncr(this);
    Label done;
    Assembler::bge(rs1, rs2, 8);
    j(L);
    bind(done);
    return;
  }
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::blt(rs1, rs2, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::blt(rs1, rs2, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::blt(rs1, rs2, 0);
    }
  }
}

void MacroAssembler::bge(Register rs1, Register rs2, Label& L, bool is_far) {
  if (is_far) {
    NoCompressibleRegion ncr(this);
    Label done;
    Assembler::blt(rs1, rs2, 8);
    j(L);
    bind(done);
    return;
  }
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::bge(rs1, rs2, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::bge(rs1, rs2, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::bge(rs1, rs2, 0);
    }
  }
}

void MacroAssembler::bltu(Register rs1, Register rs2, Label& L, bool is_far) {
  if (is_far) {
    NoCompressibleRegion ncr(this);
    Label done;
    Assembler::bgeu(rs1, rs2, 8);
    j(L);
    bind(done);
    return;
  }
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::bltu(rs1, rs2, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::bltu(rs1, rs2, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::bltu(rs1, rs2, 0);
    }
  }
}

void MacroAssembler::bgeu(Register rs1, Register rs2, Label& L, bool is_far) {
  if (is_far) {
    NoCompressibleRegion ncr(this);
    Label done;
    Assembler::bltu(rs1, rs2, 8);
    j(L);
    bind(done);
    return;
  }
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::bgeu(rs1, rs2, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::bgeu(rs1, rs2, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::bgeu(rs1, rs2, 0);
    }
  }
}

// Float compare branch instructions
#define INSN(NAME, FLOATCMP, BRANCH)                                                                                   \
  void MacroAssembler::float_##NAME(FloatRegister Rs1, FloatRegister Rs2, Label &l, bool is_far, bool is_unordered) {  \
    FLOATCMP##_s(t0, Rs1, Rs2);                                                                                        \
    BRANCH(t0, l, is_far);                                                                                             \
  }                                                                                                                    \
  void MacroAssembler::double_##NAME(FloatRegister Rs1, FloatRegister Rs2, Label &l, bool is_far, bool is_unordered) { \
    FLOATCMP##_d(t0, Rs1, Rs2);                                                                                        \
    BRANCH(t0, l, is_far);                                                                                             \
  }

  INSN(beq, feq, bnez);
  INSN(bne, feq, beqz);

#undef INSN

#define INSN(NAME, FLOATCMP1, FLOATCMP2)                                              \
  void MacroAssembler::float_##NAME(FloatRegister Rs1, FloatRegister Rs2, Label &l,   \
                                    bool is_far, bool is_unordered) {                 \
    if (is_unordered) {                                                               \
      FLOATCMP2##_s(t0, Rs2, Rs1);                                                    \
      beqz(t0, l, is_far);                                                            \
    } else {                                                                          \
      FLOATCMP1##_s(t0, Rs1, Rs2);                                                    \
      bnez(t0, l, is_far);                                                            \
    }                                                                                 \
  }                                                                                   \
  void MacroAssembler::double_##NAME(FloatRegister Rs1, FloatRegister Rs2, Label &l,  \
                                     bool is_far, bool is_unordered) {                \
    if (is_unordered) {                                                               \
      FLOATCMP2##_d(t0, Rs2, Rs1);                                                    \
      beqz(t0, l, is_far);                                                            \
    } else {                                                                          \
      FLOATCMP1##_d(t0, Rs1, Rs2);                                                    \
      bnez(t0, l, is_far);                                                            \
    }                                                                                 \
  }

  INSN(ble, fle, flt);
  INSN(blt, flt, fle);

#undef INSN

#define INSN(NAME, CMP)                                                              \
  void MacroAssembler::float_##NAME(FloatRegister Rs1, FloatRegister Rs2, Label &l,  \
                                    bool is_far, bool is_unordered) {                \
    float_##CMP(Rs2, Rs1, l, is_far, is_unordered);                                  \
  }                                                                                  \
  void MacroAssembler::double_##NAME(FloatRegister Rs1, FloatRegister Rs2, Label &l, \
                                     bool is_far, bool is_unordered) {               \
    double_##CMP(Rs2, Rs1, l, is_far, is_unordered);                                 \
  }

  INSN(bgt, blt);
  INSN(bge, ble);

#undef INSN

void MacroAssembler::j(Label& L) {
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::jal(zr, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::jal(zr, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::jal(zr, 0);
    }
  }
}

void MacroAssembler::jal(Register rd, Label& L) {
  if (L.is_bound() && L.loc_sect() == sect()) {
    int32_t offset = target(L) - pc();
    Assembler::jal(rd, offset);
  } else {
    NoCompressibleRegion ncr(this);
    if (L.is_bound()) {
      int32_t offset = target(L) - pc();
      Assembler::jal(rd, offset);
    } else {
      L.add_patch_at(code(), locator());
      Assembler::jal(rd, 0);
    }
  }
}

// -------------------------------------------------------------
// Instruction Patching and Target Extraction
// -------------------------------------------------------------
static int patch_offset_in_conditional_branch(address branch, int64_t offset) {
  assert(Assembler::is_simm13(offset) && (offset & 1) == 0, "branch offset out of range");
  Assembler::patch(branch, 31, 31, (offset >> 12) & 0x1);
  Assembler::patch(branch, 30, 25, (offset >> 5) & 0x3f);
  Assembler::patch(branch, 11, 8, (offset >> 1) & 0xf);
  Assembler::patch(branch, 7, 7, (offset >> 11) & 0x1);
  return NativeInstruction::instruction_size;
}

static int patch_offset_in_jal(address branch, int64_t offset) {
  assert(Assembler::is_simm21(offset) && (offset & 1) == 0, "jal offset out of range");
  Assembler::patch(branch, 31, 31, (offset >> 20) & 0x1);
  Assembler::patch(branch, 30, 21, (offset >> 1) & 0x3ff);
  Assembler::patch(branch, 20, 20, (offset >> 11) & 0x1);
  Assembler::patch(branch, 19, 12, (offset >> 12) & 0xff);
  return NativeInstruction::instruction_size;
}

static int patch_offset_in_pc_relative(address branch, int64_t offset) {
  assert(Assembler::is_offset_in_range(offset, 32), "pc-relative offset out of 32-bit range");
  const int32_t upper = (((int32_t)offset + 0x800) >> 12) & 0xfffff;
  const int32_t lower = offset & 0xfff;
  Assembler::patch(branch, 31, 12, upper);                            // auipc
  Assembler::patch(branch + NativeInstruction::instruction_size, 31, 20, lower); // addi/jalr/ld/lw/lwu/flw/fld
  return 2 * NativeInstruction::instruction_size;
}

static int patch_addr_in_movptr(address branch, address target) {
  int32_t lower = ((intptr_t)target << 35) >> 35;
  int64_t upper = ((intptr_t)target - lower) >> 29;
  Assembler::patch(branch + 0,  31, 12, upper & 0xfffff);                // lui
  Assembler::patch(branch + 4,  31, 20, (lower >> 17) & 0xfff);          // addi
  // branch + 8 is slli(rd, rd, 11)
  Assembler::patch(branch + 12, 31, 20, (lower >> 6) & 0x7ff);           // addi
  // branch + 16 is slli(rd, rd, 6)
  Assembler::patch(branch + 20, 31, 20, lower & 0x3f);                   // addi/jalr/ld
  return 6 * NativeInstruction::instruction_size;
}

static int patch_imm_in_li32(address branch, int32_t target) {
  int64_t imm32 = (int32_t)target;
  int64_t upper = imm32, lower = imm32;
  lower = (lower << 52) >> 52;
  upper -= lower;
  upper = (int32_t)upper;
  Assembler::patch(branch, 31, 12, (upper >> 12) & 0xfffff);          // lui
  Assembler::patch(branch + 4, 31, 20, lower & 0xfff);                // addiw
  return 2 * NativeInstruction::instruction_size;
}

static long get_offset_of_conditional_branch(address insn_addr) {
  long offset = 0;
  offset |= Assembler::sextract(((unsigned*)insn_addr)[0], 31, 31) << 12;
  offset |= Assembler::extract(((unsigned*)insn_addr)[0], 7, 7) << 11;
  offset |= Assembler::extract(((unsigned*)insn_addr)[0], 30, 25) << 5;
  offset |= Assembler::extract(((unsigned*)insn_addr)[0], 11, 8) << 1;
  return (offset << 51) >> 51;
}

static long get_offset_of_jal(address insn_addr) {
  assert(insn_addr != NULL, "sanity");
  long offset = 0;
  offset |= Assembler::sextract(((unsigned*)insn_addr)[0], 31, 31) << 20;
  offset |= Assembler::extract(((unsigned*)insn_addr)[0], 19, 12) << 12;
  offset |= Assembler::extract(((unsigned*)insn_addr)[0], 20, 20) << 11;
  offset |= Assembler::extract(((unsigned*)insn_addr)[0], 30, 21) << 1;
  return (offset << 43) >> 43;
}

static long get_offset_of_pc_relative(address insn_addr) {
  long offset = Assembler::sextract(((unsigned*)insn_addr)[0], 31, 12) << 12; // auipc
  offset += Assembler::sextract(((unsigned*)insn_addr)[1], 31, 20);           // addi/jalr/ld/lw/lwu/flw/fld
  return (offset << 32) >> 32;
}

static address get_target_of_movptr(address insn_addr) {
  intptr_t target_address = (((int64_t)Assembler::sextract(((unsigned*)insn_addr)[0], 31, 12)) & 0xfffff) << 29; // lui
  target_address += ((int64_t)Assembler::sextract(((unsigned*)insn_addr)[1], 31, 20)) << 17;                     // addi
  target_address += ((int64_t)Assembler::sextract(((unsigned*)insn_addr)[3], 31, 20)) << 6;                      // addi
  target_address += ((int64_t)Assembler::sextract(((unsigned*)insn_addr)[5], 31, 20));                           // addi/jalr/ld
  return (address)target_address;
}

static address get_target_of_li32(address insn_addr) {
  intptr_t target = (((int64_t)Assembler::sextract(((unsigned*)insn_addr)[0], 31, 12)) & 0xfffff) << 12; // lui
  target += ((int64_t)Assembler::sextract(((unsigned*)insn_addr)[1], 31, 20));                           // addiw
  return (address)target;
}

int MacroAssembler::pd_patch_instruction_size(address branch, address target) {
  assert(branch != NULL, "sanity");
  if (NativeInstruction::is_jal_at(branch)) {
    int64_t offset = target - branch;
    return patch_offset_in_jal(branch, offset);
  } else if (NativeInstruction::is_branch_at(branch)) {
    int64_t offset = target - branch;
    return patch_offset_in_conditional_branch(branch, offset);
  } else if (NativeInstruction::is_pc_relative_at(branch)) {
    int64_t offset = target - branch;
    return patch_offset_in_pc_relative(branch, offset);
  } else if (NativeInstruction::is_movptr_at(branch)) {
    return patch_addr_in_movptr(branch, target);
  } else if (NativeInstruction::is_li32_at(branch)) {
    int64_t imm = (int64_t)target;
    return patch_imm_in_li32(branch, (int32_t)imm);
  } else if (NativeInstruction::is_lwu_to_zr(branch)) {
    // Safepoint poll instruction (lwu zr, 0(reg)) has poll_type relocation; no-op on move.
    return NativeInstruction::instruction_size;
  } else {
    tty->print_cr("pd_patch_instruction_size: unknown instruction at " INTPTR_FORMAT " (0x%08x 0x%08x 0x%08x 0x%08x 0x%08x 0x%08x)",
                  p2i(branch),
                  ((uint32_t*)branch)[0], ((uint32_t*)branch)[1],
                  ((uint32_t*)branch)[2], ((uint32_t*)branch)[3],
                  ((uint32_t*)branch)[4], ((uint32_t*)branch)[5]);
    ShouldNotReachHere();
    return -1;
  }
}

address MacroAssembler::target_addr_for_insn(address insn_addr) {
  assert(insn_addr != NULL, "sanity");
  long offset = 0;
  if (NativeInstruction::is_jal_at(insn_addr)) {
    offset = get_offset_of_jal(insn_addr);
  } else if (NativeInstruction::is_branch_at(insn_addr)) {
    offset = get_offset_of_conditional_branch(insn_addr);
  } else if (NativeInstruction::is_pc_relative_at(insn_addr)) {
    offset = get_offset_of_pc_relative(insn_addr);
  } else if (NativeInstruction::is_movptr_at(insn_addr)) {
    return get_target_of_movptr(insn_addr);
  } else if (NativeInstruction::is_li32_at(insn_addr)) {
    return get_target_of_li32(insn_addr);
  } else if (NativeInstruction::is_lwu_to_zr(insn_addr)) {
    return (address)os::get_polling_page();
  } else {
    tty->print_cr("target_addr_for_insn: unknown instruction at " INTPTR_FORMAT " (0x%08x)",
                  p2i(insn_addr), *(uint32_t*)insn_addr);
    ShouldNotReachHere();
  }
  return address(((uintptr_t)insn_addr + offset));
}

int MacroAssembler::patch_oop(address insn_addr, address o) {
  // OOPs are either loaded with 6-instruction movptr (uncompressed) or 2-instruction li32 (compressed narrowOop)
  if (NativeInstruction::is_movptr_at(insn_addr)) {
    return patch_addr_in_movptr(insn_addr, o);
  } else if (NativeInstruction::is_li32_at(insn_addr)) {
    narrowOop n = oopDesc::encode_heap_oop((oop)o);
    return patch_imm_in_li32(insn_addr, (int32_t)n);
  } else {
    ShouldNotReachHere();
    return -1;
  }
}

void MacroAssembler::reinit_heapbase() {
  if (UseCompressedOops) {
    if (Universe::is_fully_initialized()) {
      li(xheapbase, (intptr_t)Universe::narrow_ptrs_base());
    } else {
      li(xheapbase, (intptr_t)Universe::narrow_ptrs_base_addr());
      ld(xheapbase, Address(xheapbase, 0));
    }
  }
}

void MacroAssembler::load_byte_map_base(Register dst) {
  BarrierSet* bs = Universe::heap()->barrier_set();
  assert(bs->is_a(BarrierSet::CardTableModRef), "wrong barrier set kind");
  CardTableModRefBS* ct = (CardTableModRefBS*)bs;
  assert(sizeof(*ct->byte_map_base) == sizeof(jbyte), "adjust this code");
  li(dst, (intptr_t)ct->byte_map_base);
}

void MacroAssembler::test_bit(Register Rd, Register Rs, uint32_t bit_pos) {
  assert(bit_pos < 64, "invalid bit range");
  if (UseZbs) {
    bexti(Rd, Rs, bit_pos);
    return;
  }
  int64_t imm = (int64_t)(1UL << bit_pos);
  if (is_simm12(imm)) {
    andi(Rd, Rs, imm);
  } else {
    srli(Rd, Rs, bit_pos);
    andi(Rd, Rd, 1);
  }
}

void MacroAssembler::safepoint_poll(Register tmp) {
  address poll_address = os::get_polling_page();
  li(tmp, (intptr_t)poll_address);
  lwu(zr, Address(tmp, 0));
}

void MacroAssembler::get_polling_page(Register dest, address page, relocInfo::relocType rtype) {
  li(dest, (intptr_t)page);
}

address MacroAssembler::read_polling_page(Register r, address page, relocInfo::relocType rtype) {
  get_polling_page(r, page, rtype);
  return read_polling_page(r, rtype);
}

address MacroAssembler::read_polling_page(Register r, relocInfo::relocType rtype) {
  return read_polling_page(r, 0, rtype);
}

address MacroAssembler::read_polling_page(Register r, int32_t offset, relocInfo::relocType rtype) {
  NoCompressibleRegion ncr(this);
  InstructionMark im(this);
  code_section()->relocate(inst_mark(), rtype);
  lwu(zr, Address(r, offset));
  return inst_mark();
}

void MacroAssembler::shift_left_add(Register Rd, Register Rs1, Register Rs2, int shamt) {
  shift_left_add(Rd, Rs1, Rs2, shamt, Rd);
}

void MacroAssembler::shift_left_add(Register Rd, Register Rs1, Register Rs2, int shamt, Register tmp) {
  assert_different_registers(Rs2, tmp);
  if (UseZba && (1 <= shamt && shamt <= 3)) {
    if (shamt == 1) {
      sh1add(Rd, Rs1, Rs2);
    } else if (shamt == 2) {
      sh2add(Rd, Rs1, Rs2);
    } else {
      sh3add(Rd, Rs1, Rs2);
    }
    return;
  }
  if (shamt != 0) {
    slli(tmp, Rs1, shamt);
    add(Rd, Rs2, tmp);
  } else {
    add(Rd, Rs1, Rs2);
  }
}

Address MacroAssembler::form_address(Register Rd, Register base, long byte_offset) {
  if (is_simm12(byte_offset)) {
    return Address(base, byte_offset);
  }
  mv(Rd, byte_offset);
  add(Rd, base, Rd);
  return Address(Rd, 0);
}

void MacroAssembler::membar(uint32_t order_constraint) {
  if (order_constraint == 0) return;
  address prev = pc() - NativeInstruction::instruction_size;
  address last = code()->last_insn();
  if (last != NULL && prev == last) {
    NativeMembar *bar = NativeMembar_at(prev);
    // We are merging two memory barrier instructions. On RISC-V we
    // can do this simply by ORing them together.
    bar->set_kind(bar->get_kind() | order_constraint);
    BLOCK_COMMENT("merged membar");
  } else {
    code()->set_last_insn(pc());
    uint32_t predecessor = 0;
    uint32_t successor = 0;
    membar_mask_to_pred_succ(order_constraint, predecessor, successor);
    fence(predecessor, successor);
  }
}

void MacroAssembler::zext(Register dst, Register src, int bits) {
  if (bits == 64) {
    if (dst != src) mv(dst, src);
    return;
  }
  switch (bits) {
    case 32:
      if (UseZba) {
        add_uw(dst, src, zr);
        return;
      }
      break;
    case 16:
      if (UseZbb) {
        zext_h(dst, src);
        return;
      }
      break;
    case 8:
      andi(dst, src, 0xff);
      return;
    default:
      break;
  }
  slli(dst, src, 64 - bits);
  srli(dst, dst, 64 - bits);
}

void MacroAssembler::sext(Register dst, Register src, int bits) {
  if (bits == 64) {
    if (dst != src) mv(dst, src);
    return;
  }
  switch (bits) {
    case 32:
      addiw(dst, src, 0);
      return;
    case 16:
      if (UseZbb) {
        sext_h(dst, src);
        return;
      }
      break;
    case 8:
      if (UseZbb) {
        sext_b(dst, src);
        return;
      }
      break;
    default:
      break;
  }
  slli(dst, src, 64 - bits);
  srai(dst, dst, 64 - bits);
}

void MacroAssembler::andn(Register Rd, Register Rs1, Register Rs2, Register tmp) {
  if (UseZbb) {
    Assembler::andn(Rd, Rs1, Rs2);
    return;
  }
  Register scratch = (Rd == Rs1) ? tmp : Rd;
  assert_different_registers(Rs1, scratch);
  notr(scratch, Rs2);
  andr(Rd, Rs1, scratch);
}

void MacroAssembler::orn(Register Rd, Register Rs1, Register Rs2, Register tmp) {
  if (UseZbb) {
    Assembler::orn(Rd, Rs1, Rs2);
    return;
  }
  Register scratch = (Rd == Rs1) ? tmp : Rd;
  assert_different_registers(Rs1, scratch);
  notr(scratch, Rs2);
  orr(Rd, Rs1, scratch);
}

void MacroAssembler::revbw(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  if (UseZbb) {
    rev8(Rd, Rs);
    srai(Rd, Rd, 32);
    return;
  }
  assert_different_registers(Rs, tmp1, tmp2);
  assert_different_registers(Rd, tmp1, tmp2);
  zext(tmp1, Rs, 8);
  slli(tmp1, tmp1, 8);
  for (int step = 8; step < 24; step += 8) {
    srli(tmp2, Rs, step);
    zext(tmp2, tmp2, 8);
    orr(tmp1, tmp1, tmp2);
    slli(tmp1, tmp1, 8);
  }
  srli(Rd, Rs, 24);
  zext(Rd, Rd, 8);
  orr(Rd, tmp1, Rd);
  sext(Rd, Rd, 32);
}

void MacroAssembler::revb(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  if (UseZbb) {
    rev8(Rd, Rs);
    return;
  }
  assert_different_registers(Rs, tmp1, tmp2);
  assert_different_registers(Rd, tmp1, tmp2);
  zext(tmp1, Rs, 8);
  slli(tmp1, tmp1, 8);
  for (int step = 8; step < 56; step += 8) {
    srli(tmp2, Rs, step);
    zext(tmp2, tmp2, 8);
    orr(tmp1, tmp1, tmp2);
    slli(tmp1, tmp1, 8);
  }
  srli(Rd, Rs, 56);
  orr(Rd, tmp1, Rd);
}

void MacroAssembler::rolw_imm(Register dst, Register src, uint32_t shift, Register tmp) {
  assert(shift < 32, "shift amount must be < 32");
  if (shift == 0) {
    if (dst != src) addiw(dst, src, 0);
    return;
  }
  if (UseZbb) {
    roriw(dst, src, 32 - shift);
    return;
  }
  assert_different_registers(dst, tmp);
  assert_different_registers(src, tmp);
  srliw(tmp, src, 32 - shift);
  slliw(dst, src, shift);
  orr(dst, dst, tmp);
}

void MacroAssembler::rorw_imm(Register dst, Register src, uint32_t shift, Register tmp) {
  assert(shift < 32, "shift amount must be < 32");
  if (shift == 0) {
    if (dst != src) addiw(dst, src, 0);
    return;
  }
  if (UseZbb) {
    roriw(dst, src, shift);
    return;
  }
  assert_different_registers(dst, tmp);
  assert_different_registers(src, tmp);
  slliw(tmp, src, 32 - shift);
  srliw(dst, src, shift);
  orr(dst, dst, tmp);
}

void MacroAssembler::ror_imm(Register dst, Register src, uint32_t shift, Register tmp) {
  assert(shift < 64, "shift amount must be < 64");
  if (shift == 0) {
    if (dst != src) mv(dst, src);
    return;
  }
  if (UseZbb) {
    rori(dst, src, shift);
    return;
  }
  assert_different_registers(dst, tmp);
  assert_different_registers(src, tmp);
  slli(tmp, src, 64 - shift);
  srli(dst, src, shift);
  orr(dst, dst, tmp);
}

void MacroAssembler::cast_primitive_type(BasicType type, Register Rt) {
  switch (type) {
    case T_BOOLEAN:
      c2bool(Rt);
      break;
    case T_CHAR:
      zext(Rt, Rt, 16);
      break;
    case T_BYTE:
      sext(Rt, Rt, 8);
      break;
    case T_SHORT:
      sext(Rt, Rt, 16);
      break;
    case T_INT:
      sext(Rt, Rt, 32);
      break;
    case T_LONG:
    case T_VOID:
    case T_FLOAT:
    case T_DOUBLE:
      break;
    default:
      ShouldNotReachHere();
  }
}

void MacroAssembler::encode_heap_oop(Register d, Register s) {
  if (Universe::narrow_oop_base() == NULL) {
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      srli(d, s, LogMinObjAlignmentInBytes);
    } else {
      if (d != s) mv(d, s);
    }
  } else if (UseZicond) {
    assert_different_registers(d, t0);
    assert_different_registers(s, t0);
    sub(t0, s, xheapbase);
    czero_eqz(d, t0, s);
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      srli(d, d, LogMinObjAlignmentInBytes);
    }
  } else {
    Label notNull;
    sub(d, s, xheapbase);
    bgez(d, notNull);
    mv(d, zr);
    bind(notNull);
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      srli(d, d, LogMinObjAlignmentInBytes);
    }
  }
}

void MacroAssembler::decode_heap_oop(Register d, Register s) {
  if (Universe::narrow_oop_base() == NULL) {
    if (Universe::narrow_oop_shift() != 0 || d != s) {
      assert(Universe::narrow_oop_shift() == 0 || LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      slli(d, s, Universe::narrow_oop_shift());
    }
  } else if (UseZicond) {
    assert_different_registers(d, t0);
    assert_different_registers(s, t0);
    assert(Universe::narrow_oop_shift() == 0 || LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
    shadd(t0, s, xheapbase, t0, Universe::narrow_oop_shift());
    czero_eqz(d, t0, s);
  } else {
    Label done;
    if (d != s) mv(d, s);
    beqz(s, done);
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      shadd(d, s, xheapbase, d, LogMinObjAlignmentInBytes);
    } else {
      add(d, xheapbase, s);
    }
    bind(done);
  }
}

void MacroAssembler::encode_heap_oop_not_null(Register d, Register s) {
  if (Universe::narrow_oop_base() != NULL) {
    sub(d, s, xheapbase);
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      srli(d, d, LogMinObjAlignmentInBytes);
    }
  } else {
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      srli(d, s, LogMinObjAlignmentInBytes);
    } else {
      if (d != s) mv(d, s);
    }
  }
}

void MacroAssembler::decode_heap_oop_not_null(Register d, Register s) {
  if (Universe::narrow_oop_base() != NULL) {
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      shift_left_add(d, s, xheapbase, LogMinObjAlignmentInBytes);
    } else {
      add(d, s, xheapbase);
    }
  } else {
    if (Universe::narrow_oop_shift() != 0) {
      assert(LogMinObjAlignmentInBytes == Universe::narrow_oop_shift(), "decode alg wrong");
      slli(d, s, LogMinObjAlignmentInBytes);
    } else {
      if (d != s) mv(d, s);
    }
  }
}

void MacroAssembler::load_heap_oop(Register dst, Address src) {
  if (UseCompressedOops) {
    lwu(dst, src);
    decode_heap_oop(dst);
  } else {
    ld(dst, src);
  }
}

void MacroAssembler::load_heap_oop_not_null(Register dst, Address src) {
  if (UseCompressedOops) {
    lwu(dst, src);
    decode_heap_oop_not_null(dst);
  } else {
    ld(dst, src);
  }
}

void MacroAssembler::store_heap_oop(Address dst, Register src) {
  if (UseCompressedOops) {
    encode_heap_oop(src);
    sw(src, dst);
  } else {
    sd(src, dst);
  }
}

void MacroAssembler::store_heap_oop_null(Address dst) {
  if (UseCompressedOops) {
    sw(zr, dst);
  } else {
    sd(zr, dst);
  }
}

void MacroAssembler::store_check(Register obj) {
  BarrierSet* bs = Universe::heap()->barrier_set();
  assert(bs->kind() == BarrierSet::CardTableModRef ||
         bs->kind() == BarrierSet::CardTableExtension, "wrong barrier set kind");
  srli(obj, obj, CardTableModRefBS::card_shift);
  load_byte_map_base(t1);
  add(t1, t1, obj);
  if (UseConcMarkSweepGC && CMSPrecleaningEnabled) {
    membar(StoreStore);
  }
  sb(zr, Address(t1, 0));
}

#if INCLUDE_ALL_GCS
// [JDK8u RISC-V Port Backport Note]
// In JDK 11+ (JEP 304), G1 barriers were moved to G1BarrierSetAssembler.
// In JDK 8u, they live directly in MacroAssembler (same as AArch64 port).
// Allocates t0 internally as scratch; callers must pass tmp != t0.
void MacroAssembler::g1_write_barrier_pre(Register obj,
                                          Register pre_val,
                                          Register thread,
                                          Register tmp,
                                          bool tosca_live,
                                          bool expand_call) {
  // If expand_call is true then we expand the call_VM_leaf macro
  // directly to skip generating the check by
  // InterpreterMacroAssembler::call_VM_leaf_base that checks _last_sp.
  assert(thread == xthread, "must be");

  Label done;
  Label runtime;

  assert_different_registers(obj, pre_val, tmp, t0);
  assert(pre_val != noreg && tmp != noreg, "expecting registers");

  Address in_progress(thread, in_bytes(JavaThread::satb_mark_queue_offset() +
                                       PtrQueue::byte_offset_of_active()));
  Address index(thread, in_bytes(JavaThread::satb_mark_queue_offset() +
                                 PtrQueue::byte_offset_of_index()));
  Address buffer(thread, in_bytes(JavaThread::satb_mark_queue_offset() +
                                  PtrQueue::byte_offset_of_buf()));

  // Is marking active?
  if (in_bytes(PtrQueue::byte_width_of_active()) == 4) {
    lwu(tmp, in_progress);
  } else {
    assert(in_bytes(PtrQueue::byte_width_of_active()) == 1, "Assumption");
    lbu(tmp, in_progress);
  }
  beqz(tmp, done);

  // Do we need to load the previous value?
  if (obj != noreg) {
    load_heap_oop(pre_val, Address(obj, 0));
  }
  // Is the previous value null?
  beqz(pre_val, done);

  // Can we store original value in the thread's SATB queue buffer?
  ld(tmp, index);
  beqz(tmp, runtime);
  subi(tmp, tmp, wordSize);
  sd(tmp, index);
  ld(t0, buffer);
  add(t0, t0, tmp);
  sd(pre_val, Address(t0, 0));
  j(done);

  bind(runtime);
  // Save live input values across C runtime leaf call (16-byte aligned via push_reg)
  RegSet saved = RegSet::of(pre_val);
  if (tosca_live) { saved += RegSet::of(x10); }
  if (obj != noreg) { saved += RegSet::of(obj); }

  push_reg(saved, sp);

  // Calling the runtime using the regular call_VM_leaf mechanism generates
  // code (generated by InterpreterMacroAssembler::call_VM_leaf_base)
  // that checks that the *(fp+frame::interpreter_frame_last_sp) == NULL.
  // If we are generating the pre-barrier without a full interpreter frame
  // (e.g. in the intrinsified Reference.get() routine) then fp might be
  // pointing to the caller frame and so this check will fail at runtime.
  // Expanding the call directly bypasses the generation of the check.
  if (expand_call) {
    assert(pre_val != c_rarg1, "smashed arg");
    mv(c_rarg1, thread);
    mv(c_rarg0, pre_val);
    MacroAssembler::call_VM_leaf_base(CAST_FROM_FN_PTR(address, SharedRuntime::g1_wb_pre), 2);
  } else {
    call_VM_leaf(CAST_FROM_FN_PTR(address, SharedRuntime::g1_wb_pre), pre_val, thread);
  }

  pop_reg(saved, sp);

  bind(done);
}

// G1GC post-write barrier for store of new_val at store_addr.
// Allocates t0 internally as scratch; callers must ensure store_addr, new_val, tmp, tmp2 != t0.
void MacroAssembler::g1_write_barrier_post(Register store_addr,
                                           Register new_val,
                                           Register thread,
                                           Register tmp,
                                           Register tmp2) {
  assert(thread == xthread, "must be");
  assert_different_registers(store_addr, new_val, thread, tmp, tmp2, t0);
  assert(store_addr != noreg && new_val != noreg && tmp != noreg &&
         tmp2 != noreg, "expecting a register");

  Label done;

  // Does store cross heap regions?
  xorr(tmp, store_addr, new_val);
  srli(tmp, tmp, HeapRegion::LogOfHRGrainBytes);
  beqz(tmp, done);

  // Crosses regions, storing NULL?
  beqz(new_val, done);

  // JEP 522: Unsynchronized unconditional card table check and mark.
  // clean_card_val() == -1 (< 0), dirty_card_val() == 0 (>= 0), g1_young_card_val() == 32 (>= 0).
  assert((int)CardTableModRefBS::clean_card_val() == -1, "must be -1");
  assert((int)CardTableModRefBS::dirty_card_val() == 0, "must be 0");
  assert((int)G1SATBCardTableModRefBS::g1_young_card_val() > 0, "must be > 0");

  const Register card_addr = tmp;
  srli(card_addr, store_addr, CardTableModRefBS::card_shift);

  load_byte_map_base(tmp2);
  add(card_addr, card_addr, tmp2);
  lb(tmp2, Address(card_addr, 0));
  bgez(tmp2, done);

  sb(zr, Address(card_addr, 0));

  bind(done);
}

#ifdef COMPILER2

// JEP 475: Saves and restores only the registers proven live at a C2 G1 pre-barrier
// slow-path stub across SharedRuntime::g1_wb_pre.
class SaveLiveRegisters {
private:
  MacroAssembler* const _masm;
  RegSet                _gp_regs;
  uint32_t              _fp_regs_bitset;
  uint32_t              _vp_regs_bitset;
  int                   _fp_count;
  int                   _fp_frame_bytes;

public:
  SaveLiveRegisters(MacroAssembler* masm, G1PreBarrierStubC2* stub)
    : _masm(masm),
      _gp_regs(),
      _fp_regs_bitset(0),
      _vp_regs_bitset(0),
      _fp_count(0),
      _fp_frame_bytes(0) {
    RegMask rm = stub->preserve_set();
    while (rm.is_NotEmpty()) {
      const OptoReg::Name opto_reg = rm.find_first_elem();
      rm.Remove(opto_reg);
      if (OptoReg::is_reg(opto_reg)) {
        const VMReg vm_reg = OptoReg::as_VMReg(opto_reg);
        if (vm_reg->is_Register()) {
          _gp_regs += RegSet::of(vm_reg->as_Register());
        } else if (vm_reg->is_FloatRegister()) {
          const VMReg fp_base = OptoReg::as_VMReg(OptoReg::Name(opto_reg & ~1));
          _fp_regs_bitset |= (1U << fp_base->as_FloatRegister()->encoding());
        } else if (vm_reg->is_VectorRegister()) {
          const VMReg vp_base = OptoReg::as_VMReg(OptoReg::Name(opto_reg & ~(VectorRegisterImpl::max_slots_per_register - 1)));
          _vp_regs_bitset |= (1U << vp_base->as_VectorRegister()->encoding());
        }
      }
    }

    // Remove RISC-V C-ABI callee-saved and fixed registers; keep ra if live.
    _gp_regs = _gp_regs - (RegSet::range(x18, x27) + RegSet::of(zr) + RegSet::range(x2, x5) + RegSet::range(x8, x9));

    // Only save C-ABI caller-saved FP registers: f0..f7, f10..f17, f28..f31.
    const uint32_t caller_saved_fp_mask = 0xF003FCFFU;
    _fp_regs_bitset &= caller_saved_fp_mask;

    if (_gp_regs.bits() != 0) {
      _masm->push_reg(_gp_regs, sp);
    }

    if (_fp_regs_bitset != 0) {
      for (int i = 0; i < 32; i++) {
        if ((_fp_regs_bitset & (1U << i)) != 0) {
          _fp_count++;
        }
      }
      _fp_frame_bytes = align_size_up(_fp_count * wordSize, 16);
      _masm->subi(sp, sp, _fp_frame_bytes);
      int slot = 0;
      for (int i = 0; i < 32; i++) {
        if ((_fp_regs_bitset & (1U << i)) != 0) {
          _masm->fsd(as_FloatRegister(i), Address(sp, (slot++) * wordSize));
        }
      }
    }

    if (_vp_regs_bitset != 0) {
      _masm->csrr(t0, CSR_VLENB);
      for (int i = 0; i < 32; i++) {
        if ((_vp_regs_bitset & (1U << i)) != 0) {
          _masm->sub(sp, sp, t0);
          _masm->vs1r_v(as_VectorRegister(i), sp);
        }
      }
    }
  }

  ~SaveLiveRegisters() {
    if (_vp_regs_bitset != 0) {
      _masm->csrr(t0, CSR_VLENB);
      for (int i = 31; i >= 0; i--) {
        if ((_vp_regs_bitset & (1U << i)) != 0) {
          _masm->vl1r_v(as_VectorRegister(i), sp);
          _masm->add(sp, sp, t0);
        }
      }
    }

    if (_fp_regs_bitset != 0) {
      int slot = 0;
      for (int i = 0; i < 32; i++) {
        if ((_fp_regs_bitset & (1U << i)) != 0) {
          _masm->fld(as_FloatRegister(i), Address(sp, (slot++) * wordSize));
        }
      }
      _masm->addi(sp, sp, _fp_frame_bytes);
    }

    if (_gp_regs.bits() != 0) {
      _masm->pop_reg(_gp_regs, sp);
    }
  }
};

void MacroAssembler::g1_write_barrier_pre_c2(Register obj,
                                             Register pre_val,
                                             Register thread,
                                             Register tmp1,
                                             Register tmp2,
                                             G1PreBarrierStubC2* stub) {
  assert(thread == xthread, "must be");
  assert_different_registers(obj, pre_val, tmp1, tmp2);
  assert(pre_val != noreg && tmp1 != noreg && tmp2 != noreg, "expecting a register");

  stub->initialize_registers(obj, pre_val, thread, tmp1, tmp2);

  Address in_progress(thread, in_bytes(JavaThread::satb_mark_queue_offset() +
                                       PtrQueue::byte_offset_of_active()));
  if (in_bytes(PtrQueue::byte_width_of_active()) == 4) {
    lwu(tmp1, in_progress);
  } else {
    assert(in_bytes(PtrQueue::byte_width_of_active()) == 1, "Assumption");
    lbu(tmp1, in_progress);
  }
  // Jump out-of-line to nmethod tail stub only when concurrent marking is active.
  bnez(tmp1, *stub->entry(), /* is_far */ true);

  bind(*stub->continuation());
}

void MacroAssembler::generate_c2_pre_barrier_stub(G1PreBarrierStubC2* stub) {
  Label runtime;
  Register obj     = stub->obj();
  Register pre_val = stub->pre_val();
  Register thread  = stub->thread();
  Register tmp1    = stub->tmp1();
  Register tmp2    = stub->tmp2();

  Address index(thread, in_bytes(JavaThread::satb_mark_queue_offset() +
                                 PtrQueue::byte_offset_of_index()));
  Address buffer(thread, in_bytes(JavaThread::satb_mark_queue_offset() +
                                  PtrQueue::byte_offset_of_buf()));

  bind(*stub->entry());

  if (obj != noreg) {
    load_heap_oop(pre_val, Address(obj, 0));
  }
  beqz(pre_val, *stub->continuation(), /* is_far */ true);

  ld(tmp1, index);
  beqz(tmp1, runtime);
  subi(tmp1, tmp1, wordSize);
  sd(tmp1, index);
  ld(tmp2, buffer);
  add(tmp2, tmp2, tmp1);
  sd(pre_val, Address(tmp2, 0));
  j(*stub->continuation());

  bind(runtime);
  {
    SaveLiveRegisters save_registers(this, stub);
    if (c_rarg0 != pre_val) {
      mv(c_rarg0, pre_val);
    }
    mv(c_rarg1, xthread);
    call(CAST_FROM_FN_PTR(address, SharedRuntime::g1_wb_pre));
  }
  j(*stub->continuation());
}

void MacroAssembler::g1_write_barrier_post_c2(Register store_addr,
                                              Register new_val,
                                              Register thread,
                                              Register tmp1,
                                              Register tmp2,
                                              bool new_val_may_be_null) {
  assert(thread == xthread, "must be");
  assert_different_registers(store_addr, new_val, thread, tmp1, tmp2, t0);
  assert(store_addr != noreg && new_val != noreg && tmp1 != noreg &&
         tmp2 != noreg, "expecting a register");

  Label done;

  // Does store cross heap regions?
  xorr(tmp1, store_addr, new_val);
  srli(tmp1, tmp1, HeapRegion::LogOfHRGrainBytes);
  beqz(tmp1, done);

  // Crosses regions, storing NULL? (Elided when G1C2BarrierPostNotNull is proven!)
  if (new_val_may_be_null) {
    beqz(new_val, done);
  }

  // JEP 522 + JEP 475: Unsynchronized fast card check and dirtying.
  assert((int)CardTableModRefBS::clean_card_val() == -1, "must be -1");
  assert((int)CardTableModRefBS::dirty_card_val() == 0, "must be 0");
  assert((int)G1SATBCardTableModRefBS::g1_young_card_val() > 0, "must be > 0");

  const Register card_addr = tmp1;
  srli(card_addr, store_addr, CardTableModRefBS::card_shift);
  load_byte_map_base(tmp2);
  add(card_addr, card_addr, tmp2);
  lb(tmp2, Address(card_addr, 0));
  bgez(tmp2, done);

  sb(zr, Address(card_addr, 0));

  bind(done);
}

#endif // COMPILER2
#endif

// -------------------------------------------------------------
// Java Frame Anchor
// -------------------------------------------------------------
void MacroAssembler::set_last_Java_frame(Register last_java_sp,
                                         Register last_java_fp,
                                         address  last_java_pc,
                                         Register tmp) {
  if (last_java_pc != NULL) {
    la(tmp, last_java_pc);
    sd(tmp, Address(xthread, JavaThread::last_Java_pc_offset()));
  }
  if (last_java_fp->is_valid()) {
    sd(last_java_fp, Address(xthread, JavaThread::last_Java_fp_offset()));
  }
  if (last_java_sp->is_valid()) {
    sd(last_java_sp, Address(xthread, JavaThread::last_Java_sp_offset()));
  }
}

void MacroAssembler::set_last_Java_frame(Register last_java_sp,
                                         Register last_java_fp,
                                         Label& L,
                                         Register tmp) {
  la(tmp, L);
  sd(tmp, Address(xthread, JavaThread::last_Java_pc_offset()));
  if (last_java_fp->is_valid()) {
    sd(last_java_fp, Address(xthread, JavaThread::last_Java_fp_offset()));
  }
  if (last_java_sp->is_valid()) {
    sd(last_java_sp, Address(xthread, JavaThread::last_Java_sp_offset()));
  }
}

void MacroAssembler::reset_last_Java_frame(bool clear_fp) {
  sd(zr, Address(xthread, JavaThread::last_Java_sp_offset()));
  sd(zr, Address(xthread, JavaThread::last_Java_pc_offset()));
  if (clear_fp) {
    sd(zr, Address(xthread, JavaThread::last_Java_fp_offset()));
  }
}

// -------------------------------------------------------------
// Runtime Calls (call_VM)
// -------------------------------------------------------------
void MacroAssembler::call_VM_leaf_base(address entry_point,
                                       int number_of_arguments,
                                       Label *retaddr) {
  // Push t0 and xmethod (x31/t6) to sp.
  // In RISC-V psABI, t6 and t0 are caller-saved and will be clobbered by C/C++ VM calls.
  // Pushing 2 registers (16 bytes) also maintains 16-byte stack alignment.
  subi(sp, sp, 2 * wordSize);
  sd(t0, Address(sp, 0));
  sd(xmethod, Address(sp, wordSize));

  call(entry_point);

  if (retaddr != NULL) {
    bind(*retaddr);
  }

  ld(t0, Address(sp, 0));
  ld(xmethod, Address(sp, wordSize));
  addi(sp, sp, 2 * wordSize);
}

void MacroAssembler::call_VM_leaf(address entry_point, int number_of_arguments) {
  call_VM_leaf_base(entry_point, number_of_arguments);
}

void MacroAssembler::call_VM_leaf(address entry_point, Register arg_1) {
  mv(c_rarg0, arg_1);
  call_VM_leaf_base(entry_point, 1);
}

void MacroAssembler::call_VM_leaf(address entry_point, Register arg_1, Register arg_2) {
  mv(c_rarg0, arg_1);
  mv(c_rarg1, arg_2);
  call_VM_leaf_base(entry_point, 2);
}

void MacroAssembler::call_VM_leaf(address entry_point, Register arg_1, Register arg_2, Register arg_3) {
  mv(c_rarg0, arg_1);
  mv(c_rarg1, arg_2);
  mv(c_rarg2, arg_3);
  call_VM_leaf_base(entry_point, 3);
}

void MacroAssembler::call_VM_base(Register oop_result,
                                  Register java_thread,
                                  Register last_java_sp,
                                  address  entry_point,
                                  int      number_of_arguments,
                                  bool     check_exceptions) {
  if (!java_thread->is_valid()) {
    java_thread = xthread;
  }
  if (!last_java_sp->is_valid()) {
    last_java_sp = esp;
  }

  assert(number_of_arguments >= 0, "cannot have negative number of arguments");
  assert(java_thread == xthread, "unexpected register");
  assert(java_thread != oop_result, "cannot use the same register for java_thread & oop_result");
  assert(java_thread != last_java_sp, "cannot use the same register for java_thread & last_java_sp");

  // push java thread (becomes first argument of C function)
  mv(c_rarg0, java_thread);

  // set last Java frame before call
  assert(last_java_sp != fp, "can't use fp");

  Label l;
  set_last_Java_frame(last_java_sp, fp, l, t0);

  // call VM entry point
  call_VM_leaf_base(entry_point, number_of_arguments, &l);

  // reset last Java frame
  reset_last_Java_frame(true);

  check_and_handle_popframe(java_thread);
  check_and_handle_earlyret(java_thread);

  if (check_exceptions) {
    ld(t0, Address(java_thread, in_bytes(Thread::pending_exception_offset())));
    Label ok;
    beqz(t0, ok);
    far_jump(RuntimeAddress(StubRoutines::forward_exception_entry()));
    bind(ok);
  }

  if (oop_result->is_valid()) {
    get_vm_result(oop_result, java_thread);
  }
}

void MacroAssembler::call_VM(Register oop_result, address entry_point, bool check_exceptions) {
  call_VM(oop_result, noreg, entry_point, 0, check_exceptions);
}

void MacroAssembler::call_VM(Register oop_result, address entry_point, Register arg_1, bool check_exceptions) {
  mv(c_rarg1, arg_1);
  call_VM(oop_result, noreg, entry_point, 1, check_exceptions);
}

void MacroAssembler::call_VM(Register oop_result, address entry_point, Register arg_1, Register arg_2, bool check_exceptions) {
  assert(arg_1 != c_rarg2, "smashed arg");
  mv(c_rarg2, arg_2);
  mv(c_rarg1, arg_1);
  call_VM(oop_result, noreg, entry_point, 2, check_exceptions);
}

void MacroAssembler::call_VM(Register oop_result, address entry_point, Register arg_1, Register arg_2, Register arg_3, bool check_exceptions) {
  assert(arg_1 != c_rarg3 && arg_2 != c_rarg3, "smashed arg");
  mv(c_rarg3, arg_3);
  assert(arg_1 != c_rarg2, "smashed arg");
  mv(c_rarg2, arg_2);
  mv(c_rarg1, arg_1);
  call_VM(oop_result, noreg, entry_point, 3, check_exceptions);
}

void MacroAssembler::call_VM(Register oop_result, Register last_java_sp, address entry_point, int number_of_arguments, bool check_exceptions) {
  call_VM_base(oop_result, xthread, last_java_sp, entry_point, number_of_arguments, check_exceptions);
}

void MacroAssembler::call_VM(Register oop_result, Register last_java_sp, address entry_point, Register arg_1, bool check_exceptions) {
  mv(c_rarg1, arg_1);
  call_VM(oop_result, last_java_sp, entry_point, 1, check_exceptions);
}

void MacroAssembler::call_VM(Register oop_result, Register last_java_sp, address entry_point, Register arg_1, Register arg_2, bool check_exceptions) {
  assert(arg_1 != c_rarg2, "smashed arg");
  mv(c_rarg2, arg_2);
  mv(c_rarg1, arg_1);
  call_VM(oop_result, last_java_sp, entry_point, 2, check_exceptions);
}

void MacroAssembler::call_VM(Register oop_result, Register last_java_sp, address entry_point, Register arg_1, Register arg_2, Register arg_3, bool check_exceptions) {
  assert(arg_1 != c_rarg3 && arg_2 != c_rarg3, "smashed arg");
  mv(c_rarg3, arg_3);
  assert(arg_1 != c_rarg2, "smashed arg");
  mv(c_rarg2, arg_2);
  mv(c_rarg1, arg_1);
  call_VM(oop_result, last_java_sp, entry_point, 3, check_exceptions);
}

void MacroAssembler::get_vm_result(Register oop_result, Register java_thread) {
  ld(oop_result, Address(java_thread, JavaThread::vm_result_offset()));
  sd(zr, Address(java_thread, JavaThread::vm_result_offset()));
  verify_oop(oop_result, "broken oop in call_VM_base");
}

void MacroAssembler::get_vm_result_2(Register metadata_result, Register java_thread) {
  ld(metadata_result, Address(java_thread, JavaThread::vm_result_2_offset()));
  sd(zr, Address(java_thread, JavaThread::vm_result_2_offset()));
}

void MacroAssembler::load_sized_value(Register dst, Address src, size_t size_in_bytes, bool is_signed) {
  switch (size_in_bytes) {
    case 1:  is_signed ? lb(dst, src) : lbu(dst, src); break;
    case 2:  is_signed ? lh(dst, src) : lhu(dst, src); break;
    case 4:  is_signed ? lw(dst, src) : lwu(dst, src); break;
    case 8:  ld(dst, src); break;
    default: ShouldNotReachHere();
  }
}

// -------------------------------------------------------------
// Null Checks
// -------------------------------------------------------------
void MacroAssembler::null_check(Register reg, int offset) {
  if (needs_explicit_null_check(offset)) {
    // provoke OS NULL exception if reg = NULL by
    // accessing M[reg] w/o changing any registers
    // NOTE: this is plenty to provoke a segv
    ld(zr, Address(reg, 0));
  } else {
    // nothing to do, (later) access of M[reg + offset]
    // will provoke OS NULL exception if reg = NULL
  }
}

bool MacroAssembler::uses_implicit_null_check(void* address) {
  return (uintptr_t)address < (uintptr_t)os::vm_page_size();
}

// -------------------------------------------------------------
// Klass Encoding/Decoding and Loading/Storing
// -------------------------------------------------------------
void MacroAssembler::encode_klass_not_null(Register r) {
  encode_klass_not_null(r, r);
}

void MacroAssembler::encode_klass_not_null(Register dst, Register src, Register tmp) {
  if (Universe::narrow_klass_base() == NULL) {
    if (Universe::narrow_klass_shift() != 0) {
      assert(LogKlassAlignmentInBytes == Universe::narrow_klass_shift(), "decode alg wrong");
      srli(dst, src, LogKlassAlignmentInBytes);
    } else {
      if (dst != src) mv(dst, src);
    }
    return;
  }

  Register rbase = dst;
  if (dst == src) rbase = (src == tmp) ? (tmp == t0 ? t1 : t0) : tmp;
  assert_different_registers(src, rbase);
  li(rbase, (intptr_t)Universe::narrow_klass_base());
  sub(dst, src, rbase);
  if (Universe::narrow_klass_shift() != 0) {
    assert(LogKlassAlignmentInBytes == Universe::narrow_klass_shift(), "decode alg wrong");
    srli(dst, dst, LogKlassAlignmentInBytes);
  }
}

void MacroAssembler::decode_klass_not_null(Register r) {
  decode_klass_not_null(r, r);
}

void MacroAssembler::decode_klass_not_null(Register dst, Register src, Register tmp) {
  if (Universe::narrow_klass_base() != NULL) {
    if (dst != src && Universe::narrow_klass_shift() == 0) {
      li(dst, (intptr_t)Universe::narrow_klass_base());
      add(dst, src, dst);
      return;
    }
    Register rbase = (dst == tmp) ? (tmp == t0 ? t1 : t0) : tmp;
    assert_different_registers(dst, rbase);
    if (Universe::narrow_klass_shift() != 0) {
      assert(LogKlassAlignmentInBytes == Universe::narrow_klass_shift(), "decode alg wrong");
      slli(dst, src, LogKlassAlignmentInBytes);
    } else if (dst != src) {
      mv(dst, src);
    }
    li(rbase, (intptr_t)Universe::narrow_klass_base());
    add(dst, dst, rbase);
  } else {
    if (Universe::narrow_klass_shift() != 0) {
      assert(LogKlassAlignmentInBytes == Universe::narrow_klass_shift(), "decode alg wrong");
      slli(dst, src, LogKlassAlignmentInBytes);
    } else {
      if (dst != src) mv(dst, src);
    }
  }
}

void MacroAssembler::load_klass(Register dst, Register src) {
  if (UseCompressedClassPointers) {
    lwu(dst, Address(src, oopDesc::klass_offset_in_bytes()));
    decode_klass_not_null(dst);
  } else {
    ld(dst, Address(src, oopDesc::klass_offset_in_bytes()));
  }
}

void MacroAssembler::store_klass(Register dst, Register src) {
  if (UseCompressedClassPointers) {
    encode_klass_not_null(src);
    sw(src, Address(dst, oopDesc::klass_offset_in_bytes()));
  } else {
    sd(src, Address(dst, oopDesc::klass_offset_in_bytes()));
  }
}

void MacroAssembler::store_klass_gap(Register dst, Register src) {
  if (UseCompressedClassPointers) {
    sw(src, Address(dst, oopDesc::klass_gap_offset_in_bytes()));
  }
}

void MacroAssembler::load_prototype_header(Register dst, Register src) {
  load_klass(dst, src);
  ld(dst, Address(dst, Klass::prototype_header_offset()));
}

void MacroAssembler::cmp_klass(Register oop, Register trial_klass, Register tmp, Label &L) {
  if (UseCompressedClassPointers) {
    lwu(tmp, Address(oop, oopDesc::klass_offset_in_bytes()));
    if (Universe::narrow_klass_base() == NULL) {
      if (Universe::narrow_klass_shift() != 0) {
        slli(tmp, tmp, Universe::narrow_klass_shift());
      }
      beq(trial_klass, tmp, L);
      return;
    }
    decode_klass_not_null(tmp);
  } else {
    ld(tmp, Address(oop, oopDesc::klass_offset_in_bytes()));
  }
  beq(trial_klass, tmp, L);
}

// -------------------------------------------------------------
// Atomic CAS & Biased Locking (JDK 8u Architecture + RISC-V LR/SC)
// -------------------------------------------------------------
// Compare-and-exchange pointer: compares [addr] with oldv; if equal, stores newv
// and branches to succeed. If not equal, updates oldv with the loaded value from
// [addr] and branches to *fail (or falls through if fail == NULL).
void MacroAssembler::cmpxchgptr(Register oldv, Register newv, Register addr, Register tmp,
                                Label &succeed, Label *fail) {
  assert_different_registers(oldv, newv, addr, tmp);
  Label retry_load, nope;
  bind(retry_load);
  lr_d(tmp, addr, true /* aq */, true /* rl */);
  bne(tmp, oldv, nope);
  sc_d(tmp, newv, addr, false /* aq */, true /* rl */);
  beqz(tmp, succeed);
  j(retry_load);

  bind(nope);
  membar(AnyAny);
  mv(oldv, tmp);
  if (fail != NULL) {
    j(*fail);
  }
}

void MacroAssembler::cmpxchg_obj_header(Register oldv, Register newv, Register obj, Register tmp,
                                        Label &succeed, Label *fail) {
  assert(oopDesc::mark_offset_in_bytes() == 0, "assumption");
  cmpxchgptr(oldv, newv, obj, tmp, succeed, fail);
}

// Biased locking was removed in JDK 15+ (JEP 374) and is absent in JDK 19 RISC-V,
// but is enabled by default in JDK 8u (with BiasedLockingStartupDelay=4000ms).
// Ported from JDK 8u AArch64 (macroAssembler_aarch64.cpp:402-576) using RISC-V instructions.
int MacroAssembler::biased_locking_enter(Register lock_reg,
                                         Register obj_reg,
                                         Register swap_reg,
                                         Register tmp_reg,
                                         bool swap_reg_contains_mark,
                                         Label& done,
                                         Label* slow_case,
                                         BiasedLockingCounters* counters) {
  assert(UseBiasedLocking, "why call this otherwise?");
  assert_different_registers(lock_reg, obj_reg, swap_reg, tmp_reg, t0, t1, noreg);
  assert(markOopDesc::age_shift == markOopDesc::lock_bits + markOopDesc::biased_lock_bits,
         "biased locking makes assumptions about bit layout");

  Address mark_addr(obj_reg, oopDesc::mark_offset_in_bytes());

  Label cas_label;
  int null_check_offset = -1;
  if (!swap_reg_contains_mark) {
    null_check_offset = offset();
    ld(swap_reg, mark_addr);
  }
  andi(tmp_reg, swap_reg, markOopDesc::biased_lock_mask_in_place);
  subi(tmp_reg, tmp_reg, markOopDesc::biased_lock_pattern);
  bnez(tmp_reg, cas_label);

  // The bias pattern is present in the object's header. Need to check
  // whether the bias owner and the epoch are both still current.
  load_prototype_header(tmp_reg, obj_reg);
  orr(tmp_reg, tmp_reg, xthread);
  xorr(tmp_reg, swap_reg, tmp_reg);
  andi(tmp_reg, tmp_reg, ~((int) markOopDesc::age_mask_in_place));
  beqz(tmp_reg, done);

  Label try_revoke_bias;
  Label try_rebias;

  // If the low three bits in the xor result aren't clear, that means
  // the prototype header is no longer biased and we have to revoke
  // the bias on this object.
  andi(t0, tmp_reg, markOopDesc::biased_lock_mask_in_place);
  bnez(t0, try_revoke_bias);

  // Biasing is still enabled for this data type. See whether the
  // epoch of the current bias is still valid. If not, attempt to
  // rebias the object toward the current thread.
  andi(t0, tmp_reg, markOopDesc::epoch_mask_in_place);
  bnez(t0, try_rebias);

  // The epoch of the current bias is still valid but the owner is anonymous (0)
  // or another thread. Construct presumed unbiased header and CAS to acquire bias.
  {
    Label here;
    mv(t0, markOopDesc::biased_lock_mask_in_place |
           markOopDesc::age_mask_in_place |
           markOopDesc::epoch_mask_in_place);
    andr(swap_reg, swap_reg, t0);
    orr(tmp_reg, swap_reg, xthread);
    cmpxchg_obj_header(swap_reg, tmp_reg, obj_reg, t0, here, slow_case);
    bind(here);
  }
  j(done);

  bind(try_rebias);
  {
    Label here;
    load_prototype_header(tmp_reg, obj_reg);
    orr(tmp_reg, xthread, tmp_reg);
    cmpxchg_obj_header(swap_reg, tmp_reg, obj_reg, t0, here, slow_case);
    bind(here);
  }
  j(done);

  bind(try_revoke_bias);
  {
    Label here, nope;
    load_prototype_header(tmp_reg, obj_reg);
    cmpxchg_obj_header(swap_reg, tmp_reg, obj_reg, t0, here, &nope);
    bind(here);
    bind(nope);
  }

  bind(cas_label);
  return null_check_offset;
}

void MacroAssembler::biased_locking_exit(Register obj_reg, Register temp_reg, Label& done) {
  assert(UseBiasedLocking, "why call this otherwise?");

  // Check for biased locking unlock case, which is a no-op.
  ld(temp_reg, Address(obj_reg, oopDesc::mark_offset_in_bytes()));
  andi(temp_reg, temp_reg, markOopDesc::biased_lock_mask_in_place);
  subi(temp_reg, temp_reg, markOopDesc::biased_lock_pattern);
  beqz(temp_reg, done);
}

// -------------------------------------------------------------
// Subtype Checking
// -------------------------------------------------------------
void MacroAssembler::check_klass_subtype(Register sub_klass,
                                         Register super_klass,
                                         Register temp_reg,
                                         Label& L_success) {
  Label L_failure;
  check_klass_subtype_fast_path(sub_klass, super_klass, temp_reg, &L_success, &L_failure, NULL);
  check_klass_subtype_slow_path(sub_klass, super_klass, temp_reg, noreg, &L_success, NULL);
  bind(L_failure);
}

void MacroAssembler::check_klass_subtype_fast_path(Register sub_klass,
                                                   Register super_klass,
                                                   Register temp_reg,
                                                   Label* L_success,
                                                   Label* L_failure,
                                                   Label* L_slow_path,
                                                   Register super_check_offset) {
  assert_different_registers(sub_klass, super_klass, temp_reg);
  bool must_load_sco = (super_check_offset == noreg);
  if (must_load_sco) {
    assert(temp_reg != noreg, "supply either a temp or a register offset");
  } else {
    assert_different_registers(sub_klass, super_klass, super_check_offset);
  }

  Label L_fallthrough;
  int label_nulls = 0;
  if (L_success == NULL)   { L_success   = &L_fallthrough; label_nulls++; }
  if (L_failure == NULL)   { L_failure   = &L_fallthrough; label_nulls++; }
  if (L_slow_path == NULL) { L_slow_path = &L_fallthrough; label_nulls++; }
  assert(label_nulls <= 1, "at most one NULL in batch");

  int sc_offset  = in_bytes(Klass::secondary_super_cache_offset());
  int sco_offset = in_bytes(Klass::super_check_offset_offset());
  Address super_check_offset_addr(super_klass, sco_offset);

  // 1. If the pointers are equal, we are done (e.g., String[] elements).
  beq(sub_klass, super_klass, *L_success);

  // 2. Check the supertype display:
  if (must_load_sco) {
    lwu(temp_reg, super_check_offset_addr);
    super_check_offset = temp_reg;
  }
  add(t0, sub_klass, super_check_offset);
  ld(t0, Address(t0, 0)); // load displayed supertype

  beq(super_klass, t0, *L_success);
  mv(t1, sc_offset);
  if (L_failure == &L_fallthrough) {
    beq(super_check_offset, t1, *L_slow_path);
  } else {
    bne(super_check_offset, t1, *L_failure, /* is_far */ true);
    if (L_slow_path != &L_fallthrough) {
      j(*L_slow_path);
    }
  }

  bind(L_fallthrough);
}

void MacroAssembler::repne_scan(Register addr, Register value, Register count,
                                Register tmp) {
  Label Lloop, Lexit;
  beqz(count, Lexit);
  bind(Lloop);
  ld(tmp, Address(addr, 0));
  beq(value, tmp, Lexit);
  addi(addr, addr, wordSize);
  subi(count, count, 1);
  bnez(count, Lloop);
  bind(Lexit);
}

void MacroAssembler::check_klass_subtype_slow_path(Register sub_klass,
                                                   Register super_klass,
                                                   Register tmp1_reg,
                                                   Register tmp2_reg,
                                                   Label* L_success,
                                                   Label* L_failure) {
  assert_different_registers(sub_klass, super_klass, tmp1_reg);
  if (tmp2_reg != noreg) {
    assert_different_registers(sub_klass, super_klass, tmp1_reg, tmp2_reg, t0);
  }
#define IS_A_TEMP(reg) ((reg) == tmp1_reg || (reg) == tmp2_reg)

  Label L_fallthrough;
  int label_nulls = 0;
  if (L_success == NULL) { L_success = &L_fallthrough; label_nulls++; }
  if (L_failure == NULL) { L_failure = &L_fallthrough; label_nulls++; }
  assert(label_nulls <= 1, "at most one NULL in the batch");

  int ss_offset = in_bytes(Klass::secondary_supers_offset());
  int sc_offset = in_bytes(Klass::secondary_super_cache_offset());
  Address secondary_supers_addr(sub_klass, ss_offset);
  Address super_cache_addr(sub_klass, sc_offset);

  assert(sub_klass != x10, "killed reg");
  assert(sub_klass != x12, "killed reg");

  RegSet pushed_registers;
  if (!IS_A_TEMP(x12)) {
    pushed_registers += x12;
  }
  if (!IS_A_TEMP(x15)) {
    pushed_registers += x15;
  }
  if (super_klass != x10 && !IS_A_TEMP(x10)) {
    pushed_registers += x10;
  }

  push_reg(pushed_registers, sp);

  // Get super_klass value into x10 (even if it was in x15 or x12)
  mv(x10, super_klass);

#ifndef PRODUCT
  mv(t1, (address)&SharedRuntime::_partial_subtype_ctr);
  ld(t0, Address(t1, 0));
  addi(t0, t0, 1);
  sd(t0, Address(t1, 0));
#endif // PRODUCT

  // Consult the secondary-super array.
  ld(x15, secondary_supers_addr);
  lwu(x12, Address(x15, Array<Klass*>::length_offset_in_bytes()));
  addi(x15, x15, Array<Klass*>::base_offset_in_bytes());

  // Set t0 to an obvious invalid value, falling through by default
  li(t0, -1);
  repne_scan(x15, x10, x12, t0);

  // pop will restore x10, so keep its value in t1
  mv(t1, x10);

  pop_reg(pushed_registers, sp);

  bne(t1, t0, *L_failure);

  // Success. Cache the super we found and proceed.
  sd(super_klass, super_cache_addr);

  if (L_success != &L_fallthrough) {
    j(*L_success);
  }

#undef IS_A_TEMP

  bind(L_fallthrough);
}

void MacroAssembler::check_klass_subtype_slow_path_linear(Register sub_klass,
                                                          Register super_klass,
                                                          Register tmp1_reg,
                                                          Register tmp2_reg,
                                                          Label* L_success,
                                                          Label* L_failure) {
  check_klass_subtype_slow_path(sub_klass, super_klass, tmp1_reg, tmp2_reg, L_success, L_failure);
}

Address MacroAssembler::add_memory_helper(const Address dst) {
  switch (dst.getMode()) {
    case Address::base_plus_offset:
      return form_address(t1, dst.base(), dst.offset());
    default:
      la(t1, dst);
      return Address(t1, 0);
  }
}

void MacroAssembler::add_memory_int64(const Address dst, int64_t imm) {
  Address adr = add_memory_helper(dst);
  assert_different_registers(adr.base(), t0);
  ld(t0, adr);
  addi(t0, t0, imm);
  sd(t0, adr);
}

void MacroAssembler::add_memory_int32(const Address dst, int32_t imm) {
  Address adr = add_memory_helper(dst);
  assert_different_registers(adr.base(), t0);
  lwu(t0, adr);
  addiw(t0, t0, imm);
  sw(t0, adr);
}

// -------------------------------------------------------------
// Method Lookup
// -------------------------------------------------------------
void MacroAssembler::lookup_virtual_method(Register recv_klass,
                                           RegisterOrConstant vtable_index,
                                           Register method_result) {
  const int base = InstanceKlass::vtable_start_offset() * wordSize;
  assert(vtableEntry::size() * wordSize == 8, "adjust the scaling in the code below");
  int vtable_offset_in_bytes = base + vtableEntry::method_offset_in_bytes();

  if (vtable_index.is_register()) {
    shift_left_add(method_result, vtable_index.as_register(), recv_klass, LogBytesPerWord);
    ld(method_result, Address(method_result, vtable_offset_in_bytes));
  } else {
    vtable_offset_in_bytes += vtable_index.as_constant() * wordSize;
    if (is_simm12(vtable_offset_in_bytes)) {
      ld(method_result, Address(recv_klass, vtable_offset_in_bytes));
    } else {
      movptr(method_result, vtable_offset_in_bytes);
      add(method_result, recv_klass, method_result);
      ld(method_result, Address(method_result, 0));
    }
  }
}

void MacroAssembler::lookup_interface_method(Register recv_klass,
                                             Register intf_klass,
                                             RegisterOrConstant itable_index,
                                             Register method_result,
                                             Register scan_temp,
                                             Label& L_no_such_interface,
                                             bool return_method) {
  assert_different_registers(recv_klass, intf_klass, scan_temp);
  assert_different_registers(method_result, intf_klass, scan_temp);

  int vtable_base = InstanceKlass::vtable_start_offset() * wordSize;
  int itentry_off = itableMethodEntry::method_offset_in_bytes();
  int scan_step   = itableOffsetEntry::size() * wordSize;

  lwu(scan_temp, Address(recv_klass, InstanceKlass::vtable_length_offset() * wordSize));
  slli(scan_temp, scan_temp, 3);
  add(scan_temp, scan_temp, recv_klass);
  addi(scan_temp, scan_temp, vtable_base);
  round_to(scan_temp, BytesPerLong);

  if (return_method) {
    if (itable_index.is_register()) {
      slli(t0, itable_index.as_register(), 3);
      add(recv_klass, recv_klass, t0);
      if (itentry_off) {
        addi(recv_klass, recv_klass, itentry_off);
      }
    } else {
      int offset = itable_index.as_constant() * wordSize + itentry_off;
      if (is_simm12(offset)) {
        addi(recv_klass, recv_klass, offset);
      } else {
        li(t0, offset);
        add(recv_klass, recv_klass, t0);
      }
    }
  }

  Label search, found_method;
  bind(search);
  ld(method_result, Address(scan_temp, itableOffsetEntry::interface_offset_in_bytes()));
  beq(intf_klass, method_result, found_method);
  beqz(method_result, L_no_such_interface);
  addi(scan_temp, scan_temp, scan_step);
  j(search);

  bind(found_method);
  if (return_method) {
    lwu(scan_temp, Address(scan_temp, itableOffsetEntry::offset_offset_in_bytes()));
    add(scan_temp, recv_klass, scan_temp);
    ld(method_result, Address(scan_temp, 0));
  }
}

// -------------------------------------------------------------
// Allocation & Zeroing Helpers
// -------------------------------------------------------------
void MacroAssembler::tlab_allocate(Register obj,
                                   Register var_size_in_bytes,
                                   int con_size_in_bytes,
                                   Register t1,
                                   Register t2,
                                   Label& slow_case,
                                   bool is_far) {
  assert_different_registers(obj, t2);
  assert_different_registers(obj, var_size_in_bytes);
  Register end = t2;

  ld(obj, Address(xthread, JavaThread::tlab_top_offset()));
  if (var_size_in_bytes == noreg) {
    la(end, Address(obj, con_size_in_bytes));
  } else {
    add(end, obj, var_size_in_bytes);
  }
  ld(t0, Address(xthread, JavaThread::tlab_end_offset()));
  bgtu(end, t0, slow_case, is_far);

  // update the tlab top pointer
  sd(end, Address(xthread, JavaThread::tlab_top_offset()));

  if (var_size_in_bytes == end) {
    sub(var_size_in_bytes, var_size_in_bytes, obj);
  }
}

// Defines obj, preserves var_size_in_bytes
void MacroAssembler::eden_allocate(Register obj,
                                   Register var_size_in_bytes,
                                   int con_size_in_bytes,
                                   Register tmp1,
                                   Label& slow_case,
                                   bool is_far) {
  assert_different_registers(obj, var_size_in_bytes, tmp1);
  if (CMSIncrementalMode || !Universe::heap()->supports_inline_contig_alloc()) {
    j(slow_case);
  } else {
    Register end = tmp1;
    Label retry;
    bind(retry);

    // Get the current end of the heap
    ExternalAddress address_end((address) Universe::heap()->end_addr());
    {
      NoCompressibleRegion ncr(this);
      int32_t offset = 0;
      la_patchable(t1, address_end, offset);
      Assembler::ld(t1, t1, offset);
    }

    // Get the current top of the heap
    ExternalAddress address_top((address) Universe::heap()->top_addr());
    {
      NoCompressibleRegion ncr(this);
      int32_t offset = 0;
      la_patchable(t0, address_top, offset);
      addi(t0, t0, offset);
      lr_d(obj, t0, true /* aq */, true /* rl */);
    }

    // Adjust it by the size of our new object
    if (var_size_in_bytes == noreg) {
      la(end, Address(obj, con_size_in_bytes));
    } else {
      add(end, obj, var_size_in_bytes);
    }

    // if end < obj then we wrapped around high memory
    bltu(end, obj, slow_case, is_far);

    bgtu(end, t1, slow_case, is_far);

    // If heap_top hasn't been changed by some other thread, update it.
    sc_d(t1, end, t0, false /* aq */, true /* rl */);
    bnez(t1, retry);

    incr_allocated_bytes(xthread, var_size_in_bytes, con_size_in_bytes, tmp1);
  }
}

void MacroAssembler::incr_allocated_bytes(Register thread,
                                          Register var_size_in_bytes,
                                          int con_size_in_bytes,
                                          Register t1) {
  if (!thread->is_valid()) {
    thread = xthread;
  }
  assert(t1->is_valid(), "need temp reg");

  ld(t1, Address(thread, in_bytes(JavaThread::allocated_bytes_offset())));
  if (var_size_in_bytes->is_valid()) {
    add(t1, t1, var_size_in_bytes);
  } else {
    la(t1, Address(t1, con_size_in_bytes));
  }
  sd(t1, Address(thread, in_bytes(JavaThread::allocated_bytes_offset())));
}

// Zero words; len is in bytes
// Destroys all registers except addr
// len must be a nonzero multiple of wordSize
void MacroAssembler::zero_memory(Register addr, Register len, Register tmp) {
  assert_different_registers(addr, len, tmp, t0, t1);

#ifdef ASSERT
  {
    Label L;
    andi(t0, len, BytesPerWord - 1);
    beqz(t0, L);
    stop("len is not a multiple of BytesPerWord");
    bind(L);
  }
#endif // ASSERT

  Label loop;
  Label entry;

  const int unroll = 8;   // Number of sd(zr) instructions we'll unroll

  srli(len, len, LogBytesPerWord);
  andi(t0, len, unroll - 1);  // t0 = cnt % unroll
  sub(len, len, t0);          // cnt -= unroll
  // tmp always points to the end of the region we're about to zero
  shadd(tmp, t0, addr, t1, LogBytesPerWord);
  {
    NoCompressibleRegion ncr(this);
    la(t1, entry);
    slli(t0, t0, 2);
    sub(t1, t1, t0);
    jr(t1);
    bind(loop);
    subi(len, len, unroll);
    for (int i = -unroll; i < 0; i++) {
      Assembler::sd(zr, tmp, i * wordSize);
    }
    bind(entry);
  }
  addi(tmp, tmp, unroll * wordSize);
  bnez(len, loop);
}

#define SmallArraySize (18 * BytesPerLong)

// base:  Address of a buffer to be zeroed, 8 bytes aligned.
// cnt:   Immediate count in HeapWords.
void MacroAssembler::zero_words(Register base, uint64_t cnt) {
  assert_different_registers(base, t0, t1);

  if (cnt <= SmallArraySize / BytesPerLong) {
    for (int i = 0; i < (int)cnt; i++) {
      sd(zr, Address(base, i * wordSize));
    }
  } else if (UseZicboz && cnt >= (uint64_t)(2 * (CacheLineSize / wordSize))) {
    // clearArray_imm_reg only kills base and cr; never touch x29 here.
    Label aligned, align_loop, cbo_loop, tail_loop, done;
    int block_bytes = (int)CacheLineSize;
    int block_words = block_bytes / wordSize;

    li(t1, (int64_t)cnt);
    andi(t0, base, block_bytes - 1);
    beqz(t0, aligned);

    neg(t0, t0);
    andi(t0, t0, block_bytes - 1);
    srli(t0, t0, LogBytesPerWord);

    sub(t1, t1, t0);
    bind(align_loop);
    sd(zr, Address(base, 0));
    addi(base, base, wordSize);
    addi(t0, t0, -1);
    bnez(t0, align_loop);

    bind(aligned);
    li(t0, block_words);
    sub(t1, t1, t0);
    bind(cbo_loop);
    cbo_zero(base);
    if (block_bytes <= 1024) {
      addi(base, base, block_bytes);
    } else {
      addi(base, base, block_bytes / 2);
      addi(base, base, block_bytes / 2);
    }
    sub(t1, t1, t0);
    bgez(t1, cbo_loop);
    add(t1, t1, t0);

    beqz(t1, done);
    bind(tail_loop);
    sd(zr, Address(base, 0));
    addi(base, base, wordSize);
    addi(t1, t1, -1);
    bnez(t1, tail_loop);

    bind(done);
  } else {
    const int unroll = 8; // Number of sd(zr, adr) instructions we'll unroll
    int remainder = cnt % unroll;
    for (int i = 0; i < remainder; i++) {
      sd(zr, Address(base, i * wordSize));
    }

    Label loop;
    Register cnt_reg = t0;
    Register loop_base = t1;
    cnt = cnt - remainder;
    li(cnt_reg, cnt);
    la(loop_base, Address(base, remainder * wordSize));
    bind(loop);
    subi(cnt_reg, cnt_reg, unroll);
    for (int i = 0; i < unroll; i++) {
      Assembler::sd(zr, loop_base, i * wordSize);
    }
    addi(loop_base, loop_base, unroll * wordSize);
    bnez(cnt_reg, loop);
  }
}

// base:   Address of a buffer to be filled, 8 bytes aligned.
// cnt:    Count in 8-byte unit.
// value:  Value to be filled with.
// base will point to the end of the buffer after filling.
void MacroAssembler::fill_words(Register base, Register cnt, Register value) {
  assert_different_registers(base, cnt, value, t0, t1);

  Label fini, entry, loop;
  const int unroll = 8; // Number of sd instructions we'll unroll

  beqz(cnt, fini);

  andi(t0, cnt, unroll - 1);
  sub(cnt, cnt, t0);
  shadd(base, t0, base, t1, 3);
  {
    NoCompressibleRegion ncr(this);
    la(t1, entry);
    slli(t0, t0, 2);
    sub(t1, t1, t0);
    jr(t1);

    bind(loop);
    addi(base, base, unroll * 8);
    for (int i = -unroll; i < 0; i++) {
      Assembler::sd(value, base, i * 8);
    }
    bind(entry);
  }
  subi(cnt, cnt, unroll);
  bgez(cnt, loop);

  bind(fini);
}

// -------------------------------------------------------------
// Comparisons
// -------------------------------------------------------------
void MacroAssembler::cmp_x2i(Register dst, Register src1, Register src2,
                             Register tmp, bool is_signed) {
  if (src1 == src2) {
    mv(dst, zr);
    return;
  }
  Label done;
  Register left = src1;
  Register right = src2;
  if (dst == src1) {
    assert_different_registers(dst, src2, tmp);
    mv(tmp, src1);
    left = tmp;
  } else if (dst == src2) {
    assert_different_registers(dst, src1, tmp);
    mv(tmp, src2);
    right = tmp;
  }

  // installs 1 if gt else 0
  if (is_signed) {
    slt(dst, right, left);
  } else {
    sltu(dst, right, left);
  }
  bnez(dst, done);
  if (is_signed) {
    slt(dst, left, right);
  } else {
    sltu(dst, left, right);
  }
  // dst = -1 if lt; else if eq , dst = 0
  neg(dst, dst);
  bind(done);
}

void MacroAssembler::cmp_l2i(Register dst, Register src1, Register src2, Register tmp) {
  cmp_x2i(dst, src1, src2, tmp);
}

void MacroAssembler::float_compare(Register result, FloatRegister Rs1,
                                   FloatRegister Rs2, int unordered_result) {
  Label Ldone;
  if (unordered_result < 0) {
    flt_s(result, Rs2, Rs1);
    bgtz(result, Ldone);
    feq_s(result, Rs1, Rs2);
    subi(result, result, 1);
    bind(Ldone);
  } else {
    flt_s(result, Rs1, Rs2);
    bgtz(result, Ldone);
    feq_s(result, Rs1, Rs2);
    subi(result, result, 1);
    bind(Ldone);
    neg(result, result);
  }
}

void MacroAssembler::double_compare(Register result, FloatRegister Rs1,
                                    FloatRegister Rs2, int unordered_result) {
  Label Ldone;
  if (unordered_result < 0) {
    flt_d(result, Rs2, Rs1);
    bgtz(result, Ldone);
    feq_d(result, Rs1, Rs2);
    subi(result, result, 1);
    bind(Ldone);
  } else {
    flt_d(result, Rs1, Rs2);
    bgtz(result, Ldone);
    feq_d(result, Rs1, Rs2);
    subi(result, result, 1);
    bind(Ldone);
    neg(result, result);
  }
}

// -------------------------------------------------------------
// Extensions and Conversions
// -------------------------------------------------------------
void MacroAssembler::narrow_subword_type(Register reg, BasicType bt) {
  switch (bt) {
    case T_SHORT:
      sext(reg, reg, 16);
      break;
    case T_CHAR:
      zext(reg, reg, 16);
      break;
    case T_BYTE:
      sext(reg, reg, 8);
      break;
    case T_BOOLEAN:
      andi(reg, reg, 1);
      break;
    default:
      ShouldNotReachHere();
  }
}

#define FCVT_SAFE(FLOATCVT, FLOATSIG)                                                     \
void MacroAssembler::FLOATCVT##_safe(Register dst, FloatRegister src, Register tmp) {     \
  Label done;                                                                             \
  assert_different_registers(dst, tmp);                                                   \
  fclass_##FLOATSIG(tmp, src);                                                            \
  mv(dst, zr);                                                                            \
  andi(tmp, tmp, 0x300); /* 0x300 = quiet NaN | signalling NaN */                         \
  bnez(tmp, done);                                                                        \
  FLOATCVT(dst, src);                                                                     \
  bind(done);                                                                             \
}

FCVT_SAFE(fcvt_w_s, s);
FCVT_SAFE(fcvt_l_s, s);
FCVT_SAFE(fcvt_w_d, d);
FCVT_SAFE(fcvt_l_d, d);

#undef FCVT_SAFE

void MacroAssembler::add(Register Rd, Register Rn, int64_t increment, Register tmp) {
  if (is_simm12(increment)) {
    addi(Rd, Rn, increment);
  } else {
    assert_different_registers(Rn, tmp);
    li(tmp, increment);
    add(Rd, Rn, tmp);
  }
}

void MacroAssembler::addw(Register Rd, Register Rn, int64_t increment, Register tmp) {
  if (is_simm12(increment)) {
    addiw(Rd, Rn, increment);
  } else {
    assert_different_registers(Rn, tmp);
    li(tmp, increment);
    addw(Rd, Rn, tmp);
  }
}

void MacroAssembler::sub(Register Rd, Register Rn, int64_t decrement, Register tmp) {
  int64_t val = -decrement;
  if (is_simm12(val)) {
    addi(Rd, Rn, val);
  } else {
    assert_different_registers(Rn, tmp);
    li(tmp, decrement);
    sub(Rd, Rn, tmp);
  }
}

void MacroAssembler::subw(Register Rd, Register Rn, int64_t decrement, Register tmp) {
  int64_t val = -decrement;
  if (-2048 <= val && val <= 2047) {
    addiw(Rd, Rn, val);
  } else {
    assert_different_registers(Rn, tmp);
    li(tmp, decrement);
    subw(Rd, Rn, tmp);
  }
}

void MacroAssembler::andi(Register Rd, Register Rn, int64_t imm, Register tmp) {
  if (is_simm12(imm)) {
    Assembler::andi(Rd, Rn, imm);
  } else {
    assert_different_registers(Rn, tmp);
    li(tmp, imm);
    andr(Rd, Rn, tmp);
  }
}

void MacroAssembler::orptr(Address adr, RegisterOrConstant src, Register tmp1, Register tmp2) {
  ld(tmp1, adr);
  if (src.is_register()) {
    orr(tmp1, tmp1, src.as_register());
  } else {
    if (is_simm12(src.as_constant())) {
      ori(tmp1, tmp1, src.as_constant());
    } else {
      assert_different_registers(tmp1, tmp2);
      li(tmp2, src.as_constant());
      orr(tmp1, tmp1, tmp2);
    }
  }
  sd(tmp1, adr);
}

int MacroAssembler::corrected_idivl(Register result, Register rs1, Register rs2, bool want_remainder) {
  int idivl_offset = offset();
  if (!want_remainder) {
    divw(result, rs1, rs2);
  } else {
    remw(result, rs1, rs2);
  }
  return idivl_offset;
}

int MacroAssembler::corrected_idivq(Register result, Register rs1, Register rs2, bool want_remainder) {
  int idivq_offset = offset();
  if (!want_remainder) {
    div(result, rs1, rs2);
  } else {
    rem(result, rs1, rs2);
  }
  return idivq_offset;
}

void MacroAssembler::load_reserved(Register addr, enum operand_size size, Assembler::Aqrl acquire) {
  bool aq = (acquire & Assembler::aq) != 0;
  bool rl = (acquire & Assembler::rl) != 0;
  switch (size) {
    case int64:
      lr_d(t0, addr, aq, rl);
      break;
    case int32:
      lr_w(t0, addr, aq, rl);
      break;
    case uint32:
      lr_w(t0, addr, aq, rl);
      zero_extend(t0, t0, 32);
      break;
    default:
      ShouldNotReachHere();
  }
}

void MacroAssembler::store_conditional(Register addr, Register new_val, enum operand_size size, Assembler::Aqrl release) {
  bool aq = (release & Assembler::aq) != 0;
  bool rl = (release & Assembler::rl) != 0;
  switch (size) {
    case int64:
      sc_d(t0, new_val, addr, aq, rl);
      break;
    case int32:
    case uint32:
      sc_w(t0, new_val, addr, aq, rl);
      break;
    default:
      ShouldNotReachHere();
  }
}

void MacroAssembler::cmpxchg(Register addr, Register expected,
                             Register new_val,
                             enum operand_size size,
                             Assembler::Aqrl acquire, Assembler::Aqrl release,
                             Register result, bool result_as_bool) {
  assert(size != int8 && size != int16, "unsupported operand size");

  Label retry_load, done, ne_done;
  bind(retry_load);
  load_reserved(addr, size, acquire);
  bne(t0, expected, ne_done);
  store_conditional(addr, new_val, size, release);
  bnez(t0, retry_load);

  if (result_as_bool) {
    li(result, 1);
  } else {
    mv(result, expected);
  }
  j(done);

  bind(ne_done);
  if (result_as_bool) {
    mv(result, zr);
  } else {
    mv(result, t0);
  }

  bind(done);
}

#define ATOMIC_OP(NAME, AOP, AQ, RL)                                                        \
void MacroAssembler::atomic_##NAME(Register prev, RegisterOrConstant incr, Register addr) { \
  prev = prev->is_valid() ? prev : zr;                                                      \
  if (incr.is_register()) {                                                                 \
    AOP(prev, incr.as_register(), addr, AQ, RL);                                            \
  } else {                                                                                  \
    mv(t0, incr.as_constant());                                                             \
    AOP(prev, t0, addr, AQ, RL);                                                            \
  }                                                                                         \
}

ATOMIC_OP(add,    amoadd_d, false, false)
ATOMIC_OP(addw,   amoadd_w, false, false)
ATOMIC_OP(addal,  amoadd_d, true,  true)
ATOMIC_OP(addalw, amoadd_w, true,  true)

#undef ATOMIC_OP

#define ATOMIC_XCHG(OP, AOP, AQ, RL)                                                 \
void MacroAssembler::atomic_##OP(Register prev, Register newv, Register addr) {      \
  prev = prev->is_valid() ? prev : zr;                                               \
  AOP(prev, newv, addr, AQ, RL);                                                     \
}

ATOMIC_XCHG(xchg,    amoswap_d, false, false)
ATOMIC_XCHG(xchgw,   amoswap_w, false, false)
ATOMIC_XCHG(xchgal,  amoswap_d, true,  true)
ATOMIC_XCHG(xchgalw, amoswap_w, true,  true)

#undef ATOMIC_XCHG

void MacroAssembler::atomic_xchgwu(Register prev, Register newv, Register addr) {
  atomic_xchgw(prev, newv, addr);
  zero_extend(prev, prev, 32);
}

void MacroAssembler::atomic_xchgalwu(Register prev, Register newv, Register addr) {
  atomic_xchgalw(prev, newv, addr);
  zero_extend(prev, prev, 32);
}

#ifndef PRODUCT
void MacroAssembler::verify_oop(Register reg, const char* s) {
}

void MacroAssembler::verify_oop_addr(Address addr, const char* s) {
}
#endif

#ifdef ASSERT
bool AbstractAssembler::pd_check_instruction_mark() {
  return false;
}
#endif

void MacroAssembler::mov_metadata(Register dst, Metadata* obj) {
  int oop_index;
  if (obj == NULL) {
    oop_index = oop_recorder()->allocate_metadata_index(obj);
  } else {
    oop_index = oop_recorder()->find_index(obj);
  }
  RelocationHolder rspec = metadata_Relocation::spec(oop_index);
  mv(dst, Address((address)obj, rspec));
}

void MacroAssembler::movoop(Register dst, jobject obj, bool immediate) {
  int oop_index;
  if (obj == NULL) {
    oop_index = oop_recorder()->allocate_oop_index(obj);
  } else {
    oop_index = oop_recorder()->find_index(obj);
  }
  RelocationHolder rspec = oop_Relocation::spec(oop_index);
  if (!immediate) {
    address dummy = address(uintptr_t(pc()) & -wordSize); // A nearby aligned address
    ld_constant(dst, Address(dummy, rspec));
  } else {
    mv(dst, Address((address)obj, rspec));
  }
}

// Move a narrow oop into a register (2-instruction patchable li32: lui + addiw, followed by zext_w)
void MacroAssembler::set_narrow_oop(Register dst, jobject obj) {
  assert(UseCompressedOops, "should only be used for compressed oops");
  assert(oop_recorder() != NULL, "this assembler needs an OopRecorder");
  NoCompressibleRegion ncr(this);

  int oop_index;
  if (obj == NULL) {
    oop_index = oop_recorder()->allocate_oop_index(obj);
  } else {
    oop_index = oop_recorder()->find_index(obj);
  }
  RelocationHolder rspec = oop_Relocation::spec(oop_index);

  InstructionMark im(this);
  code_section()->relocate(pc(), rspec);
  if (obj == NULL) {
    li32(dst, 0);
  } else {
    li32(dst, (int32_t)oopDesc::encode_heap_oop(JNIHandles::resolve(obj)));
  }
  zext_w(dst, dst);
}

// Move a narrow klass pointer into a register (2-instruction patchable li32: lui + addiw, followed by zext_w)
void MacroAssembler::set_narrow_klass(Register dst, Klass* k) {
  assert(UseCompressedClassPointers, "should only be used for compressed header");
  assert(oop_recorder() != NULL, "this assembler needs an OopRecorder");
  NoCompressibleRegion ncr(this);

  int metadata_index = oop_recorder()->find_index(k);
  RelocationHolder rspec = metadata_Relocation::spec(metadata_index);
  narrowOop encoded_k = Klass::encode_klass(k);

  InstructionMark im(this);
  code_section()->relocate(pc(), rspec);
  li32(dst, (int32_t)encoded_k);
  zext_w(dst, dst);
}

Address MacroAssembler::argument_address(RegisterOrConstant arg_slot,
                                         int extra_slot_offset) {
  // cf. TemplateTable::prepare_invoke(), if (load_receiver).
  int stackElementSize = Interpreter::stackElementSize;
  int offset = Interpreter::expr_offset_in_bytes(extra_slot_offset+0);
#ifdef ASSERT
  int offset1 = Interpreter::expr_offset_in_bytes(extra_slot_offset+1);
  assert(offset1 - offset == stackElementSize, "correct arithmetic");
#endif
  if (arg_slot.is_constant()) {
    return Address(esp, arg_slot.as_constant() * stackElementSize + offset);
  } else {
    assert_different_registers(t0, arg_slot.as_register());
    shadd(t0, arg_slot.as_register(), esp, t0, exact_log2(stackElementSize));
    return Address(t0, offset);
  }
}

void MacroAssembler::debug64(char* msg, address bcp, Method* m, intptr_t dispatched_bc) {
  ResourceMark rm;
  ttyLocker ttyl;
  int bc = -1;
  if (bcp != NULL) {
    bc = (unsigned char)*bcp;
  }
  tty->print_cr("### MacroAssembler::stop: %s", msg ? msg : "unknown");
  tty->print_cr("    dispatched_bc = " INTPTR_FORMAT " (%s)",
                dispatched_bc,
                (dispatched_bc >= 0 && dispatched_bc < Bytecodes::number_of_codes) ? Bytecodes::name((Bytecodes::Code)dispatched_bc) : "unknown");
  tty->print_cr("    bcp = " INTPTR_FORMAT " (*bcp = %d %s)",
                p2i(bcp), bc,
                (bc >= 0 && bc < Bytecodes::number_of_codes) ? Bytecodes::name((Bytecodes::Code)bc) : "unknown");
  if (bcp != NULL) {
    tty->print("    bytes around bcp [-8..+15]: ");
    for (int i = -8; i < 16; i++) {
      tty->print("%02x ", (unsigned char)bcp[i]);
    }
    tty->cr();
  }
  if (m != NULL && Metaspace::contains(m)) {
    tty->print_cr("    method = %s", m->name_and_sig_as_C_string());
    tty->print_cr("    code_base = " INTPTR_FORMAT ", code_size = %d, bci = %d",
                  p2i(m->code_base()), m->code_size(), (int)(bcp - m->code_base()));
  }
  fatal(err_msg("MacroAssembler::stop: %s", msg ? msg : "unknown"));
}

void MacroAssembler::stop(const char* msg) {
  mv(c_rarg3, t0);
  movptr(c_rarg0, (intptr_t)msg);
  mv(c_rarg1, xbcp);
  mv(c_rarg2, xmethod);
  movptr(t0, CAST_FROM_FN_PTR(intptr_t, MacroAssembler::debug64));
  jalr(t0);
  ebreak();
}

// -------------------------------------------------------------
// Byte Reversal, Rotate, and C2 Primitives
// -------------------------------------------------------------
void MacroAssembler::revb_h_h(Register Rd, Register Rs, Register tmp) {
  assert_different_registers(Rs, tmp);
  assert_different_registers(Rd, tmp);
  srli(tmp, Rs, 8);
  andi(tmp, tmp, 0xFF);
  slli(Rd, Rs, 56);
  srai(Rd, Rd, 48); // sign-extend
  orr(Rd, Rd, tmp);
}

void MacroAssembler::revb_h_h_u(Register Rd, Register Rs, Register tmp) {
  assert_different_registers(Rs, tmp);
  assert_different_registers(Rd, tmp);
  srli(tmp, Rs, 8);
  andi(tmp, tmp, 0xFF);
  andi(Rd, Rs, 0xFF);
  slli(Rd, Rd, 8);
  orr(Rd, Rd, tmp);
}

void MacroAssembler::revb_h_w_u(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  assert_different_registers(Rs, tmp1, tmp2);
  assert_different_registers(Rd, tmp1, tmp2);
  srli(tmp2, Rs, 16);
  revb_h_h_u(tmp2, tmp2, tmp1);
  revb_h_h_u(Rd, Rs, tmp1);
  slli(tmp2, tmp2, 16);
  orr(Rd, Rd, tmp2);
}

void MacroAssembler::revb_w_w(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  assert_different_registers(Rs, tmp1, tmp2);
  assert_different_registers(Rd, tmp1, tmp2);
  revb_h_w_u(Rd, Rs, tmp1, tmp2);
  slli(tmp2, Rd, 48);
  srai(tmp2, tmp2, 32); // sign-extend
  srli(Rd, Rd, 16);
  orr(Rd, Rd, tmp2);
}

void MacroAssembler::revb_h_helper(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  assert_different_registers(Rs, tmp1, tmp2);
  assert_different_registers(Rd, tmp1);
  srli(tmp1, Rs, 48);
  andi(tmp2, tmp1, 0xFF);
  slli(tmp2, tmp2, 8);
  srli(tmp1, tmp1, 8);
  orr(tmp1, tmp1, tmp2);
  slli(Rd, Rs, 16);
  orr(Rd, Rd, tmp1);
}

void MacroAssembler::revb_h(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  assert_different_registers(Rs, tmp1, tmp2);
  assert_different_registers(Rd, tmp1, tmp2);
  revb_h_helper(Rd, Rs, tmp1, tmp2);
  for (int i = 0; i < 3; ++i) {
    revb_h_helper(Rd, Rd, tmp1, tmp2);
  }
}

void MacroAssembler::revb_w(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  assert_different_registers(Rs, tmp1, tmp2);
  assert_different_registers(Rd, tmp1, tmp2);
  revb(Rd, Rs, tmp1, tmp2);
  ror_imm(Rd, Rd, 32);
}

const int MacroAssembler::zero_words_block_size = 8;

// zero_words() is used by C2 ClearArray patterns.
// It is generated as small as possible, clearing small words inline with a
// couple of instructions or calling the zero_blocks stub to clear large words.
//
// ptr (x28): absorbs base + offset, pointer to start of zeroing, 8 bytes aligned.
// cnt (x29): count of words strictly not less than zero_words_block_size.
//
// Return NULL when failed to generate stub without enough space of CodeCache.
address MacroAssembler::zero_words(Register ptr, Register cnt) {
  assert(is_power_of_2(zero_words_block_size), "adjust this");
  assert(ptr == x28 && cnt == x29, "mismatch in register usage");
  assert_different_registers(cnt, t0);

  address result = pc();
  mv(t0, zero_words_block_size);
  Label around;
  bltu(cnt, t0, around);
  if (StubRoutines::riscv::complete()) {
    RuntimeAddress zero_blocks = RuntimeAddress(StubRoutines::riscv::zero_blocks());
    assert(zero_blocks.target() != NULL, "zero_blocks stub has not been generated");
    result = trampoline_call(zero_blocks);
    if (result == NULL) {
      return result;
    }
  } else {
    Label loop;
    bind(loop);
    for (int i = 0; i < zero_words_block_size; i++) {
      sd(zr, Address(ptr, i * wordSize));
    }
    addi(ptr, ptr, zero_words_block_size * wordSize);
    subi(cnt, cnt, zero_words_block_size);
    bgeu(cnt, t0, loop);
  }
  bind(around);
  for (int i = zero_words_block_size >> 1; i > 1; i >>= 1) {
    Label l;
    andi(t0, cnt, i);
    beqz(t0, l);
    for (int j = 0; j < i; j++) {
      sd(zr, Address(ptr, 0));
      addi(ptr, ptr, wordSize);
    }
    bind(l);
  }
  {
    Label l;
    andi(t0, cnt, 1);
    beqz(t0, l);
    sd(zr, Address(ptr, 0));
    bind(l);
  }
  return result;
}

// used by C2 ClearArray patterns.
// base: Address of a buffer to be zeroed
// cnt: Count in HeapWords
//
// base, cnt, v4, v5, v6, v7 and t0 are clobbered.
void MacroAssembler::clear_array_v(Register base, Register cnt) {
  Label loop, done;
  beqz(cnt, done);

  // making zero words
  vsetvli(t0, cnt, Assembler::e64, Assembler::m4);
  vmv_v_i(v4, 0);

  bind(loop);
  vsetvli(t0, cnt, Assembler::e64, Assembler::m4);
  vse64_v(v4, base);
  sub(cnt, cnt, t0);
  shift_left_add(base, t0, base, 3, t0);
  bnez(cnt, loop);

  bind(done);
}

// -------------------------------------------------------------
// String, Array & CRC32 Intrinsics Helpers
// -------------------------------------------------------------

// Blows src, tmp1, tmp2. Accepts Rd == Rs.
// Inflate 4 bytes to 8 bytes (big-endian byte order for comparison) or standard lo32 inflate:
// Using shift and logic operations, move every byte of register Rs low32 bits into
// low byte of every halfword of register Rd, immunity from endianness.
// Input Rs:  [b7, b6, b5, b4, b3, b2, b1, b0]
// Output Rd: [0,  b3, 0,  b2, 0,  b1, 0,  b0]
void MacroAssembler::inflate_lo32(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  assert_different_registers(Rd, tmp1, tmp2);
  assert_different_registers(Rs, tmp1, tmp2);
  li(tmp1, 0x0000FF000000FF00L);
  li(tmp2, 0x000000FF000000FFL);
  zero_extend(Rs, Rs, 32);
  slli(Rd, Rs, 16);
  orr(Rs, Rd, Rs);
  andr(tmp2, Rs, tmp2);
  andr(Rs, Rs, tmp1);
  slli(Rd, Rs, 8);
  orr(Rd, Rd, tmp2);
}

// Input Rs:  [b7, b6, b5, b4, b3, b2, b1, b0]
// Output Rd: [0,  b7, 0,  b6, 0,  b5, 0,  b4]
void MacroAssembler::inflate_hi32(Register Rd, Register Rs, Register tmp1, Register tmp2) {
  assert_different_registers(Rd, tmp1, tmp2);
  assert_different_registers(Rs, tmp1, tmp2);
  srli(Rd, Rs, 32);
  inflate_lo32(Rd, Rd, tmp1, tmp2);
}

// Count zero bits from lsb to msb in steps of 8 (LL) or 16 (UU/UL/LU) bits.
void MacroAssembler::ctzc_bit(Register Rd, Register Rs, bool isLL, Register tmp1, Register tmp2) {
  assert_different_registers(Rd, Rs, tmp1, tmp2);
  Label Loop;
  int step = isLL ? 8 : 16;
  li(Rd, -step);
  mv(tmp2, Rs);
  bind(Loop);
  addi(Rd, Rd, step);
  andi(tmp1, tmp2, (1 << step) - 1);
  srli(tmp2, tmp2, step);
  beqz(tmp1, Loop);
}

// Compute index by trailing zeros
void MacroAssembler::compute_index(Register haystack, Register trailing_zeros, Register match_mask,
                                   Register result, Register ch2, Register tmp,
                                   bool haystack_isL) {
  int haystack_chr_shift = haystack_isL ? 0 : 1;
  srl(match_mask, match_mask, trailing_zeros);
  srli(match_mask, match_mask, 1);
  srli(tmp, trailing_zeros, LogBitsPerByte);
  if (!haystack_isL) andi(tmp, tmp, 0xE);
  add(haystack, haystack, tmp);
  ld(ch2, Address(haystack));
  if (!haystack_isL) srli(tmp, tmp, haystack_chr_shift);
  add(result, result, tmp);
}

// Zero byte/halfword detection using SWAR
void MacroAssembler::compute_match_mask(Register src, Register pattern, Register match_mask,
                                        Register mask1, Register mask2) {
  xorr(src, pattern, src);
  sub(match_mask, src, mask1);
  orr(src, src, mask2);
  notr(src, src);
  andr(match_mask, match_mask, src);
}

/**
 * Emits code to update CRC-32 with a byte value according to constants in table.
 *
 * @param [in,out]crc   Register containing the crc.
 * @param [in]val       Register containing the byte to fold into the CRC.
 * @param [in]table     Register containing the table of crc constants.
 *
 * Side Effects:
 *   crc is updated with the intermediate value.
 *   val is clobbered.
 */
void MacroAssembler::update_byte_crc32(Register crc, Register val, Register table) {
  xorr(val, val, crc);
  andi(val, val, 0xff);
  shadd(val, val, table, val, 2);
  lwu(val, Address(val, 0));
  srliw(crc, crc, 8);
  xorr(crc, val, crc);
}

/**
 * Emits code to update CRC-32 with a 32-bit word value according to constants in tables.
 *
 * @param [in,out]crc   Register containing the crc.
 * @param [in]v         Register containing the 32-bit word to fold into the CRC.
 * @param [in]tmp       Scratch register.
 * @param [in]table0    Register containing table 0 of crc constants.
 * @param [in]table1    Register containing table 1 of crc constants.
 * @param [in]table2    Register containing table 2 of crc constants.
 * @param [in]table3    Register containing table 3 of crc constants.
 * @param [in]upper     If true, fold the upper 32 bits of 64-bit register v.
 */
void MacroAssembler::update_word_crc32(Register crc, Register v, Register tmp,
                                       Register table0, Register table1, Register table2, Register table3,
                                       bool upper) {
  assert_different_registers(crc, v, tmp);
  if (upper) {
    srli(v, v, 32);
    xorr(v, crc, v);
  } else {
    xorr(v, crc, v);
  }

  srli(tmp, v, 24);
  andi(tmp, tmp, 0xFF);
  shadd(tmp, tmp, table0, tmp, 2);
  lwu(crc, Address(tmp, 0));

  srli(tmp, v, 16);
  andi(tmp, tmp, 0xFF);
  shadd(tmp, tmp, table1, tmp, 2);
  lwu(tmp, Address(tmp, 0));
  xorr(crc, crc, tmp);

  srli(tmp, v, 8);
  andi(tmp, tmp, 0xFF);
  shadd(tmp, tmp, table2, tmp, 2);
  lwu(tmp, Address(tmp, 0));
  xorr(crc, crc, tmp);

  andi(tmp, v, 0xFF);
  shadd(tmp, tmp, table3, tmp, 2);
  lwu(tmp, Address(tmp, 0));
  xorr(crc, crc, tmp);
}

// This improvement (vectorization) is based on java.base/share/native/libzip/zlib/zcrc32.c.
// To make it, following steps are taken:
//  1. in zcrc32.c, modify N to 16 and related code,
//  2. re-generate the tables needed, we use tables of (N == 16, W == 4)
//  3. finally vectorize the code (original implementation in zcrc32.c is just scalar code).
// New tables for vector version is after table3.
void MacroAssembler::vector_update_crc32(Register crc, Register buf, Register len,
                                         Register tmp1, Register tmp2, Register tmp3, Register tmp4, Register tmp5,
                                         Register table0, Register table3) {
  assert_different_registers(t1, crc, buf, len, tmp1, tmp2, tmp3, tmp4, tmp5, table0, table3);
  const int N = 16, W = 4;
  const int64_t single_table_size = 256;
  const Register blks = tmp2;
  const Register tmpTable = tmp3, tableN16 = tmp4;
  const VectorRegister vcrc = v4, vword = v8, vtmp = v12;
  Label VectorLoop;
  Label LastBlock;

  add(tableN16, table3, 1 * single_table_size * sizeof(juint), tmp1);
  mv(tmp5, 0xff);

  const intx max_vector_size = COMPILER2_PRESENT(MaxVectorSize) NOT_COMPILER2(16);
  if (max_vector_size <= 16) {
    vsetivli(zr, N, Assembler::e32, Assembler::m4, Assembler::mu, Assembler::tu);
  } else if (max_vector_size == 32) {
    vsetivli(zr, N, Assembler::e32, Assembler::m2, Assembler::mu, Assembler::tu);
  } else {
    assert(max_vector_size > 32, "sanity");
    vsetivli(zr, N, Assembler::e32, Assembler::m1, Assembler::mu, Assembler::tu);
  }

  vmv_v_i(vcrc, 0);
  vmv_s_x(vcrc, crc);

  // multiple of 64
  srli(blks, len, 6);
  slli(t1, blks, 6);
  sub(len, len, t1);
  subi(blks, blks, 1);
  blez(blks, LastBlock);

  bind(VectorLoop);
  {
    mv(tmpTable, tableN16);

    vle32_v(vword, buf);
    vxor_vv(vword, vword, vcrc);

    addi(buf, buf, N * 4);

    vand_vx(vtmp, vword, tmp5);
    vsll_vi(vtmp, vtmp, 2);
    vluxei32_v(vcrc, tmpTable, vtmp);

    for (int k = 1; k < W; k++) {
      addi(tmpTable, tmpTable, single_table_size * 4);

      vsrl_vi(vtmp, vword, k * 8);

      vand_vx(vtmp, vtmp, tmp5);
      vsll_vi(vtmp, vtmp, 2);
      vluxei32_v(vtmp, tmpTable, vtmp);

      vxor_vv(vcrc, vcrc, vtmp);
    }

    subi(blks, blks, 1);
    bgtz(blks, VectorLoop);
  }

  bind(LastBlock);
  {
    vle32_v(vtmp, buf);
    vxor_vv(vcrc, vcrc, vtmp);
    mv(crc, zr);
    for (int i = 0; i < N; i++) {
      vmv_x_s(tmp2, vcrc);
      // in vmv_x_s, the value is sign-extended to SEW bits, but we need zero-extended here.
      zext(tmp2, tmp2, 32);
      vslidedown_vi(vcrc, vcrc, 1);
      xorr(crc, crc, tmp2);
      for (int j = 0; j < W; j++) {
        andr(t1, crc, tmp5);
        shift_left_add(t1, t1, table0, 2);
        lwu(t1, Address(t1, 0));
        srli(tmp2, crc, 8);
        xorr(crc, tmp2, t1);
      }
    }
    addi(buf, buf, N * 4);
  }
}

void MacroAssembler::crc32_vclmul_fold_16_bytes_vectorsize_16(VectorRegister vx, VectorRegister vt,
                      VectorRegister vtmp1, VectorRegister vtmp2, VectorRegister vtmp3, VectorRegister vtmp4,
                      Register buf, Register tmp, const int STEP) {
  assert_different_registers(vx, vt, vtmp1, vtmp2, vtmp3, vtmp4);
  vclmul_vv(vtmp1, vx, vt);
  vclmulh_vv(vtmp2, vx, vt);
  vle64_v(vtmp4, buf); addi(buf, buf, STEP);
  // low parts
  vredxor_vs(vtmp3, vtmp1, vtmp4);
  // high parts
  vslidedown_vi(vx, vtmp4, 1);
  vredxor_vs(vtmp1, vtmp2, vx);
  // merge low and high back
  vslideup_vi(vx, vtmp1, 1);
  vmv_x_s(tmp, vtmp3);
  vmv_s_x(vx, tmp);
}

void MacroAssembler::crc32_vclmul_fold_16_bytes_vectorsize_16_2(VectorRegister vx, VectorRegister vy, VectorRegister vt,
                      VectorRegister vtmp1, VectorRegister vtmp2, VectorRegister vtmp3, VectorRegister vtmp4,
                      Register tmp) {
  assert_different_registers(vx, vy, vt, vtmp1, vtmp2, vtmp3, vtmp4);
  vclmul_vv(vtmp1, vx, vt);
  vclmulh_vv(vtmp2, vx, vt);
  // low parts
  vredxor_vs(vtmp3, vtmp1, vy);
  // high parts
  vslidedown_vi(vtmp4, vy, 1);
  vredxor_vs(vtmp1, vtmp2, vtmp4);
  // merge low and high back
  vslideup_vi(vx, vtmp1, 1);
  vmv_x_s(tmp, vtmp3);
  vmv_s_x(vx, tmp);
}

void MacroAssembler::crc32_vclmul_fold_16_bytes_vectorsize_16_3(VectorRegister vx, VectorRegister vy, VectorRegister vt,
                      VectorRegister vtmp1, VectorRegister vtmp2, VectorRegister vtmp3, VectorRegister vtmp4,
                      Register tmp) {
  assert_different_registers(vx, vy, vt, vtmp1, vtmp2, vtmp3, vtmp4);
  vclmul_vv(vtmp1, vx, vt);
  vclmulh_vv(vtmp2, vx, vt);
  // low parts
  vredxor_vs(vtmp3, vtmp1, vy);
  // high parts
  vslidedown_vi(vtmp4, vy, 1);
  vredxor_vs(vtmp1, vtmp2, vtmp4);
  // merge low and high back
  vslideup_vi(vy, vtmp1, 1);
  vmv_x_s(tmp, vtmp3);
  vmv_s_x(vy, tmp);
}

void MacroAssembler::kernel_crc32_vclmul_fold_vectorsize_16(Register crc, Register buf, Register len,
                                              Register vclmul_table, Register tmp1, Register tmp2) {
  assert_different_registers(crc, buf, len, vclmul_table, tmp1, tmp2, t1);
  COMPILER2_PRESENT(assert(MaxVectorSize <= 16, "sanity");)

  const int TABLE_STEP = 16;
  const int STEP = 16;
  const int LOOP_STEP = 128;
  const int N = 2;

  Register loop_step = t1;

  // ======== preparation ========

  mv(loop_step, LOOP_STEP);
  sub(len, len, loop_step);

  vsetivli(zr, N, Assembler::e64, Assembler::m1, Assembler::mu, Assembler::tu);
  vle64_v(v0, buf); addi(buf, buf, STEP);
  vle64_v(v1, buf); addi(buf, buf, STEP);
  vle64_v(v2, buf); addi(buf, buf, STEP);
  vle64_v(v3, buf); addi(buf, buf, STEP);
  vle64_v(v4, buf); addi(buf, buf, STEP);
  vle64_v(v5, buf); addi(buf, buf, STEP);
  vle64_v(v6, buf); addi(buf, buf, STEP);
  vle64_v(v7, buf); addi(buf, buf, STEP);

  vmv_v_i(v31, 0);
  vsetivli(zr, 1, Assembler::e32, Assembler::m1, Assembler::mu, Assembler::tu);
  vmv_s_x(v31, crc);
  vsetivli(zr, N, Assembler::e64, Assembler::m1, Assembler::mu, Assembler::tu);
  vxor_vv(v0, v0, v31);

  // load table
  vle64_v(v31, vclmul_table);

  Label L_16_bytes_loop;
  j(L_16_bytes_loop);

  // ======== folding 128 bytes in data buffer per round ========

  align(OptoLoopAlignment);
  bind(L_16_bytes_loop);
  {
    crc32_vclmul_fold_16_bytes_vectorsize_16(v0, v31, v8, v9, v10, v11, buf, tmp2, STEP);
    crc32_vclmul_fold_16_bytes_vectorsize_16(v1, v31, v12, v13, v14, v15, buf, tmp2, STEP);
    crc32_vclmul_fold_16_bytes_vectorsize_16(v2, v31, v16, v17, v18, v19, buf, tmp2, STEP);
    crc32_vclmul_fold_16_bytes_vectorsize_16(v3, v31, v20, v21, v22, v23, buf, tmp2, STEP);
    crc32_vclmul_fold_16_bytes_vectorsize_16(v4, v31, v24, v25, v26, v27, buf, tmp2, STEP);
    crc32_vclmul_fold_16_bytes_vectorsize_16(v5, v31, v8, v9, v10, v11, buf, tmp2, STEP);
    crc32_vclmul_fold_16_bytes_vectorsize_16(v6, v31, v12, v13, v14, v15, buf, tmp2, STEP);
    crc32_vclmul_fold_16_bytes_vectorsize_16(v7, v31, v16, v17, v18, v19, buf, tmp2, STEP);
  }
  sub(len, len, loop_step);
  bge(len, loop_step, L_16_bytes_loop);

  // ======== folding into 64 bytes from 128 bytes in register ========

  // load table
  addi(vclmul_table, vclmul_table, TABLE_STEP);
  vle64_v(v31, vclmul_table);

  crc32_vclmul_fold_16_bytes_vectorsize_16_2(v0, v4, v31, v8, v9, v10, v11, tmp2);
  crc32_vclmul_fold_16_bytes_vectorsize_16_2(v1, v5, v31, v12, v13, v14, v15, tmp2);
  crc32_vclmul_fold_16_bytes_vectorsize_16_2(v2, v6, v31, v16, v17, v18, v19, tmp2);
  crc32_vclmul_fold_16_bytes_vectorsize_16_2(v3, v7, v31, v20, v21, v22, v23, tmp2);

  // ======== folding into 16 bytes from 64 bytes in register ========

  addi(vclmul_table, vclmul_table, TABLE_STEP);
  vle64_v(v31, vclmul_table);
  crc32_vclmul_fold_16_bytes_vectorsize_16_3(v0, v3, v31, v8, v9, v10, v11, tmp2);

  addi(vclmul_table, vclmul_table, TABLE_STEP);
  vle64_v(v31, vclmul_table);
  crc32_vclmul_fold_16_bytes_vectorsize_16_3(v1, v3, v31, v12, v13, v14, v15, tmp2);

  addi(vclmul_table, vclmul_table, TABLE_STEP);
  vle64_v(v31, vclmul_table);
  crc32_vclmul_fold_16_bytes_vectorsize_16_3(v2, v3, v31, v16, v17, v18, v19, tmp2);

  // ======== final: move result to scalar registers ========

  vmv_x_s(tmp1, v3);
  vslidedown_vi(v1, v3, 1);
  vmv_x_s(tmp2, v1);
}

void MacroAssembler::crc32_vclmul_fold_to_16_bytes_vectorsize_32(VectorRegister vx, VectorRegister vy, VectorRegister vt,
                            VectorRegister vtmp1, VectorRegister vtmp2, VectorRegister vtmp3, VectorRegister vtmp4) {
  assert_different_registers(vx, vy, vt, vtmp1, vtmp2, vtmp3, vtmp4);
  vclmul_vv(vtmp1, vx, vt);
  vclmulh_vv(vtmp2, vx, vt);
  // low parts
  vredxor_vs(vtmp3, vtmp1, vy);
  // high parts
  vslidedown_vi(vtmp4, vy, 1);
  vredxor_vs(vtmp1, vtmp2, vtmp4);
  // merge low and high back
  vslideup_vi(vy, vtmp1, 1);
  vmv_x_s(t1, vtmp3);
  vmv_s_x(vy, t1);
}

void MacroAssembler::kernel_crc32_vclmul_fold_vectorsize_32(Register crc, Register buf, Register len,
                                              Register vclmul_table, Register tmp1, Register tmp2) {
  assert_different_registers(crc, buf, len, vclmul_table, tmp1, tmp2, t1);
  COMPILER2_PRESENT(assert(MaxVectorSize >= 32, "sanity");)

  // utility: load table
  #define CRC32_VCLMUL_LOAD_TABLE(vt, rt, vtmp, rtmp) \
  vid_v(vtmp); \
  mv(rtmp, 2); \
  vremu_vx(vtmp, vtmp, rtmp); \
  vsll_vi(vtmp, vtmp, 3); \
  vluxei64_v(vt, rt, vtmp);

  const int TABLE_STEP = 16;
  const int STEP = 128;  // 128 bytes per round
  const int N = 2 * 8;   // 2: 128-bits/64-bits, 8: 8 pairs of double 64-bits

  Register step = tmp2;

  // ======== preparation ========

  mv(step, STEP);
  sub(len, len, step); // 2 rounds of folding with carry-less multiplication

  vsetivli(zr, N, Assembler::e64, Assembler::m4, Assembler::mu, Assembler::tu);
  // load data
  vle64_v(v4, buf);
  add(buf, buf, step);

  // load table
  CRC32_VCLMUL_LOAD_TABLE(v8, vclmul_table, v28, t1);
  // load mask,
  //    v28 should already contains: 0, 8, 0, 8, ...
  vmseq_vi(v2, v28, 0);
  //    now, v2 should contains: 101010...
  vmnand_mm(v1, v2, v2);
  //    now, v1 should contains: 010101...

  // initial crc
  vmv_v_i(v24, 0);
  vsetivli(zr, 1, Assembler::e32, Assembler::m4, Assembler::mu, Assembler::tu);
  vmv_s_x(v24, crc);
  vsetivli(zr, N, Assembler::e64, Assembler::m4, Assembler::mu, Assembler::tu);
  vxor_vv(v4, v4, v24);

  Label L_128_bytes_loop;
  j(L_128_bytes_loop);

  // ======== folding 128 bytes in data buffer per round ========

  align(OptoLoopAlignment);
  bind(L_128_bytes_loop);
  {
    vclmul_vv(v12, v4, v8);
    vclmulh_vv(v16, v4, v8);
    vle64_v(v4, buf);
    add(buf, buf, step);
    // lows
    vslidedown_vi(v20, v12, 1);
    vmand_mm(v0, v2, v2);
    vxor_vv(v12, v12, v20, v0_t);
    // with buf data
    vxor_vv(v4, v4, v12, v0_t);

    // highs
    vslideup_vi(v24, v16, 1);
    vmand_mm(v0, v1, v1);
    vxor_vv(v16, v16, v24, v0_t);
    // with buf data
    vxor_vv(v4, v4, v16, v0_t);
  }
  sub(len, len, step);
  bge(len, step, L_128_bytes_loop);

  // ======== folding into 64 bytes from 128 bytes in register ========

  // load table
  addi(vclmul_table, vclmul_table, TABLE_STEP);
  CRC32_VCLMUL_LOAD_TABLE(v8, vclmul_table, v28, t1);

  // high part
  vslidedown_vi(v20, v4, N / 2);

  vsetivli(zr, N / 2, Assembler::e64, Assembler::m2, Assembler::mu, Assembler::tu);

  vclmul_vv(v10, v4, v8);
  vclmulh_vv(v12, v4, v8);

  // lows
  vslidedown_vi(v14, v10, 1);
  vmand_mm(v0, v2, v2);
  vxor_vv(v10, v10, v14, v0_t);
  // with data part 2
  vxor_vv(v4, v20, v10, v0_t);

  // highs
  vslideup_vi(v16, v12, 1);
  vmand_mm(v0, v1, v1);
  vxor_vv(v12, v12, v16, v0_t);
  // with data part 2
  vxor_vv(v4, v20, v12, v0_t);

  // ======== folding into 16 bytes from 64 bytes in register ========

  vslidedown_vi(v16, v4, 2);
  vslidedown_vi(v18, v4, 4);
  vslidedown_vi(v20, v4, 6);

  vsetivli(zr, 2, Assembler::e64, Assembler::m1, Assembler::mu, Assembler::tu);

  addi(vclmul_table, vclmul_table, TABLE_STEP);
  vle64_v(v8, vclmul_table);
  crc32_vclmul_fold_to_16_bytes_vectorsize_32(v4, v20, v8, v28, v29, v30, v31);

  addi(vclmul_table, vclmul_table, TABLE_STEP);
  vle64_v(v8, vclmul_table);
  crc32_vclmul_fold_to_16_bytes_vectorsize_32(v16, v20, v8, v28, v29, v30, v31);

  addi(vclmul_table, vclmul_table, TABLE_STEP);
  vle64_v(v8, vclmul_table);
  crc32_vclmul_fold_to_16_bytes_vectorsize_32(v18, v20, v8, v28, v29, v30, v31);

  // ======== final: move result to scalar registers ========

  vmv_x_s(tmp1, v20);
  vslidedown_vi(v4, v20, 1);
  vmv_x_s(tmp2, v4);

  #undef CRC32_VCLMUL_LOAD_TABLE
}

void MacroAssembler::kernel_crc32_vclmul_fold(Register crc, Register buf, Register len,
                        Register table0, Register table1, Register table2, Register table3,
                        Register tmp1, Register tmp2, Register tmp3, Register tmp4, Register tmp5) {
  const int64_t single_table_size = 256;
  const int64_t table_num = 8;   // 4 for scalar, 4 for plain vector
  Register vclmul_table = tmp3;

  li(vclmul_table, (intptr_t)StubRoutines::crc_table_addr());
  add(vclmul_table, vclmul_table, table_num * single_table_size * sizeof(juint), tmp1);
  li(table0, (intptr_t)StubRoutines::crc_table_addr());

  if ((COMPILER2_PRESENT(MaxVectorSize) NOT_COMPILER2(16)) <= 16) {
    kernel_crc32_vclmul_fold_vectorsize_16(crc, buf, len, vclmul_table, tmp1, tmp2);
  } else {
    kernel_crc32_vclmul_fold_vectorsize_32(crc, buf, len, vclmul_table, tmp1, tmp2);
  }

  mv(crc, zr);
  update_word_crc32(crc, tmp1, tmp3, table0, table1, table2, table3, false);
  update_word_crc32(crc, tmp1, tmp3, table0, table1, table2, table3, true);
  update_word_crc32(crc, tmp2, tmp3, table0, table1, table2, table3, false);
  update_word_crc32(crc, tmp2, tmp3, table0, table1, table2, table3, true);
}

/**
 * Scalar 4-table slicing-by-4/8 + RVV / Zvbc vclmul CRC32 kernel.
 *
 * @param [in,out]crc   Register containing existing CRC (x10 / c_rarg0).
 * @param [in]buf       Register containing pointer to input byte buffer (x11 / c_rarg1).
 * @param [in]len       Register containing number of bytes to process (x12 / c_rarg2).
 */
void MacroAssembler::kernel_crc32(Register crc, Register buf, Register len,
                                  Register table0, Register table1, Register table2, Register table3,
                                  Register tmp1, Register tmp2, Register tmp3,
                                  Register tmp4, Register tmp5, Register tmp6) {
  Label L_vector_entry, L_by32_entry, L_by32_loop, L_by1_loop, L_exit, L_by1, L_by4, L_skip1, L_skip2;
  assert_different_registers(crc, buf, len, table0, table1, table2, table3, tmp1, tmp2, tmp3, tmp4, tmp5);
  assert_different_registers(crc, buf, len, table0, table1, table2, table3, tmp1, tmp2, tmp3, tmp4, tmp6);
  assert_different_registers(tmp5, tmp6);

  const int64_t unroll_words = 16 * wordSize;

  li(table0, (intptr_t)StubRoutines::crc_table_addr());
  addi(table1, table0, 1 * 256 * sizeof(juint));
  addi(table2, table1, 1 * 256 * sizeof(juint));
  addi(table3, table2, 1 * 256 * sizeof(juint));

  notr(crc, crc);
  zero_extend(crc, crc, 32);

  // Ensure basic 4-byte alignment of input byte buffer
  li(tmp1, 4);
  blt(len, tmp1, L_by1);
  test_bit(tmp1, buf, 0);
  beqz(tmp1, L_skip1);
  subiw(len, len, 1);
  lbu(tmp1, Address(buf));
  addi(buf, buf, 1);
  update_byte_crc32(crc, tmp1, table0);
  bind(L_skip1);
  test_bit(tmp1, buf, 1);
  beqz(tmp1, L_skip2);
  subiw(len, len, 2);
  lhu(tmp1, Address(buf));
  addi(buf, buf, 2);
  zext(tmp2, tmp1, 8);
  update_byte_crc32(crc, tmp2, table0);
  srli(tmp2, tmp1, 8);
  update_byte_crc32(crc, tmp2, table0);
  bind(L_skip2);

  if (UseRVV) {
    const intx max_vector_size = COMPILER2_PRESENT(MaxVectorSize) NOT_COMPILER2(16);
    const int64_t tmp_limit =
            UseZvbc ? 128 * 3 // 3 rounds of folding with carry-less multiplication
                    : (max_vector_size >= 32 ? unroll_words * 3 : unroll_words * 5);
    li(tmp1, tmp_limit);
    bge(len, tmp1, L_vector_entry);
  }

  bind(L_by32_entry);
  if (!AvoidUnalignedAccesses) {
    li(tmp5, 32);
    blt(len, tmp5, L_by4);

    subi(len, len, 32);

    // Process 32 bytes per iteration using 4x 64-bit loads and 4 lookup tables
    bind(L_by32_loop);
    ld(tmp1, Address(buf, 0));
    ld(tmp2, Address(buf, 8));
    ld(tmp3, Address(buf, 16));
    ld(tmp4, Address(buf, 24));
    addi(buf, buf, 32);

    update_word_crc32(crc, tmp1, tmp5, table0, table1, table2, table3, false);
    update_word_crc32(crc, tmp1, tmp5, table0, table1, table2, table3, true);
    update_word_crc32(crc, tmp2, tmp5, table0, table1, table2, table3, false);
    update_word_crc32(crc, tmp2, tmp5, table0, table1, table2, table3, true);
    update_word_crc32(crc, tmp3, tmp5, table0, table1, table2, table3, false);
    update_word_crc32(crc, tmp3, tmp5, table0, table1, table2, table3, true);
    update_word_crc32(crc, tmp4, tmp5, table0, table1, table2, table3, false);
    update_word_crc32(crc, tmp4, tmp5, table0, table1, table2, table3, true);

    subi(len, len, 32);
    bgez(len, L_by32_loop);
    addi(len, len, 32);
    beqz(len, L_exit);

    bind(L_by4);
    li(tmp5, 4);
    blt(len, tmp5, L_by1);
    lwu(tmp1, Address(buf, 0));
    addi(buf, buf, 4);
    subi(len, len, 4);
    update_word_crc32(crc, tmp1, tmp5, table0, table1, table2, table3, false);
    j(L_by4);
  }

  bind(L_by1);
  blez(len, L_exit);

  // Folding the remaining 1..3 bytes
  bind(L_by1_loop);
  lbu(tmp2, Address(buf, 0));
  addi(buf, buf, 1);
  subi(len, len, 1);
  update_byte_crc32(crc, tmp2, table0);
  bgtz(len, L_by1_loop);

  if (UseRVV) {
    j(L_exit);

    bind(L_vector_entry);
    if (UseZvbc) { // carry-less multiplication
      kernel_crc32_vclmul_fold(crc, buf, len,
                               table0, table1, table2, table3,
                               tmp1, tmp2, tmp3, tmp4, tmp6);
    } else { // plain vector instructions
      vector_update_crc32(crc, buf, len, tmp1, tmp2, tmp3, tmp4, tmp6, table0, table3);
    }

    bgtz(len, L_by32_entry);
  }

  bind(L_exit);
  notr(crc, crc);
  sext_w(crc, crc);
}

typedef void (MacroAssembler::* load_chr_insn)(Register rd, Address adr, Register temp);

// StringUTF16.indexOfChar / StringLatin1.indexOfChar (short string helper)
void MacroAssembler::string_indexof_char_short(Register str1, Register cnt1,
                                               Register ch, Register result,
                                               bool isL) {
  Register ch1 = t0;
  Register index = t1;

  BLOCK_COMMENT("string_indexof_char_short {");

  Label LOOP, LOOP1, LOOP4, LOOP8;
  Label MATCH, MATCH1, MATCH2, MATCH3,
        MATCH4, MATCH5, MATCH6, MATCH7, NOMATCH;

  mv(result, -1);
  mv(index, zr);

  bind(LOOP);
  addi(t0, index, 8);
  ble(t0, cnt1, LOOP8);
  addi(t0, index, 4);
  ble(t0, cnt1, LOOP4);
  j(LOOP1);

  bind(LOOP8);
  isL ? lbu(ch1, Address(str1, 0)) : lhu(ch1, Address(str1, 0));
  beq(ch, ch1, MATCH);
  isL ? lbu(ch1, Address(str1, 1)) : lhu(ch1, Address(str1, 2));
  beq(ch, ch1, MATCH1);
  isL ? lbu(ch1, Address(str1, 2)) : lhu(ch1, Address(str1, 4));
  beq(ch, ch1, MATCH2);
  isL ? lbu(ch1, Address(str1, 3)) : lhu(ch1, Address(str1, 6));
  beq(ch, ch1, MATCH3);
  isL ? lbu(ch1, Address(str1, 4)) : lhu(ch1, Address(str1, 8));
  beq(ch, ch1, MATCH4);
  isL ? lbu(ch1, Address(str1, 5)) : lhu(ch1, Address(str1, 10));
  beq(ch, ch1, MATCH5);
  isL ? lbu(ch1, Address(str1, 6)) : lhu(ch1, Address(str1, 12));
  beq(ch, ch1, MATCH6);
  isL ? lbu(ch1, Address(str1, 7)) : lhu(ch1, Address(str1, 14));
  beq(ch, ch1, MATCH7);
  addi(index, index, 8);
  addi(str1, str1, isL ? 8 : 16);
  blt(index, cnt1, LOOP);
  j(NOMATCH);

  bind(LOOP4);
  isL ? lbu(ch1, Address(str1, 0)) : lhu(ch1, Address(str1, 0));
  beq(ch, ch1, MATCH);
  isL ? lbu(ch1, Address(str1, 1)) : lhu(ch1, Address(str1, 2));
  beq(ch, ch1, MATCH1);
  isL ? lbu(ch1, Address(str1, 2)) : lhu(ch1, Address(str1, 4));
  beq(ch, ch1, MATCH2);
  isL ? lbu(ch1, Address(str1, 3)) : lhu(ch1, Address(str1, 6));
  beq(ch, ch1, MATCH3);
  addi(index, index, 4);
  addi(str1, str1, isL ? 4 : 8);
  bge(index, cnt1, NOMATCH);

  bind(LOOP1);
  isL ? lbu(ch1, Address(str1, 0)) : lhu(ch1, Address(str1, 0));
  beq(ch, ch1, MATCH);
  addi(index, index, 1);
  addi(str1, str1, isL ? 1 : 2);
  blt(index, cnt1, LOOP1);
  j(NOMATCH);

  bind(MATCH1);
  addi(index, index, 1);
  j(MATCH);

  bind(MATCH2);
  addi(index, index, 2);
  j(MATCH);

  bind(MATCH3);
  addi(index, index, 3);
  j(MATCH);

  bind(MATCH4);
  addi(index, index, 4);
  j(MATCH);

  bind(MATCH5);
  addi(index, index, 5);
  j(MATCH);

  bind(MATCH6);
  addi(index, index, 6);
  j(MATCH);

  bind(MATCH7);
  addi(index, index, 7);

  bind(MATCH);
  mv(result, index);
  bind(NOMATCH);
  BLOCK_COMMENT("} string_indexof_char_short");
}

// StringUTF16.indexOfChar / StringLatin1.indexOfChar
void MacroAssembler::string_indexof_char(Register str1, Register cnt1,
                                         Register ch, Register result,
                                         Register tmp1, Register tmp2,
                                         Register tmp3, Register tmp4,
                                         bool isL) {
  Label CH1_LOOP, HIT, NOMATCH, DONE, DO_LONG;
  Register ch1 = t0;
  Register orig_cnt = t1;
  Register mask1 = tmp3;
  Register mask2 = tmp2;
  Register match_mask = tmp1;
  Register trailing_char = tmp4;
  Register unaligned_elems = tmp4;

  BLOCK_COMMENT("string_indexof_char {");
  beqz(cnt1, NOMATCH);

  addi(t0, cnt1, isL ? -32 : -16);
  bgtz(t0, DO_LONG);
  string_indexof_char_short(str1, cnt1, ch, result, isL);
  j(DONE);

  bind(DO_LONG);
  mv(orig_cnt, cnt1);
  if (AvoidUnalignedAccesses) {
    Label ALIGNED;
    andi(unaligned_elems, str1, 0x7);
    beqz(unaligned_elems, ALIGNED);
    sub(unaligned_elems, unaligned_elems, 8);
    neg(unaligned_elems, unaligned_elems);
    if (!isL) {
      srli(unaligned_elems, unaligned_elems, 1);
    }
    // do unaligned part per element
    string_indexof_char_short(str1, unaligned_elems, ch, result, isL);
    bgez(result, DONE);
    mv(orig_cnt, cnt1);
    sub(cnt1, cnt1, unaligned_elems);
    bind(ALIGNED);
  }

  // duplicate ch
  if (isL) {
    slli(ch1, ch, 8);
    orr(ch, ch1, ch);
  }
  slli(ch1, ch, 16);
  orr(ch, ch1, ch);
  slli(ch1, ch, 32);
  orr(ch, ch1, ch);

  if (!isL) {
    slli(cnt1, cnt1, 1);
  }

  uint64_t mask0101 = UCONST64(0x0101010101010101);
  uint64_t mask0001 = UCONST64(0x0001000100010001);
  mv(mask1, isL ? mask0101 : mask0001);
  uint64_t mask7f7f = UCONST64(0x7f7f7f7f7f7f7f7f);
  uint64_t mask7fff = UCONST64(0x7fff7fff7fff7fff);
  mv(mask2, isL ? mask7f7f : mask7fff);

  bind(CH1_LOOP);
  ld(ch1, Address(str1, 0));
  addi(str1, str1, 8);
  addi(cnt1, cnt1, -8);
  compute_match_mask(ch1, ch, match_mask, mask1, mask2);
  bnez(match_mask, HIT);
  bgtz(cnt1, CH1_LOOP);
  j(NOMATCH);

  bind(HIT);
  ctzc_bit(trailing_char, match_mask, isL, ch1, result);
  srli(trailing_char, trailing_char, 3);
  addi(cnt1, cnt1, 8);
  ble(cnt1, trailing_char, NOMATCH);
  // match case
  if (!isL) {
    srli(cnt1, cnt1, 1);
    srli(trailing_char, trailing_char, 1);
  }

  sub(result, orig_cnt, cnt1);
  add(result, result, trailing_char);
  j(DONE);

  bind(NOMATCH);
  mv(result, -1);

  bind(DONE);
  BLOCK_COMMENT("} string_indexof_char");
}

// Search for needle in haystack and return index or -1
// x10: result
// x11: haystack
// x12: haystack_len
// x13: needle
// x14: needle_len
void MacroAssembler::string_indexof(Register haystack, Register needle,
                                    Register haystack_len, Register needle_len,
                                    Register tmp1, Register tmp2,
                                    Register tmp3, Register tmp4,
                                    Register tmp5, Register tmp6,
                                    Register result, int ae) {
  assert(ae != LU, "Invalid encoding");

  Label LINEARSEARCH, LINEARSTUB, DONE, NOMATCH;

  Register ch1 = t0;
  Register ch2 = t1;
  Register nlen_tmp = tmp1; // needle len tmp
  Register hlen_tmp = tmp2; // haystack len tmp
  Register result_tmp = tmp4;

  bool isLL = ae == LL;

  bool needle_isL = ae == LL || ae == UL;
  bool haystack_isL = ae == LL || ae == LU;
  int needle_chr_shift = needle_isL ? 0 : 1;
  int haystack_chr_shift = haystack_isL ? 0 : 1;
  int needle_chr_size = needle_isL ? 1 : 2;
  int haystack_chr_size = haystack_isL ? 1 : 2;
  load_chr_insn needle_load_1chr = needle_isL ? (load_chr_insn)&MacroAssembler::lbu :
                              (load_chr_insn)&MacroAssembler::lhu;
  load_chr_insn haystack_load_1chr = haystack_isL ? (load_chr_insn)&MacroAssembler::lbu :
                                (load_chr_insn)&MacroAssembler::lhu;

  BLOCK_COMMENT("string_indexof {");

  // needle_len >= 8 && needle_len < 256 && needle_len < haystack_len/4, use bmh algorithm.
  sub(result_tmp, haystack_len, needle_len);
  // needle_len < 8, use linear scan
  sub(t0, needle_len, 8);
  bltz(t0, LINEARSEARCH);
  // needle_len >= 256, use linear scan
  sub(t0, needle_len, 256);
  bgez(t0, LINEARSTUB);
  // needle_len >= haystack_len/4, use linear scan
  srli(t0, haystack_len, 2);
  bge(needle_len, t0, LINEARSTUB);

  // Boyer-Moore-Horspool algorithm
  Label BCLOOP, BCSKIP, BMLOOPSTR2, BMLOOPSTR1, BMSKIP, BMADV, BMMATCH,
        BMLOOPSTR1_LASTCMP, BMLOOPSTR1_CMP, BMLOOPSTR1_AFTER_LOAD, BM_INIT_LOOP;

  Register haystack_end = haystack_len;
  Register skipch = tmp2;

  const int firstStep = isLL ? 7 : 3;
  const int ASIZE = 256;
  const int STORE_BYTES = 8; // 8 bytes stored per instruction(sd)

  sub(sp, sp, ASIZE);

  // init BC offset table with default value: needle_len
  slli(t0, needle_len, 8);
  orr(t0, t0, needle_len); // [63...16][needle_len][needle_len]
  slli(tmp1, t0, 16);
  orr(t0, tmp1, t0); // [63...32][needle_len][needle_len][needle_len][needle_len]
  slli(tmp1, t0, 32);
  orr(tmp5, tmp1, t0); // tmp5: 8 elements [needle_len]

  mv(ch1, sp);  // ch1 is t0
  mv(tmp6, ASIZE / STORE_BYTES); // loop iterations

  bind(BM_INIT_LOOP);
  for (int i = 0; i < 4; i++) {
    sd(tmp5, Address(ch1, i * wordSize));
  }
  add(ch1, ch1, 32);
  sub(tmp6, tmp6, 4);
  bgtz(tmp6, BM_INIT_LOOP);

  sub(nlen_tmp, needle_len, 1); // m - 1, index of the last element in pattern
  Register orig_haystack = tmp5;
  mv(orig_haystack, haystack);
  // result_tmp = tmp4
  shadd(haystack_end, result_tmp, haystack, haystack_end, haystack_chr_shift);
  sub(ch2, needle_len, 1); // bc offset init value, ch2 is t1
  mv(tmp3, needle);

  bind(BCLOOP);
  (this->*needle_load_1chr)(ch1, Address(tmp3, 0), noreg);
  add(tmp3, tmp3, needle_chr_size);
  if (!needle_isL) {
    // ae == UU
    mv(tmp6, ASIZE);
    bgeu(ch1, tmp6, BCSKIP);
  }
  add(tmp4, sp, ch1);
  sb(ch2, Address(tmp4, 0)); // store skip offset to BC offset table

  bind(BCSKIP);
  sub(ch2, ch2, 1); // for next pattern element, skip distance -1
  bgtz(ch2, BCLOOP);

  // tmp6: pattern end, address after needle
  shadd(tmp6, needle_len, needle, tmp6, needle_chr_shift);
  if (needle_isL == haystack_isL) {
    // load last 8 bytes (8LL/4UU symbols)
    ld(tmp6, Address(tmp6, -wordSize));
  } else {
    // UL: from UTF-16(source) search Latin1(pattern)
    lwu(tmp6, Address(tmp6, -wordSize / 2)); // load last 4 bytes(4 symbols)
    srli(tmp3, tmp6, BitsPerByte * (wordSize / 2 - needle_chr_size));
    slli(ch2, tmp6, 64 - 24);
    srli(ch2, ch2, 64 - 8);
    slli(ch1, tmp6, 64 - 16);
    srli(ch1, ch1, 64 - 8);
    andi(tmp6, tmp6, 0xff);
    slli(ch2, ch2, 16);
    orr(ch2, ch2, ch1);
    slli(result, tmp3, 48); // use result as temp register
    orr(tmp6, tmp6, result);
    slli(result, ch2, 16);
    orr(tmp6, tmp6, result);
  }

  bind(BMLOOPSTR2);
  // compare pattern to source string backward
  shadd(result, nlen_tmp, haystack, result, haystack_chr_shift);
  (this->*haystack_load_1chr)(skipch, Address(result, 0), noreg);
  sub(nlen_tmp, nlen_tmp, firstStep); // nlen_tmp is positive here, because needle_len >= 8
  if (needle_isL == haystack_isL) {
    srli(tmp3, tmp6, BitsPerByte * (wordSize - needle_chr_size)); // UU/LL: pattern[m-1]
  }
  if (!isLL) { // UU/UL case
    slli(ch2, nlen_tmp, 1); // offsets in bytes
  }
  bne(tmp3, skipch, BMSKIP); // if not equal, skipch is bad char
  add(result, haystack, isLL ? nlen_tmp : ch2);
  ld(ch2, Address(result, 0)); // load 8 bytes from source string
  mv(ch1, tmp6);
  if (isLL) {
    j(BMLOOPSTR1_AFTER_LOAD);
  } else {
    sub(nlen_tmp, nlen_tmp, 1); // no need to branch for UU/UL case. cnt1 >= 8
    j(BMLOOPSTR1_CMP);
  }

  bind(BMLOOPSTR1);
  shadd(ch1, nlen_tmp, needle, ch1, needle_chr_shift);
  (this->*needle_load_1chr)(ch1, Address(ch1, 0), noreg);
  shadd(ch2, nlen_tmp, haystack, ch2, haystack_chr_shift);
  (this->*haystack_load_1chr)(ch2, Address(ch2, 0), noreg);

  bind(BMLOOPSTR1_AFTER_LOAD);
  sub(nlen_tmp, nlen_tmp, 1);
  bltz(nlen_tmp, BMLOOPSTR1_LASTCMP);

  bind(BMLOOPSTR1_CMP);
  beq(ch1, ch2, BMLOOPSTR1);

  bind(BMSKIP);
  if (!isLL) {
    // if we've met UTF symbol while searching Latin1 pattern, then we can
    // skip needle_len symbols
    if (needle_isL != haystack_isL) {
      mv(result_tmp, needle_len);
    } else {
      mv(result_tmp, 1);
    }
    mv(t0, ASIZE);
    bgeu(skipch, t0, BMADV);
  }
  add(result_tmp, sp, skipch);
  lbu(result_tmp, Address(result_tmp, 0)); // load skip offset

  bind(BMADV);
  sub(nlen_tmp, needle_len, 1);
  // move haystack after bad char skip offset
  shadd(haystack, result_tmp, haystack, result, haystack_chr_shift);
  ble(haystack, haystack_end, BMLOOPSTR2);
  add(sp, sp, ASIZE);
  j(NOMATCH);

  bind(BMLOOPSTR1_LASTCMP);
  bne(ch1, ch2, BMSKIP);

  bind(BMMATCH);
  sub(result, haystack, orig_haystack);
  if (!haystack_isL) {
    srli(result, result, 1);
  }
  add(sp, sp, ASIZE);
  j(DONE);

  bind(LINEARSTUB);
  sub(t0, needle_len, 16); // small patterns still should be handled by simple algorithm
  bltz(t0, LINEARSEARCH);
  mv(result, zr);
  RuntimeAddress stub = NULL;
  if (isLL) {
    stub = RuntimeAddress(StubRoutines::riscv::string_indexof_linear_ll());
    assert(stub.target() != NULL, "string_indexof_linear_ll stub has not been generated");
  } else if (needle_isL) {
    stub = RuntimeAddress(StubRoutines::riscv::string_indexof_linear_ul());
    assert(stub.target() != NULL, "string_indexof_linear_ul stub has not been generated");
  } else {
    stub = RuntimeAddress(StubRoutines::riscv::string_indexof_linear_uu());
    assert(stub.target() != NULL, "string_indexof_linear_uu stub has not been generated");
  }
  trampoline_call(stub);
  j(DONE);

  bind(NOMATCH);
  mv(result, -1);
  j(DONE);

  bind(LINEARSEARCH);
  string_indexof_linearscan(haystack, needle, haystack_len, needle_len, tmp1, tmp2, tmp3, tmp4, -1, result, ae);

  bind(DONE);
  BLOCK_COMMENT("} string_indexof");
}

// 10-argument overload matching AArch64 JDK 8u signature
void MacroAssembler::string_indexof(Register haystack, Register needle,
                                    Register haystack_len, Register needle_len,
                                    Register tmp1, Register tmp2,
                                    Register tmp3, Register tmp4,
                                    int int_cnt1, Register result) {
  string_indexof_linearscan(haystack, needle, haystack_len, needle_len,
                            tmp1, tmp2, tmp3, tmp4, int_cnt1, result, UU);
}

// string_indexof_linearscan
// result: x10
// src (haystack): x11
// src_count (haystack_len): x12
// pattern (needle): x13
// pattern_count (needle_len): x14 or 1/2/3/4
void MacroAssembler::string_indexof_linearscan(Register haystack, Register needle,
                                               Register haystack_len, Register needle_len,
                                               Register tmp1, Register tmp2,
                                               Register tmp3, Register tmp4,
                                               int needle_con_cnt, Register result, int ae) {
  // Note:
  // needle_con_cnt > 0 means needle_len register is invalid, needle length is constant
  // for UU/LL: needle_con_cnt[1, 4], UL: needle_con_cnt = 1
  assert(needle_con_cnt <= 4, "Invalid needle constant count");
  assert(ae != LU, "Invalid encoding");

  Register ch1 = t0;
  Register ch2 = t1;
  Register hlen_neg = haystack_len, nlen_neg = needle_len;
  Register nlen_tmp = tmp1, hlen_tmp = tmp2, result_tmp = tmp4;

  bool isLL = ae == LL;

  bool needle_isL = ae == LL || ae == UL;
  bool haystack_isL = ae == LL || ae == LU;
  int needle_chr_shift = needle_isL ? 0 : 1;
  int haystack_chr_shift = haystack_isL ? 0 : 1;
  int needle_chr_size = needle_isL ? 1 : 2;
  int haystack_chr_size = haystack_isL ? 1 : 2;

  load_chr_insn needle_load_1chr = needle_isL ? (load_chr_insn)&MacroAssembler::lbu :
                              (load_chr_insn)&MacroAssembler::lhu;
  load_chr_insn haystack_load_1chr = haystack_isL ? (load_chr_insn)&MacroAssembler::lbu :
                                (load_chr_insn)&MacroAssembler::lhu;
  load_chr_insn load_2chr = isLL ? (load_chr_insn)&MacroAssembler::lhu : (load_chr_insn)&MacroAssembler::lwu;
  load_chr_insn load_4chr = isLL ? (load_chr_insn)&MacroAssembler::lwu : (load_chr_insn)&MacroAssembler::ld;

  Label DO1, DO2, DO3, MATCH, NOMATCH, DONE;

  Register first = tmp3;

  if (needle_con_cnt == -1) {
    Label DOSHORT, FIRST_LOOP, STR2_NEXT, STR1_LOOP, STR1_NEXT;

    sub(result_tmp, haystack_len, needle_len);
    sub(t0, needle_len, needle_isL == haystack_isL ? 4 : 2);
    bltz(t0, DOSHORT);

    (this->*needle_load_1chr)(first, Address(needle, 0), noreg);
    slli(t0, needle_len, needle_chr_shift);
    add(needle, needle, t0);
    neg(nlen_neg, t0);
    slli(t0, result_tmp, haystack_chr_shift);
    add(haystack, haystack, t0);
    neg(hlen_neg, t0);

    bind(FIRST_LOOP);
    add(t0, haystack, hlen_neg);
    (this->*haystack_load_1chr)(ch2, Address(t0, 0), noreg);
    beq(first, ch2, STR1_LOOP);

    bind(STR2_NEXT);
    add(hlen_neg, hlen_neg, haystack_chr_size);
    blez(hlen_neg, FIRST_LOOP);
    j(NOMATCH);

    bind(STR1_LOOP);
    add(nlen_tmp, nlen_neg, needle_chr_size);
    add(hlen_tmp, hlen_neg, haystack_chr_size);
    bgez(nlen_tmp, MATCH);

    bind(STR1_NEXT);
    add(ch1, needle, nlen_tmp);
    (this->*needle_load_1chr)(ch1, Address(ch1, 0), noreg);
    add(ch2, haystack, hlen_tmp);
    (this->*haystack_load_1chr)(ch2, Address(ch2, 0), noreg);
    bne(ch1, ch2, STR2_NEXT);
    add(nlen_tmp, nlen_tmp, needle_chr_size);
    add(hlen_tmp, hlen_tmp, haystack_chr_size);
    bltz(nlen_tmp, STR1_NEXT);
    j(MATCH);

    bind(DOSHORT);
    if (needle_isL == haystack_isL) {
      sub(t0, needle_len, 2);
      bltz(t0, DO1);
      bgtz(t0, DO3);
    }
  }

  if (needle_con_cnt == 4) {
    Label CH1_LOOP;
    (this->*load_4chr)(ch1, Address(needle, 0), noreg);
    sub(result_tmp, haystack_len, 4);
    slli(tmp3, result_tmp, haystack_chr_shift);
    add(haystack, haystack, tmp3);
    neg(hlen_neg, tmp3);

    bind(CH1_LOOP);
    add(ch2, haystack, hlen_neg);
    (this->*load_4chr)(ch2, Address(ch2, 0), noreg);
    beq(ch1, ch2, MATCH);
    add(hlen_neg, hlen_neg, haystack_chr_size);
    blez(hlen_neg, CH1_LOOP);
    j(NOMATCH);
  }

  if ((needle_con_cnt == -1 && needle_isL == haystack_isL) || needle_con_cnt == 2) {
    Label CH1_LOOP;
    BLOCK_COMMENT("string_indexof DO2 {");
    bind(DO2);
    (this->*load_2chr)(ch1, Address(needle, 0), noreg);
    if (needle_con_cnt == 2) {
      sub(result_tmp, haystack_len, 2);
    }
    slli(tmp3, result_tmp, haystack_chr_shift);
    add(haystack, haystack, tmp3);
    neg(hlen_neg, tmp3);

    bind(CH1_LOOP);
    add(tmp3, haystack, hlen_neg);
    (this->*load_2chr)(ch2, Address(tmp3, 0), noreg);
    beq(ch1, ch2, MATCH);
    add(hlen_neg, hlen_neg, haystack_chr_size);
    blez(hlen_neg, CH1_LOOP);
    j(NOMATCH);
    BLOCK_COMMENT("} string_indexof DO2");
  }

  if ((needle_con_cnt == -1 && needle_isL == haystack_isL) || needle_con_cnt == 3) {
    Label FIRST_LOOP, STR2_NEXT, STR1_LOOP;
    BLOCK_COMMENT("string_indexof DO3 {");

    bind(DO3);
    (this->*load_2chr)(first, Address(needle, 0), noreg);
    (this->*needle_load_1chr)(ch1, Address(needle, 2 * needle_chr_size), noreg);
    if (needle_con_cnt == 3) {
      sub(result_tmp, haystack_len, 3);
    }
    slli(hlen_tmp, result_tmp, haystack_chr_shift);
    add(haystack, haystack, hlen_tmp);
    neg(hlen_neg, hlen_tmp);

    bind(FIRST_LOOP);
    add(ch2, haystack, hlen_neg);
    (this->*load_2chr)(ch2, Address(ch2, 0), noreg);
    beq(first, ch2, STR1_LOOP);

    bind(STR2_NEXT);
    add(hlen_neg, hlen_neg, haystack_chr_size);
    blez(hlen_neg, FIRST_LOOP);
    j(NOMATCH);

    bind(STR1_LOOP);
    add(hlen_tmp, hlen_neg, 2 * haystack_chr_size);
    add(ch2, haystack, hlen_tmp);
    (this->*haystack_load_1chr)(ch2, Address(ch2, 0), noreg);
    bne(ch1, ch2, STR2_NEXT);
    j(MATCH);
    BLOCK_COMMENT("} string_indexof DO3");
  }

  if (needle_con_cnt == -1 || needle_con_cnt == 1) {
    Label DO1_LOOP;

    BLOCK_COMMENT("string_indexof DO1 {");
    bind(DO1);
    (this->*needle_load_1chr)(ch1, Address(needle, 0), noreg);
    sub(result_tmp, haystack_len, 1);
    mv(tmp3, result_tmp);
    if (haystack_chr_shift) {
      slli(tmp3, result_tmp, haystack_chr_shift);
    }
    add(haystack, haystack, tmp3);
    neg(hlen_neg, tmp3);

    bind(DO1_LOOP);
    add(tmp3, haystack, hlen_neg);
    (this->*haystack_load_1chr)(ch2, Address(tmp3, 0), noreg);
    beq(ch1, ch2, MATCH);
    add(hlen_neg, hlen_neg, haystack_chr_size);
    blez(hlen_neg, DO1_LOOP);
    BLOCK_COMMENT("} string_indexof DO1");
  }

  bind(NOMATCH);
  mv(result, -1);
  j(DONE);

  bind(MATCH);
  srai(t0, hlen_neg, haystack_chr_shift);
  add(result, result_tmp, t0);

  bind(DONE);
}

// Compare strings (JDK 8u: cnt1 and cnt2 are passed in chars, NOT bytes!)
void MacroAssembler::string_compare(Register str1, Register str2,
                                    Register cnt1, Register cnt2, Register result,
                                    Register tmp1, Register tmp2, Register tmp3,
                                    int ae) {
  Label DONE, SHORT_LOOP, SHORT_STRING, SHORT_LAST, TAIL, STUB,
      DIFFERENCE, NEXT_WORD, SHORT_LOOP_TAIL, SHORT_LAST2, SHORT_LAST_INIT,
      SHORT_LOOP_START, TAIL_CHECK, L;

  const int STUB_THRESHOLD = 64 + 8;
  bool isLL = ae == LL;
  bool isLU = ae == LU;
  bool isUL = ae == UL;

  bool str1_isL = isLL || isLU;
  bool str2_isL = isLL || isUL;

  // for L strings, 1 byte for 1 character
  // for U strings, 2 bytes for 1 character
  int str1_chr_size = str1_isL ? 1 : 2;
  int str2_chr_size = str2_isL ? 1 : 2;
  int minCharsInWord = isLL ? wordSize : wordSize / 2;

  load_chr_insn str1_load_chr = str1_isL ? (load_chr_insn)&MacroAssembler::lbu : (load_chr_insn)&MacroAssembler::lhu;
  load_chr_insn str2_load_chr = str2_isL ? (load_chr_insn)&MacroAssembler::lbu : (load_chr_insn)&MacroAssembler::lhu;

  BLOCK_COMMENT("string_compare {");

  // NOTE (JDK 8u vs JDK 9+): In JDK 8u, StrCompNode passes cnt1 and cnt2
  // directly in characters (char[].length), NOT in bytes! Do NOT shift cnt1/cnt2
  // right by 1 here.

  // Compute the minimum of the string lengths and save the difference in result.
  subw(result, cnt1, cnt2);
  bgt(cnt1, cnt2, L);
  mv(cnt2, cnt1);
  bind(L);

  // A very short string
  li(t0, minCharsInWord);
  ble(cnt2, t0, SHORT_STRING);

  // Compare longwords
  // load first parts of strings and finish initialization while loading
  {
    if (str1_isL == str2_isL) { // LL or UU
      // load 8 bytes once to compare
      ld(tmp1, Address(str1, 0));
      beq(str1, str2, DONE);
      ld(tmp2, Address(str2, 0));
      li(t0, STUB_THRESHOLD);
      bge(cnt2, t0, STUB);
      sub(cnt2, cnt2, minCharsInWord);
      beqz(cnt2, TAIL_CHECK);
      // convert cnt2 from characters to bytes
      if (!str1_isL) {
        slli(cnt2, cnt2, 1);
      }
      add(str2, str2, cnt2);
      add(str1, str1, cnt2);
      sub(cnt2, zr, cnt2);
    } else if (isLU) { // LU case
      lwu(tmp1, Address(str1, 0));
      ld(tmp2, Address(str2, 0));
      li(t0, STUB_THRESHOLD);
      bge(cnt2, t0, STUB);
      addi(cnt2, cnt2, -4);
      add(str1, str1, cnt2);
      sub(cnt1, zr, cnt2);
      slli(cnt2, cnt2, 1);
      add(str2, str2, cnt2);
      inflate_lo32(tmp3, tmp1);
      mv(tmp1, tmp3);
      sub(cnt2, zr, cnt2);
      addi(cnt1, cnt1, 4);
    } else { // UL case
      ld(tmp1, Address(str1, 0));
      lwu(tmp2, Address(str2, 0));
      li(t0, STUB_THRESHOLD);
      bge(cnt2, t0, STUB);
      addi(cnt2, cnt2, -4);
      slli(t0, cnt2, 1);
      sub(cnt1, zr, t0);
      add(str1, str1, t0);
      add(str2, str2, cnt2);
      inflate_lo32(tmp3, tmp2);
      mv(tmp2, tmp3);
      sub(cnt2, zr, cnt2);
      addi(cnt1, cnt1, 8);
    }
    addi(cnt2, cnt2, isUL ? 4 : 8);
    bgez(cnt2, TAIL);
    xorr(tmp3, tmp1, tmp2);
    bnez(tmp3, DIFFERENCE);

    // main loop
    bind(NEXT_WORD);
    if (str1_isL == str2_isL) { // LL or UU
      add(t0, str1, cnt2);
      ld(tmp1, Address(t0, 0));
      add(t0, str2, cnt2);
      ld(tmp2, Address(t0, 0));
      addi(cnt2, cnt2, 8);
    } else if (isLU) { // LU case
      add(t0, str1, cnt1);
      lwu(tmp1, Address(t0, 0));
      add(t0, str2, cnt2);
      ld(tmp2, Address(t0, 0));
      addi(cnt1, cnt1, 4);
      inflate_lo32(tmp3, tmp1);
      mv(tmp1, tmp3);
      addi(cnt2, cnt2, 8);
    } else { // UL case
      add(t0, str2, cnt2);
      lwu(tmp2, Address(t0, 0));
      add(t0, str1, cnt1);
      ld(tmp1, Address(t0, 0));
      inflate_lo32(tmp3, tmp2);
      mv(tmp2, tmp3);
      addi(cnt1, cnt1, 8);
      addi(cnt2, cnt2, 4);
    }
    bgez(cnt2, TAIL);

    xorr(tmp3, tmp1, tmp2);
    beqz(tmp3, NEXT_WORD);
    j(DIFFERENCE);
    bind(TAIL);
    xorr(tmp3, tmp1, tmp2);
    bnez(tmp3, DIFFERENCE);
    // Last longword. In the case where length == 4 we compare the
    // same longword twice, but that's still faster than another
    // conditional branch.
    if (str1_isL == str2_isL) { // LL or UU
      ld(tmp1, Address(str1, 0));
      ld(tmp2, Address(str2, 0));
    } else if (isLU) { // LU case
      lwu(tmp1, Address(str1, 0));
      ld(tmp2, Address(str2, 0));
      inflate_lo32(tmp3, tmp1);
      mv(tmp1, tmp3);
    } else { // UL case
      lwu(tmp2, Address(str2, 0));
      ld(tmp1, Address(str1, 0));
      inflate_lo32(tmp3, tmp2);
      mv(tmp2, tmp3);
    }
    bind(TAIL_CHECK);
    xorr(tmp3, tmp1, tmp2);
    beqz(tmp3, DONE);

    // Find the first different characters in the longwords and
    // compute their difference.
    bind(DIFFERENCE);
    ctzc_bit(result, tmp3, isLL); // count zero from lsb to msb
    srl(tmp1, tmp1, result);
    srl(tmp2, tmp2, result);
    if (isLL) {
      andi(tmp1, tmp1, 0xFF);
      andi(tmp2, tmp2, 0xFF);
    } else {
      andi(tmp1, tmp1, 0xFFFF);
      andi(tmp2, tmp2, 0xFFFF);
    }
    subw(result, tmp1, tmp2);
    j(DONE);
  }

  bind(STUB);
  RuntimeAddress stub = NULL;
  switch (ae) {
    case LL:
      stub = RuntimeAddress(StubRoutines::riscv::compare_long_string_LL());
      break;
    case UU:
      stub = RuntimeAddress(StubRoutines::riscv::compare_long_string_UU());
      break;
    case LU:
      stub = RuntimeAddress(StubRoutines::riscv::compare_long_string_LU());
      break;
    case UL:
      stub = RuntimeAddress(StubRoutines::riscv::compare_long_string_UL());
      break;
    default:
      ShouldNotReachHere();
  }
  assert(stub.target() != NULL, "compare_long_string stub has not been generated");
  trampoline_call(stub);
  j(DONE);

  bind(SHORT_STRING);
  // Is the minimum length zero?
  beqz(cnt2, DONE);
  // arrange code to do most branches while loading and loading next characters
  // while comparing previous
  (this->*str1_load_chr)(tmp1, Address(str1, 0), t0);
  addi(str1, str1, str1_chr_size);
  addi(cnt2, cnt2, -1);
  beqz(cnt2, SHORT_LAST_INIT);
  (this->*str2_load_chr)(cnt1, Address(str2, 0), t0);
  addi(str2, str2, str2_chr_size);
  j(SHORT_LOOP_START);
  bind(SHORT_LOOP);
  addi(cnt2, cnt2, -1);
  beqz(cnt2, SHORT_LAST);
  bind(SHORT_LOOP_START);
  (this->*str1_load_chr)(tmp2, Address(str1, 0), t0);
  addi(str1, str1, str1_chr_size);
  (this->*str2_load_chr)(t0, Address(str2, 0), t0);
  addi(str2, str2, str2_chr_size);
  bne(tmp1, cnt1, SHORT_LOOP_TAIL);
  addi(cnt2, cnt2, -1);
  beqz(cnt2, SHORT_LAST2);
  (this->*str1_load_chr)(tmp1, Address(str1, 0), t0);
  addi(str1, str1, str1_chr_size);
  (this->*str2_load_chr)(cnt1, Address(str2, 0), t0);
  addi(str2, str2, str2_chr_size);
  beq(tmp2, t0, SHORT_LOOP);
  subw(result, tmp2, t0);
  j(DONE);
  bind(SHORT_LOOP_TAIL);
  subw(result, tmp1, cnt1);
  j(DONE);
  bind(SHORT_LAST2);
  beq(tmp2, t0, DONE);
  subw(result, tmp2, t0);

  j(DONE);
  bind(SHORT_LAST_INIT);
  (this->*str2_load_chr)(cnt1, Address(str2, 0), t0);
  addi(str2, str2, str2_chr_size);
  bind(SHORT_LAST);
  beq(tmp1, cnt1, DONE);
  subw(result, tmp1, cnt1);

  bind(DONE);

  BLOCK_COMMENT("} string_compare");
}

// 6-argument overload matching AArch64 JDK 8u signature
void MacroAssembler::string_compare(Register str1, Register str2,
                                    Register cnt1, Register cnt2, Register result,
                                    Register tmp1) {
  Label LENGTH_DIFF, DONE, SHORT_LOOP, SHORT_STRING, NEXT_WORD, DIFFERENCE, MIN_READY;

  assert_different_registers(str1, str2, cnt1, cnt2, result, tmp1, t0, t1);

  BLOCK_COMMENT("string_compare (6-arg) {");

  // Compute the minimum of the string lengths (in chars) and save difference in tmp1.
  subw(tmp1, cnt1, cnt2);
  bgt(cnt1, cnt2, MIN_READY);
  mv(cnt2, cnt1);
  bind(MIN_READY);

  // A very short string (< 4 chars)
  li(t0, 4);
  blt(cnt2, t0, SHORT_STRING);

  // Check if the strings start at the same location.
  beq(str1, str2, LENGTH_DIFF);

  // Compare 8-byte longwords (4 UTF-16 chars at a time)
  {
    subiw(cnt2, cnt2, 4); // The last longword is a special case
    slli(cnt2, cnt2, 1);  // Convert remaining char count to byte offset
    add(str1, str1, cnt2);
    add(str2, str2, cnt2);
    sub(cnt2, zr, cnt2);

    bind(NEXT_WORD);
    add(t0, str1, cnt2);
    ld(result, Address(t0, 0));
    add(t0, str2, cnt2);
    ld(cnt1, Address(t0, 0));
    addi(cnt2, cnt2, wordSize);
    xorr(t1, result, cnt1);
    bnez(t1, DIFFERENCE);
    bltz(cnt2, NEXT_WORD);

    // Last longword
    ld(result, Address(str1, 0));
    ld(cnt1, Address(str2, 0));
    xorr(t1, result, cnt1);
    beqz(t1, LENGTH_DIFF);

    bind(DIFFERENCE);
    ctzc_bit(cnt2, t1, false, t0, tmp1);
    srl(result, result, cnt2);
    andi(result, result, 0xFFFF);
    srl(cnt1, cnt1, cnt2);
    andi(cnt1, cnt1, 0xFFFF);
    subw(result, result, cnt1);
    j(DONE);
  }

  bind(SHORT_STRING);
  beqz(cnt2, LENGTH_DIFF);

  bind(SHORT_LOOP);
  lhu(result, Address(str1, 0));
  lhu(cnt1, Address(str2, 0));
  addi(str1, str1, 2);
  addi(str2, str2, 2);
  subw(result, result, cnt1);
  bnez(result, DONE);
  subi(cnt2, cnt2, 1);
  bnez(cnt2, SHORT_LOOP);

  bind(LENGTH_DIFF);
  mv(result, tmp1);

  bind(DONE);
  BLOCK_COMMENT("} string_compare (6-arg)");
}

void MacroAssembler::arrays_equals(Register a1, Register a2, Register tmp3,
                                   Register tmp4, Register tmp5, Register tmp6, Register result,
                                   Register cnt1, int elem_size) {
  Label DONE, SAME, NEXT_DWORD, SHORT, TAIL, TAIL2, IS_TMP5_ZR;
  Register tmp1 = t0;
  Register tmp2 = t1;
  Register cnt2 = tmp2;  // cnt2 only used in array length compare
  Register elem_per_word = tmp6;
  int log_elem_size = exact_log2(elem_size);
  int length_offset = arrayOopDesc::length_offset_in_bytes();
  int base_offset   = arrayOopDesc::base_offset_in_bytes(elem_size == 2 ? T_CHAR : T_BYTE);

  assert(elem_size == 1 || elem_size == 2, "must be char or byte");
  assert_different_registers(a1, a2, result, cnt1, t0, t1, tmp3, tmp4, tmp5, tmp6);
  li(elem_per_word, wordSize / elem_size);

  BLOCK_COMMENT("arrays_equals {");

  // if (a1 == a2), return true
  beq(a1, a2, SAME);

  mv(result, zr);
  beqz(a1, DONE);
  beqz(a2, DONE);
  lwu(cnt1, Address(a1, length_offset));
  lwu(cnt2, Address(a2, length_offset));
  bne(cnt2, cnt1, DONE);
  beqz(cnt1, SAME);

  slli(tmp5, cnt1, 3 + log_elem_size);
  sub(tmp5, zr, tmp5);
  add(a1, a1, base_offset);
  add(a2, a2, base_offset);
  ld(tmp3, Address(a1, 0));
  ld(tmp4, Address(a2, 0));
  ble(cnt1, elem_per_word, SHORT); // short or same

  // Main 16 byte comparison loop with 2 exits
  bind(NEXT_DWORD); {
    ld(tmp1, Address(a1, wordSize));
    ld(tmp2, Address(a2, wordSize));
    sub(cnt1, cnt1, 2 * wordSize / elem_size);
    blez(cnt1, TAIL);
    bne(tmp3, tmp4, DONE);
    ld(tmp3, Address(a1, 2 * wordSize));
    ld(tmp4, Address(a2, 2 * wordSize));
    add(a1, a1, 2 * wordSize);
    add(a2, a2, 2 * wordSize);
    ble(cnt1, elem_per_word, TAIL2);
  } beq(tmp1, tmp2, NEXT_DWORD);
  j(DONE);

  bind(TAIL);
  xorr(tmp4, tmp3, tmp4);
  xorr(tmp2, tmp1, tmp2);
  sll(tmp2, tmp2, tmp5);
  orr(tmp5, tmp4, tmp2);
  j(IS_TMP5_ZR);

  bind(TAIL2);
  bne(tmp1, tmp2, DONE);

  bind(SHORT);
  xorr(tmp4, tmp3, tmp4);
  sll(tmp5, tmp4, tmp5);

  bind(IS_TMP5_ZR);
  bnez(tmp5, DONE);

  bind(SAME);
  li(result, 1);
  // That's it.
  bind(DONE);

  BLOCK_COMMENT("} arrays_equals");
}

// Compare char[] arrays aligned to 4 bytes (4-arg AArch64 JDK 8u compatible signature)
void MacroAssembler::char_arrays_equals(Register ary1, Register ary2,
                                        Register result, Register tmp1) {
  Register cnt1 = t0;
  Register cnt2 = t1;
  Register tmp2 = t1;

  Label SAME, DIFFER, NEXT, TAIL03, TAIL01;

  int length_offset = arrayOopDesc::length_offset_in_bytes();
  int base_offset   = arrayOopDesc::base_offset_in_bytes(T_CHAR);

  assert_different_registers(ary1, ary2, result, tmp1, t0, t1);

  BLOCK_COMMENT("char_arrays_equals {");

  // different until proven equal
  mv(result, zr);

  // same array?
  beq(ary1, ary2, SAME);

  // ne if either null
  beqz(ary1, DIFFER);
  beqz(ary2, DIFFER);

  // lengths ne?
  lwu(cnt1, Address(ary1, length_offset));
  lwu(cnt2, Address(ary2, length_offset));
  bne(cnt1, cnt2, DIFFER);

  addi(ary1, ary1, base_offset);
  addi(ary2, ary2, base_offset);

  subi(cnt1, cnt1, 4);
  bltz(cnt1, TAIL03);

  bind(NEXT);
  ld(tmp1, Address(ary1, 0));
  ld(tmp2, Address(ary2, 0));
  addi(ary1, ary1, 8);
  addi(ary2, ary2, 8);
  subi(cnt1, cnt1, 4);
  bne(tmp1, tmp2, DIFFER);
  bgez(cnt1, NEXT);

  bind(TAIL03);  // 0-3 chars left, cnt1 = #chars left - 4
  andi(tmp1, cnt1, 0b10);
  beqz(tmp1, TAIL01);
  lwu(tmp1, Address(ary1, 0));
  lwu(tmp2, Address(ary2, 0));
  addi(ary1, ary1, 4);
  addi(ary2, ary2, 4);
  bne(tmp1, tmp2, DIFFER);

  bind(TAIL01);  // 0-1 chars left
  andi(tmp1, cnt1, 0b01);
  beqz(tmp1, SAME);
  lhu(tmp1, Address(ary1, 0));
  lhu(tmp2, Address(ary2, 0));
  bne(tmp1, tmp2, DIFFER);

  bind(SAME);
  li(result, 1);
  bind(DIFFER);

  BLOCK_COMMENT("} char_arrays_equals");
}

// Compare Strings
// Note: In JDK 8u, StrEqualsNode passes cnt1 in chars (when elem_size == 2).
// We convert cnt1 to byte count at entry when elem_size == 2.
void MacroAssembler::string_equals(Register a1, Register a2,
                                   Register result, Register cnt1, int elem_size) {
  Label SAME, DONE, SHORT, NEXT_WORD;
  Register tmp1 = t0;
  Register tmp2 = t1;

  assert(elem_size == 1 || elem_size == 2, "must be 2 or 1 byte");
  assert_different_registers(a1, a2, result, cnt1, t0, t1);

  BLOCK_COMMENT("string_equals {");

  mv(result, zr);

  if (elem_size == 2) {
    // Convert char count to byte count for JDK 8u StrEqualsNode
    slli(cnt1, cnt1, 1);
  }

  // Check for short strings, i.e. smaller than wordSize.
  sub(cnt1, cnt1, wordSize);
  bltz(cnt1, SHORT);

  // Check if the strings start at the same location.
  beq(a1, a2, SAME);

  // Main 8 byte comparison loop.
  bind(NEXT_WORD); {
    ld(tmp1, Address(a1, 0));
    add(a1, a1, wordSize);
    ld(tmp2, Address(a2, 0));
    add(a2, a2, wordSize);
    sub(cnt1, cnt1, wordSize);
    bne(tmp1, tmp2, DONE);
  } bgtz(cnt1, NEXT_WORD);

  // Last longword. In the case where length == 4 chars (8 bytes) we compare the
  // same longword twice, but that's still faster than another conditional branch.
  add(tmp1, a1, cnt1);
  ld(tmp1, Address(tmp1, 0));
  add(tmp2, a2, cnt1);
  ld(tmp2, Address(tmp2, 0));
  bne(tmp1, tmp2, DONE);
  j(SAME);

  bind(SHORT);
  Label TAIL03, TAIL01;

  // 0-7 bytes left.
  andi(t0, cnt1, 4);
  beqz(t0, TAIL03);
  {
    lwu(tmp1, Address(a1, 0));
    add(a1, a1, 4);
    lwu(tmp2, Address(a2, 0));
    add(a2, a2, 4);
    bne(tmp1, tmp2, DONE);
  }

  bind(TAIL03);
  // 0-3 bytes left.
  andi(t0, cnt1, 2);
  beqz(t0, TAIL01);
  {
    lhu(tmp1, Address(a1, 0));
    add(a1, a1, 2);
    lhu(tmp2, Address(a2, 0));
    add(a2, a2, 2);
    bne(tmp1, tmp2, DONE);
  }

  bind(TAIL01);
  if (elem_size == 1) { // Only needed when comparing 1-byte elements
    // 0-1 bytes left.
    andi(t0, cnt1, 1);
    beqz(t0, SAME);
    {
      lbu(tmp1, Address(a1, 0));
      lbu(tmp2, Address(a2, 0));
      bne(tmp1, tmp2, DONE);
    }
  }

  // Arrays are equal.
  bind(SAME);
  li(result, 1);

  // That's it.
  bind(DONE);
  BLOCK_COMMENT("} string_equals");
}

// 5-argument Register overload matching AArch64 JDK 8u signature
void MacroAssembler::string_equals(Register str1, Register str2,
                                   Register cnt, Register result,
                                   Register tmp1) {
  string_equals(str1, str2, result, cnt, 2);
}

// Encode char[] to byte[] in ISO_8859_1 (or ASCII when ascii == true)
// Scalar 64-bit SWAR fast path (4 chars / 8 bytes per iteration) + 1-char tail loop
void MacroAssembler::encode_iso_array(Register src, Register dst,
                                      Register len, Register result,
                                      Register tmp1, Register tmp2,
                                      Register tmp3, Register tmp4,
                                      bool ascii) {
  encode_iso_array(src, dst, len, result, tmp1, ascii);
}

void MacroAssembler::encode_iso_array(Register src, Register dst,
                                      Register len, Register result,
                                      Register tmp1, bool ascii) {
  Label DONE, NEXT_4, LOOP_1, NEXT_1;

  assert_different_registers(src, dst, len, result, tmp1, t0, t1);

  BLOCK_COMMENT("encode_iso_array {");

  mv(result, len); // Save initial len
  blez(len, DONE);

  if (!AvoidUnalignedAccesses) {
    li(t0, 4);
    blt(len, t0, LOOP_1);

    uint64_t hi_mask = ascii ? UCONST64(0xff80ff80ff80ff80) : UCONST64(0xff00ff00ff00ff00);
    li(t1, (int64_t)hi_mask);

    bind(NEXT_4);
    ld(tmp1, Address(src, 0));
    andr(t0, tmp1, t1);
    bnez(t0, LOOP_1); // Any char out of ISO-8859-1 / ASCII range -> handle in 1-char loop

    sb(tmp1, Address(dst, 0));
    srli(t0, tmp1, 16);
    sb(t0, Address(dst, 1));
    srli(t0, tmp1, 32);
    sb(t0, Address(dst, 2));
    srli(t0, tmp1, 48);
    sb(t0, Address(dst, 3));

    addi(src, src, 8);
    addi(dst, dst, 4);
    subi(len, len, 4);
    li(t0, 4);
    bge(len, t0, NEXT_4);
  }

  bind(LOOP_1);
  blez(len, DONE);

  bind(NEXT_1);
  lhu(tmp1, Address(src, 0));
  srli(t0, tmp1, ascii ? 7 : 8);
  bnez(t0, DONE);
  sb(tmp1, Address(dst, 0));
  addi(src, src, 2);
  addi(dst, dst, 1);
  subi(len, len, 1);
  bgtz(len, NEXT_1);

  bind(DONE);
  subw(result, result, len); // Return index where we stopped

  BLOCK_COMMENT("} encode_iso_array");
}

// -------------------------------------------------------------
// RVV 1.0 Vectorized String & Array Intrinsics
// -------------------------------------------------------------

void MacroAssembler::element_compare(Register a1, Register a2, Register result, Register cnt, Register tmp1, Register tmp2,
                                     VectorRegister vr1, VectorRegister vr2, VectorRegister vrs, bool islatin, Label &DONE,
                                     Assembler::LMUL lmul) {
  Label loop;
  Assembler::SEW sew = islatin ? Assembler::e8 : Assembler::e16;

  bind(loop);
  vsetvli(tmp1, cnt, sew, lmul);
  vlex_v(vr1, a1, sew);
  vlex_v(vr2, a2, sew);
  vmsne_vv(vrs, vr1, vr2);
  vfirst_m(tmp2, vrs);
  bgez(tmp2, DONE);
  sub(cnt, cnt, tmp1);
  if (!islatin) {
    slli(tmp1, tmp1, 1); // get byte counts
  }
  add(a1, a1, tmp1);
  add(a2, a2, tmp1);
  bnez(cnt, loop);

  mv(result, 1);
}

void MacroAssembler::string_equals_v(Register a1, Register a2, Register result, Register cnt, int elem_size) {
  Label DONE, SAME;
  Register tmp1 = t0;
  Register tmp2 = t1;

  assert(elem_size == 1 || elem_size == 2, "must be 2 or 1 byte");
  assert_different_registers(a1, a2, result, cnt, t0, t1);

  BLOCK_COMMENT("string_equals_v {");

  mv(result, zr);
  beqz(cnt, SAME);
  beq(a1, a2, SAME);

  // Note: In JDK 8u, StrEqualsNode passes cnt in chars (when elem_size == 2),
  // which matches element_compare's element count directly.
  element_compare(a1, a2, result, cnt, tmp1, tmp2, v2, v4, v2, elem_size == 1, DONE, Assembler::m2);
  j(DONE);

  bind(SAME);
  mv(result, 1);

  bind(DONE);
  BLOCK_COMMENT("} string_equals_v");
}

void MacroAssembler::arrays_equals_v(Register a1, Register a2, Register result,
                                     Register cnt1, int elem_size) {
  assert(elem_size == 1 || elem_size == 2, "must be char or byte");
  assert_different_registers(a1, a2, result, cnt1, t0, t1);

  Label DONE, SAME;
  Register tmp1 = t0;
  Register tmp2 = t1;
  Register cnt2 = tmp2;
  int length_offset = arrayOopDesc::length_offset_in_bytes();
  int base_offset = arrayOopDesc::base_offset_in_bytes(elem_size == 2 ? T_CHAR : T_BYTE);

  BLOCK_COMMENT("arrays_equals_v {");

  // if (a1 == a2), return true
  beq(a1, a2, SAME);

  mv(result, zr);
  // if a1 == null or a2 == null, return false
  beqz(a1, DONE);
  beqz(a2, DONE);
  // if (a1.length != a2.length), return false
  lwu(cnt1, Address(a1, length_offset));
  lwu(cnt2, Address(a2, length_offset));
  bne(cnt1, cnt2, DONE);
  beqz(cnt1, SAME);

  addi(a1, a1, base_offset);
  addi(a2, a2, base_offset);

  element_compare(a1, a2, result, cnt1, tmp1, tmp2, v2, v4, v2, elem_size == 1, DONE, Assembler::m2);
  j(DONE);

  bind(SAME);
  mv(result, 1);

  bind(DONE);
  BLOCK_COMMENT("} arrays_equals_v");
}

// Compare strings with RVV (JDK 8u: cnt1 and cnt2 are passed in chars, NOT bytes!)
void MacroAssembler::string_compare_v(Register str1, Register str2,
                                      Register cnt1, Register cnt2, Register result,
                                      Register tmp1, Register tmp2,
                                      int encForm) {
  Label DIFFERENCE, DONE, L, loop;
  bool encLL = encForm == LL;
  bool encLU = encForm == LU;
  bool encUL = encForm == UL;

  bool str1_isL = encLL || encLU;
  bool str2_isL = encLL || encUL;

  BLOCK_COMMENT("string_compare_v {");

  // NOTE (JDK 8u vs JDK 9+): In JDK 8u, StrCompNode passes cnt1 and cnt2
  // directly in characters (char[].length), NOT in bytes! Do NOT shift cnt1/cnt2
  // right by 1 here.

  // Save the difference in result and the minimum of the string lengths in cnt2.
  subw(result, cnt1, cnt2);
  bgt(cnt1, cnt2, L);
  mv(cnt2, cnt1);
  bind(L);

  beqz(cnt2, DONE);
  if (str1_isL == str2_isL) { // LL or UU
    beq(str1, str2, DONE);
    // Use LMUL=m2 (v2, v3, v4, v5) so C2 only needs TEMP v2..v5
    element_compare(str1, str2, zr, cnt2, tmp1, tmp2, v2, v4, v2, encLL, DIFFERENCE, Assembler::m2);
    j(DONE);
  } else { // LU or UL
    Register strL = encLU ? str1 : str2;
    Register strU = encLU ? str2 : str1;
    VectorRegister vstr1 = encLU ? v4 : v2;
    VectorRegister vstr2 = encLU ? v2 : v4;

    bind(loop);
    vsetvli(tmp1, cnt2, Assembler::e8, Assembler::m1);
    vle8_v(vstr1, strL);
    vsetvli(tmp1, cnt2, Assembler::e16, Assembler::m2);
    vzext_vf2(vstr2, vstr1);
    vle16_v(vstr1, strU);
    vmsne_vv(v2, vstr2, vstr1);
    vfirst_m(tmp2, v2);
    bgez(tmp2, DIFFERENCE);
    sub(cnt2, cnt2, tmp1);
    add(strL, strL, tmp1);
    shift_left_add(strU, tmp1, strU, 1, tmp1);
    bnez(cnt2, loop);
    j(DONE);
  }

  bind(DIFFERENCE);
  slli(tmp1, tmp2, 1);
  add(str1, str1, str1_isL ? tmp2 : tmp1);
  add(str2, str2, str2_isL ? tmp2 : tmp1);
  str1_isL ? lbu(tmp1, Address(str1, 0)) : lhu(tmp1, Address(str1, 0));
  str2_isL ? lbu(tmp2, Address(str2, 0)) : lhu(tmp2, Address(str2, 0));
  subw(result, tmp1, tmp2);

  bind(DONE);
  BLOCK_COMMENT("} string_compare_v");
}

void MacroAssembler::encode_iso_array_v(Register src, Register dst,
                                        Register len, Register result,
                                        Register tmp, bool ascii) {
  Label loop, fail, done;

  BLOCK_COMMENT("encode_iso_array_v {");
  mv(result, zr);
  blez(len, done);

  bind(loop);
  mv(tmp, ascii ? 0x7f : 0xff);
  vsetvli(t0, len, Assembler::e16, Assembler::m2);
  vle16_v(v2, src);

  vmsgtu_vx(v1, v2, tmp);
  vfirst_m(tmp, v1);
  vmsbf_m(v0, v1);
  // compress char to byte
  vsetvli(t0, len, Assembler::e8, Assembler::m1);
  vncvt_x_x_w(v1, v2, Assembler::v0_t);
  vse8_v(v1, dst, Assembler::v0_t);

  // fail if char > 0x7f/0xff
  bgez(tmp, fail);
  addw(result, result, t0);
  add(dst, dst, t0);
  sub(len, len, t0);
  shift_left_add(src, t0, src, 1, t0);
  bnez(len, loop);
  j(done);

  bind(fail);
  addw(result, result, tmp);

  bind(done);
  BLOCK_COMMENT("} encode_iso_array_v");
}

void MacroAssembler::string_indexof_char_v(Register str1, Register cnt1,
                                           Register ch, Register result,
                                           Register tmp1, Register tmp2,
                                           bool isL) {
  Label loop, MATCH, NOMATCH, DONE;
  mv(result, zr);
  blez(cnt1, NOMATCH);

  Assembler::SEW sew = isL ? Assembler::e8 : Assembler::e16;
  bind(loop);
  vsetvli(tmp1, cnt1, sew, Assembler::m4);
  vlex_v(v4, str1, sew);
  vmseq_vx(v4, v4, ch);
  vfirst_m(tmp2, v4);
  bgez(tmp2, MATCH); // if equal, return index

  addw(result, result, tmp1);
  sub(cnt1, cnt1, tmp1);
  if (!isL) slli(tmp1, tmp1, 1);
  add(str1, str1, tmp1);
  bnez(cnt1, loop);

  bind(NOMATCH);
  mv(result, -1);
  j(DONE);

  bind(MATCH);
  addw(result, result, tmp2);

  bind(DONE);
}

#ifdef COMPILER2
typedef void (MacroAssembler::*conditional_branch_insn)(Register op1, Register op2, Label& label, bool is_far);
typedef void (MacroAssembler::*float_conditional_branch_insn)(FloatRegister op1, FloatRegister op2, Label& label,
                                                              bool is_far, bool is_unordered);

static conditional_branch_insn conditional_branches[] =
{
  /* SHORT / SIGNED branches */
  (conditional_branch_insn)&MacroAssembler::beq,
  (conditional_branch_insn)&MacroAssembler::bgt,
  NULL, // BoolTest::overflow
  (conditional_branch_insn)&MacroAssembler::blt,
  (conditional_branch_insn)&MacroAssembler::bne,
  (conditional_branch_insn)&MacroAssembler::ble,
  NULL, // BoolTest::no_overflow
  (conditional_branch_insn)&MacroAssembler::bge,

  /* UNSIGNED branches */
  (conditional_branch_insn)&MacroAssembler::beq,
  (conditional_branch_insn)&MacroAssembler::bgtu,
  NULL,
  (conditional_branch_insn)&MacroAssembler::bltu,
  (conditional_branch_insn)&MacroAssembler::bne,
  (conditional_branch_insn)&MacroAssembler::bleu,
  NULL,
  (conditional_branch_insn)&MacroAssembler::bgeu
};

static float_conditional_branch_insn float_conditional_branches[] =
{
  /* FLOAT branches */
  (float_conditional_branch_insn)&MacroAssembler::float_beq,
  (float_conditional_branch_insn)&MacroAssembler::float_bgt,
  NULL,  // BoolTest::overflow
  (float_conditional_branch_insn)&MacroAssembler::float_blt,
  (float_conditional_branch_insn)&MacroAssembler::float_bne,
  (float_conditional_branch_insn)&MacroAssembler::float_ble,
  NULL, // BoolTest::no_overflow
  (float_conditional_branch_insn)&MacroAssembler::float_bge,

  /* DOUBLE branches */
  (float_conditional_branch_insn)&MacroAssembler::double_beq,
  (float_conditional_branch_insn)&MacroAssembler::double_bgt,
  NULL,
  (float_conditional_branch_insn)&MacroAssembler::double_blt,
  (float_conditional_branch_insn)&MacroAssembler::double_bne,
  (float_conditional_branch_insn)&MacroAssembler::double_ble,
  NULL,
  (float_conditional_branch_insn)&MacroAssembler::double_bge
};

void MacroAssembler::cmp_branch(int cmpFlag, Register op1, Register op2, Label& label, bool is_far) {
  assert(cmpFlag >= 0 && cmpFlag < (int)(sizeof(conditional_branches) / sizeof(conditional_branches[0])),
         "invalid conditional branch index");
  (this->*conditional_branches[cmpFlag])(op1, op2, label, is_far);
}

void MacroAssembler::float_cmp_branch(int cmpFlag, FloatRegister op1, FloatRegister op2, Label& label, bool is_far) {
  assert(cmpFlag >= 0 && cmpFlag < (int)(sizeof(float_conditional_branches) / sizeof(float_conditional_branches[0])),
         "invalid float conditional branch index");
  int booltest_flag = cmpFlag & ~(MacroAssembler::double_branch_mask);
  (this->*float_conditional_branches[cmpFlag])(op1, op2, label, is_far,
    (booltest_flag == (BoolTest::ge) || booltest_flag == (BoolTest::gt)) ? false : true);
}

void MacroAssembler::enc_cmpUEqNeLeGt_imm0_branch(int cmpFlag, Register op1, Label& L, bool is_far) {
  switch (cmpFlag) {
    case BoolTest::eq:
    case BoolTest::le:
      beqz(op1, L, is_far);
      break;
    case BoolTest::ne:
    case BoolTest::gt:
      bnez(op1, L, is_far);
      break;
    default:
      ShouldNotReachHere();
  }
}

void MacroAssembler::enc_cmpEqNe_imm0_branch(int cmpFlag, Register op1, Label& L, bool is_far) {
  switch (cmpFlag) {
    case BoolTest::eq:
      beqz(op1, L, is_far);
      break;
    case BoolTest::ne:
      bnez(op1, L, is_far);
      break;
    default:
      ShouldNotReachHere();
  }
}

void MacroAssembler::enc_cmove(int cmpFlag, Register op1, Register op2, Register dst, Register src) {
  if (dst == src) {
    return;
  }
  if (UseZicond) {
    assert_different_registers(dst, src, t0);
    bool is_unsigned = (cmpFlag & unsigned_branch_mask) != 0;
    int cond = cmpFlag & ~unsigned_branch_mask;
    bool move_on_zero = false;
    switch (cond) {
      case BoolTest::eq:
        sub(t0, op1, op2);
        move_on_zero = true;
        break;
      case BoolTest::ne:
        sub(t0, op1, op2);
        move_on_zero = false;
        break;
      case BoolTest::lt:
        is_unsigned ? sltu(t0, op1, op2) : slt(t0, op1, op2);
        move_on_zero = false;
        break;
      case BoolTest::ge:
        is_unsigned ? sltu(t0, op1, op2) : slt(t0, op1, op2);
        move_on_zero = true;
        break;
      case BoolTest::gt:
        is_unsigned ? sltu(t0, op2, op1) : slt(t0, op2, op1);
        move_on_zero = false;
        break;
      case BoolTest::le:
        is_unsigned ? sltu(t0, op2, op1) : slt(t0, op2, op1);
        move_on_zero = true;
        break;
      default:
        ShouldNotReachHere();
    }
    if (move_on_zero) {
      // dst = (t0 == 0) ? src : dst
      czero_eqz(dst, dst, t0);
      czero_nez(t0, src, t0);
      orr(dst, dst, t0);
    } else {
      // dst = (t0 != 0) ? src : dst
      czero_nez(dst, dst, t0);
      czero_eqz(t0, src, t0);
      orr(dst, dst, t0);
    }
    return;
  }
  Label L;
  cmp_branch(cmpFlag ^ (1 << neg_cond_bits), op1, op2, L);
  mv(dst, src);
  bind(L);
}

void MacroAssembler::minmax_FD(FloatRegister dst, FloatRegister src1, FloatRegister src2,
                               bool is_double, bool is_min) {
  assert_different_registers(dst, src1, src2);

  Label Done;
  fsflags(zr);
  if (is_double) {
    is_min ? fmin_d(dst, src1, src2)
           : fmax_d(dst, src1, src2);
    flt_d(zr, src1, src2);
  } else {
    is_min ? fmin_s(dst, src1, src2)
           : fmax_s(dst, src1, src2);
    flt_s(zr, src1, src2);
  }

  frflags(t0);
  beqz(t0, Done);

  is_double ? fadd_d(dst, src1, src2)
            : fadd_s(dst, src1, src2);

  bind(Done);
}
#endif // COMPILER2

void MacroAssembler::mul_add(Register out, Register in, Register offset,
                             Register len, Register k, Register tmp) {
  Label L_tail_loop, L_unroll, L_end;
  mv(tmp, out);
  mv(out, zr);
  blez(len, L_end);
  zero_extend(k, k, 32);
  slliw(t0, offset, LogBytesPerInt);
  add(offset, tmp, t0);
  slliw(t0, len, LogBytesPerInt);
  add(in, in, t0);

  const int unroll = 8;
  li(tmp, unroll);
  blt(len, tmp, L_tail_loop);
  bind(L_unroll);
  for (int i = 0; i < unroll; i++) {
    sub(in, in, BytesPerInt);
    lwu(t0, Address(in, 0));
    mul(t1, t0, k);
    add(t0, t1, out);
    sub(offset, offset, BytesPerInt);
    lwu(t1, Address(offset, 0));
    add(t0, t0, t1);
    sw(t0, Address(offset, 0));
    srli(out, t0, 32);
  }
  subw(len, len, tmp);
  bge(len, tmp, L_unroll);

  bind(L_tail_loop);
  blez(len, L_end);
  sub(in, in, BytesPerInt);
  lwu(t0, Address(in, 0));
  mul(t1, t0, k);
  add(t0, t1, out);
  sub(offset, offset, BytesPerInt);
  lwu(t1, Address(offset, 0));
  add(t0, t0, t1);
  sw(t0, Address(offset, 0));
  srli(out, t0, 32);
  subw(len, len, 1);
  j(L_tail_loop);

  bind(L_end);
}

void MacroAssembler::cad(Register dst, Register src1, Register src2, Register carry) {
  assert_different_registers(dst, carry);
  assert_different_registers(dst, src2);
  add(dst, src1, src2);
  sltu(carry, dst, src2);
}

void MacroAssembler::adc(Register dst, Register src1, Register src2, Register carry) {
  assert_different_registers(dst, carry);
  add(dst, src1, src2);
  add(dst, dst, carry);
}

void MacroAssembler::cadc(Register dst, Register src1, Register src2, Register carry) {
  assert_different_registers(dst, src2);
  adc(dst, src1, src2, carry);
  sltu(carry, dst, src2);
}

void MacroAssembler::add2_with_carry(Register final_dest_hi, Register dest_hi, Register dest_lo,
                                     Register src1, Register src2, Register carry) {
  cad(dest_lo, dest_lo, src1, carry);
  add(dest_hi, dest_hi, carry);
  cad(dest_lo, dest_lo, src2, carry);
  add(final_dest_hi, dest_hi, carry);
}

void MacroAssembler::multiply_32_x_32_loop(Register x, Register xstart, Register x_xstart,
                                           Register y, Register y_idx, Register z,
                                           Register carry, Register product,
                                           Register idx, Register kdx) {
  Label L_first_loop, L_first_loop_exit;
  blez(idx, L_first_loop_exit);

  shadd(t0, xstart, x, t0, LogBytesPerInt);
  lwu(x_xstart, Address(t0, 0));

  bind(L_first_loop);
  subw(idx, idx, 1);
  shadd(t0, idx, y, t0, LogBytesPerInt);
  lwu(y_idx, Address(t0, 0));
  mul(product, x_xstart, y_idx);
  add(product, product, carry);
  srli(carry, product, 32);
  subw(kdx, kdx, 1);
  shadd(t0, kdx, z, t0, LogBytesPerInt);
  sw(product, Address(t0, 0));
  bgtz(idx, L_first_loop);

  bind(L_first_loop_exit);
}

void MacroAssembler::multiply_64_x_64_loop(Register x, Register xstart, Register x_xstart,
                                           Register y, Register y_idx, Register z,
                                           Register carry, Register product,
                                           Register idx, Register kdx) {
  Label L_first_loop, L_first_loop_exit;
  Label L_one_x, L_one_y, L_multiply;

  subw(xstart, xstart, 1);
  bltz(xstart, L_one_x);

  shadd(t0, xstart, x, t0, LogBytesPerInt);
  ld(x_xstart, Address(t0, 0));
  ror_imm(x_xstart, x_xstart, 32);

  bind(L_first_loop);
  subw(idx, idx, 1);
  bltz(idx, L_first_loop_exit);
  subw(idx, idx, 1);
  bltz(idx, L_one_y);

  shadd(t0, idx, y, t0, LogBytesPerInt);
  ld(y_idx, Address(t0, 0));
  ror_imm(y_idx, y_idx, 32);
  bind(L_multiply);

  mulhu(t0, x_xstart, y_idx);
  mul(product, x_xstart, y_idx);
  cad(product, product, carry, t1);
  adc(carry, t0, zr, t1);

  subw(kdx, kdx, 2);
  ror_imm(product, product, 32);
  shadd(t0, kdx, z, t0, LogBytesPerInt);
  sd(product, Address(t0, 0));

  j(L_first_loop);

  bind(L_one_y);
  lwu(y_idx, Address(y, 0));
  j(L_multiply);

  bind(L_one_x);
  lwu(x_xstart, Address(x, 0));
  j(L_first_loop);

  bind(L_first_loop_exit);
}

void MacroAssembler::multiply_128_x_128_loop(Register y, Register z,
                                             Register carry, Register carry2,
                                             Register idx, Register jdx,
                                             Register yz_idx1, Register yz_idx2,
                                             Register tmp, Register tmp3, Register tmp4,
                                             Register tmp6, Register product_hi) {
  Label L_third_loop, L_third_loop_exit, L_post_third_loop_done;

  srliw(jdx, idx, 2);

  bind(L_third_loop);

  subw(jdx, jdx, 1);
  bltz(jdx, L_third_loop_exit);
  subw(idx, idx, 4);

  shadd(t0, idx, y, t0, LogBytesPerInt);
  ld(yz_idx2, Address(t0, 0));
  ld(yz_idx1, Address(t0, wordSize));

  shadd(tmp6, idx, z, t0, LogBytesPerInt);

  ror_imm(yz_idx1, yz_idx1, 32);
  ror_imm(yz_idx2, yz_idx2, 32);

  ld(t1, Address(tmp6, 0));
  ld(t0, Address(tmp6, wordSize));

  mul(tmp3, product_hi, yz_idx1);
  mulhu(tmp4, product_hi, yz_idx1);

  ror_imm(t0, t0, 32, tmp);
  ror_imm(t1, t1, 32, tmp);

  mul(tmp, product_hi, yz_idx2);
  mulhu(carry2, product_hi, yz_idx2);

  cad(tmp3, tmp3, carry, carry);
  adc(tmp4, tmp4, zr, carry);
  cad(tmp3, tmp3, t0, t0);
  cadc(tmp4, tmp4, tmp, t0);
  adc(carry, carry2, zr, t0);
  cad(tmp4, tmp4, t1, carry2);
  adc(carry, carry, zr, carry2);

  ror_imm(tmp3, tmp3, 32);
  ror_imm(tmp4, tmp4, 32);
  sd(tmp4, Address(tmp6, 0));
  sd(tmp3, Address(tmp6, wordSize));

  j(L_third_loop);

  bind(L_third_loop_exit);

  andi(idx, idx, 0x3);
  beqz(idx, L_post_third_loop_done);

  Label L_check_1;
  subw(idx, idx, 2);
  bltz(idx, L_check_1);

  shadd(t0, idx, y, t0, LogBytesPerInt);
  ld(yz_idx1, Address(t0, 0));
  ror_imm(yz_idx1, yz_idx1, 32);

  mul(tmp3, product_hi, yz_idx1);
  mulhu(tmp4, product_hi, yz_idx1);

  shadd(t0, idx, z, t0, LogBytesPerInt);
  ld(yz_idx2, Address(t0, 0));
  ror_imm(yz_idx2, yz_idx2, 32, tmp);

  add2_with_carry(carry, tmp4, tmp3, carry, yz_idx2, tmp);

  ror_imm(tmp3, tmp3, 32, tmp);
  sd(tmp3, Address(t0, 0));

  bind(L_check_1);

  andi(idx, idx, 0x1);
  subw(idx, idx, 1);
  bltz(idx, L_post_third_loop_done);
  shadd(t0, idx, y, t0, LogBytesPerInt);
  lwu(tmp4, Address(t0, 0));
  mul(tmp3, tmp4, product_hi);
  mulhu(carry2, tmp4, product_hi);

  shadd(t0, idx, z, t0, LogBytesPerInt);
  lwu(tmp4, Address(t0, 0));

  add2_with_carry(carry2, carry2, tmp3, tmp4, carry, t0);

  shadd(t0, idx, z, t0, LogBytesPerInt);
  sw(tmp3, Address(t0, 0));

  slli(t0, carry2, 32);
  srli(carry, tmp3, 32);
  orr(carry, carry, t0);

  bind(L_post_third_loop_done);
}

void MacroAssembler::multiply_to_len(Register x, Register xlen, Register y, Register ylen,
                                     Register z, Register zlen,
                                     Register tmp1, Register tmp2, Register tmp3, Register tmp4,
                                     Register tmp5, Register tmp6, Register product_hi) {
  assert_different_registers(x, xlen, y, ylen, z, zlen, tmp1, tmp2, tmp3, tmp4, tmp5, tmp6);

  const Register idx = tmp1;
  const Register kdx = tmp2;
  const Register xstart = tmp3;

  const Register y_idx = tmp4;
  const Register carry = tmp5;
  const Register product = xlen;
  const Register x_xstart = zlen;

  mv(idx, ylen);
  mv(kdx, zlen);
  mv(carry, zr);

  Label L_multiply_64_x_64_loop, L_done;

  subw(xstart, xlen, 1);
  bltz(xstart, L_done);

  const Register jdx = tmp1;

  if (AvoidUnalignedAccesses) {
    orr(t0, xlen, ylen);
    andi(t0, t0, 0x1);
    beqz(t0, L_multiply_64_x_64_loop);

    multiply_32_x_32_loop(x, xstart, x_xstart, y, y_idx, z, carry, product, idx, kdx);
    shadd(t0, xstart, z, t0, LogBytesPerInt);
    sw(carry, Address(t0, 0));

    Label L_second_loop_unaligned;
    bind(L_second_loop_unaligned);
    mv(carry, zr);
    mv(jdx, ylen);
    subw(xstart, xstart, 1);
    bltz(xstart, L_done);
    sub(sp, sp, 2 * wordSize);
    sd(z, Address(sp, 0));
    sd(zr, Address(sp, wordSize));
    shadd(t0, xstart, z, t0, LogBytesPerInt);
    addi(z, t0, 4);
    shadd(t0, xstart, x, t0, LogBytesPerInt);
    lwu(product, Address(t0, 0));
    Label L_third_loop, L_third_loop_exit;

    blez(jdx, L_third_loop_exit);

    bind(L_third_loop);
    subw(jdx, jdx, 1);
    shadd(t0, jdx, y, t0, LogBytesPerInt);
    lwu(t0, Address(t0, 0));
    mul(t1, t0, product);
    add(t0, t1, carry);
    shadd(tmp6, jdx, z, t1, LogBytesPerInt);
    lwu(t1, Address(tmp6, 0));
    add(t0, t0, t1);
    sw(t0, Address(tmp6, 0));
    srli(carry, t0, 32);
    bgtz(jdx, L_third_loop);

    bind(L_third_loop_exit);
    ld(z, Address(sp, 0));
    addi(sp, sp, 2 * wordSize);
    shadd(t0, xstart, z, t0, LogBytesPerInt);
    sw(carry, Address(t0, 0));

    j(L_second_loop_unaligned);
  }

  bind(L_multiply_64_x_64_loop);
  multiply_64_x_64_loop(x, xstart, x_xstart, y, y_idx, z, carry, product, idx, kdx);

  Label L_second_loop_aligned;
  beqz(kdx, L_second_loop_aligned);

  Label L_carry;
  subw(kdx, kdx, 1);
  beqz(kdx, L_carry);

  shadd(t0, kdx, z, t0, LogBytesPerInt);
  sw(carry, Address(t0, 0));
  srli(carry, carry, 32);
  subw(kdx, kdx, 1);

  bind(L_carry);
  shadd(t0, kdx, z, t0, LogBytesPerInt);
  sw(carry, Address(t0, 0));

  bind(L_second_loop_aligned);
  mv(carry, zr);
  mv(jdx, ylen);

  subw(xstart, xstart, 1);
  bltz(xstart, L_done);

  sub(sp, sp, 4 * wordSize);
  sd(z, Address(sp, 0));

  Label L_last_x;
  shadd(t0, xstart, z, t0, LogBytesPerInt);
  addi(z, t0, 4);
  subw(xstart, xstart, 1);
  bltz(xstart, L_last_x);

  shadd(t0, xstart, x, t0, LogBytesPerInt);
  ld(product_hi, Address(t0, 0));
  ror_imm(product_hi, product_hi, 32);

  Label L_third_loop_prologue;
  bind(L_third_loop_prologue);

  sd(ylen, Address(sp, wordSize));
  sd(x, Address(sp, 2 * wordSize));
  sd(xstart, Address(sp, 3 * wordSize));
  multiply_128_x_128_loop(y, z, carry, x, jdx, ylen, product,
                          tmp2, x_xstart, tmp3, tmp4, tmp6, product_hi);
  ld(z, Address(sp, 0));
  ld(ylen, Address(sp, wordSize));
  ld(x, Address(sp, 2 * wordSize));
  ld(xlen, Address(sp, 3 * wordSize));
  addi(sp, sp, 4 * wordSize);

  addiw(tmp3, xlen, 1);
  shadd(t0, tmp3, z, t0, LogBytesPerInt);
  sw(carry, Address(t0, 0));

  subw(tmp3, tmp3, 1);
  bltz(tmp3, L_done);

  srli(carry, carry, 32);
  shadd(t0, tmp3, z, t0, LogBytesPerInt);
  sw(carry, Address(t0, 0));
  j(L_second_loop_aligned);

  bind(L_last_x);
  lwu(product_hi, Address(x, 0));
  j(L_third_loop_prologue);

  bind(L_done);
}

#ifdef COMPILER2
void MacroAssembler::emit_jit_pmu_enter(JitMethodPmuCounters* counters) {
  if (counters == NULL) return;
  NoCompressibleRegion ncr(this);

  const int base_off = in_bytes(JavaThread::pmu_active_sp_offset());
  const int cyc_rel  = in_bytes(JavaThread::pmu_entry_cycles_offset())  - base_off;
  const int ins_rel  = in_bytes(JavaThread::pmu_entry_instret_offset()) - base_off;
  assert(Assembler::is_simm12(cyc_rel) && Assembler::is_simm12(ins_rel), "PMU thread offsets must fit simm12");

  Label L_skip;
  Label L_do_enter;
  // t1 = &xthread->_pmu_active_sp
  li(t1, base_off);
  add(t1, xthread, t1);
  Assembler::ld(t0, t1, 0); // t0 = active_sp
  beqz(t0, L_do_enter);
  // Skip nested recursive call when current frame sp < active_sp
  bltu(sp, t0, L_skip);

  bind(L_do_enter);
  if (!counters->extended_mode() && JitPmuProfiler::csr_available()) {
    Assembler::sd(sp, t1, 0);    // _pmu_active_sp = sp
    fence(0xf, 0xf);             // serialize prior instructions before reading CSRs
    csrr(t0, 0xc00);             // rdcycle -> t0
    csrr(t2, 0xc02);             // rdinstret -> t2
    Assembler::sd(t0, t1, cyc_rel);
    Assembler::sd(t2, t1, ins_rel);
  } else {
    // Extended perf_event_open / fallback path: preserve incoming Java argument registers a0..a7 & fa0..fa7
    addi(sp, sp, -128);
    Assembler::sd(a0, sp, 0);
    Assembler::sd(a1, sp, 8);
    Assembler::sd(a2, sp, 16);
    Assembler::sd(a3, sp, 24);
    Assembler::sd(a4, sp, 32);
    Assembler::sd(a5, sp, 40);
    Assembler::sd(a6, sp, 48);
    Assembler::sd(a7, sp, 56);
    Assembler::fsd(f10, sp, 64);
    Assembler::fsd(f11, sp, 72);
    Assembler::fsd(f12, sp, 80);
    Assembler::fsd(f13, sp, 88);
    Assembler::fsd(f14, sp, 96);
    Assembler::fsd(f15, sp, 104);
    Assembler::fsd(f16, sp, 112);
    Assembler::fsd(f17, sp, 120);

    mv(c_rarg0, xthread);
    addi(c_rarg1, sp, 128);
    movptr(c_rarg2, (intptr_t)counters);
    call(CAST_FROM_FN_PTR(address, JitPmuProfiler::on_enter_ext_C));

    Assembler::ld(a0, sp, 0);
    Assembler::ld(a1, sp, 8);
    Assembler::ld(a2, sp, 16);
    Assembler::ld(a3, sp, 24);
    Assembler::ld(a4, sp, 32);
    Assembler::ld(a5, sp, 40);
    Assembler::ld(a6, sp, 48);
    Assembler::ld(a7, sp, 56);
    Assembler::fld(f10, sp, 64);
    Assembler::fld(f11, sp, 72);
    Assembler::fld(f12, sp, 80);
    Assembler::fld(f13, sp, 88);
    Assembler::fld(f14, sp, 96);
    Assembler::fld(f15, sp, 104);
    Assembler::fld(f16, sp, 112);
    Assembler::fld(f17, sp, 120);
    addi(sp, sp, 128);
  }
  bind(L_skip);
}

void MacroAssembler::emit_jit_pmu_exit(JitMethodPmuCounters* counters) {
  if (counters == NULL) return;
  NoCompressibleRegion ncr(this);

  const int base_off = in_bytes(JavaThread::pmu_active_sp_offset());
  const int cyc_rel  = in_bytes(JavaThread::pmu_entry_cycles_offset())  - base_off;
  const int ins_rel  = in_bytes(JavaThread::pmu_entry_instret_offset()) - base_off;

  Label L_done;
  // t1 = &xthread->_pmu_active_sp
  li(t1, base_off);
  add(t1, xthread, t1);
  Assembler::ld(t0, t1, 0); // t0 = active_sp
  bne(t0, sp, L_done);      // only exit-sample the frame that started this measurement
  Assembler::sd(zr, t1, 0); // clear _pmu_active_sp = 0

  if (!counters->extended_mode() && JitPmuProfiler::csr_available()) {
    fence(0xf, 0xf);
    csrr(t0, 0xc00);                 // end_cycles -> t0
    csrr(t2, 0xc02);                 // end_instret -> t2
    Assembler::ld(t3, t1, cyc_rel);  // start_cycles -> t3
    sub(t0, t0, t3);                 // t0 = delta_cycles
    Assembler::ld(t3, t1, ins_rel);  // start_instret -> t3
    sub(t2, t2, t3);                 // t2 = delta_instret

    movptr(t1, (intptr_t)counters);  // t1 = counters base
    li(t4, 1);

    // Atomic updates on JitMethodPmuCounters:
    addi(t3, t1, in_bytes(JitMethodPmuCounters::total_invocations_offset()));
    amoadd_d(zr, t4, t3);
    addi(t3, t1, in_bytes(JitMethodPmuCounters::total_cycles_offset()));
    amoadd_d(zr, t0, t3);
    addi(t3, t1, in_bytes(JitMethodPmuCounters::total_instructions_offset()));
    amoadd_d(zr, t2, t3);
    addi(t3, t1, in_bytes(JitMethodPmuCounters::max_spike_cycles_offset()));
    amomaxu_d(zr, t0, t3);
    addi(t3, t1, in_bytes(JitMethodPmuCounters::win_cycles_offset()));
    amoadd_d(zr, t0, t3);
    addi(t3, t1, in_bytes(JitMethodPmuCounters::win_instructions_offset()));
    amoadd_d(zr, t2, t3);
    addi(t3, t1, in_bytes(JitMethodPmuCounters::win_invocations_offset()));
    amoadd_d(t4, t4, t3);
    addi(t4, t4, 1);

    Label L_emit_jfr;
    uintx mask = JitPmuProfiler::sample_mask();
    if (mask == 0) {
      j(L_emit_jfr);
    } else {
      li(t3, (int64_t)mask);
      andr(t3, t4, t3);
      beqz(t3, L_emit_jfr);
    }

    julong spike_thresh = JitPmuProfiler::spike_threshold();
    if (spike_thresh > 0) {
      li(t3, (int64_t)spike_thresh);
      bgeu(t0, t3, L_emit_jfr);
    }
    j(L_done);

    bind(L_emit_jfr);
    // Preserve return value registers (a0, fa0) and Rethrow j_rarg0 (a1) across JRT_LEAF C call
    addi(sp, sp, -32);
    Assembler::sd(a0, sp, 0);
    Assembler::sd(a1, sp, 8);
    Assembler::fsd(f10, sp, 16);
    mv(c_rarg0, xthread);
    mv(c_rarg1, t1); // counters
    mv(c_rarg2, t0); // delta_cycles
    mv(c_rarg3, t2); // delta_instret
    call(CAST_FROM_FN_PTR(address, JitPmuProfiler::on_exit_slow_C));
    Assembler::ld(a0, sp, 0);
    Assembler::ld(a1, sp, 8);
    Assembler::fld(f10, sp, 16);
    addi(sp, sp, 32);
  } else {
    // Extended / fallback mode: C helper reads perf_event counters and commits JFR window
    addi(sp, sp, -32);
    Assembler::sd(a0, sp, 0);
    Assembler::sd(a1, sp, 8);
    Assembler::fsd(f10, sp, 16);
    mv(c_rarg0, xthread);
    movptr(c_rarg1, (intptr_t)counters);
    mv(c_rarg2, zr);
    mv(c_rarg3, zr);
    call(CAST_FROM_FN_PTR(address, JitPmuProfiler::on_exit_slow_C));
    Assembler::ld(a0, sp, 0);
    Assembler::ld(a1, sp, 8);
    Assembler::fld(f10, sp, 16);
    addi(sp, sp, 32);
  }
  bind(L_done);
}
#endif // COMPILER2
