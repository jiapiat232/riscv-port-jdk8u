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

#ifndef CPU_RISCV_VM_ASSEMBLER_RISCV_HPP
#define CPU_RISCV_VM_ASSEMBLER_RISCV_HPP

#include "asm/register.hpp"

class Argument VALUE_OBJ_CLASS_SPEC {
 public:
  enum {
    n_int_register_parameters_c   = 8,  // x10..x17 (c_rarg0..c_rarg7)
    n_float_register_parameters_c = 8,  // f10..f17 (c_farg0..c_farg7)

    n_int_register_parameters_j   = 8,
    n_float_register_parameters_j = 8
  };
};

class Address VALUE_OBJ_CLASS_SPEC {
 public:
  enum mode {
    no_mode,
    base_plus_offset,
    literal
  };

 private:
  mode             _mode;
  Register         _base;
  int32_t          _offset;
  address          _target;
  RelocationHolder _rspec;

 public:
  Address() : _mode(no_mode), _base(noreg), _offset(0), _target(NULL), _rspec() {}
  Address(Register base, int32_t offset = 0)
    : _mode(base_plus_offset), _base(base), _offset(offset), _target(NULL), _rspec() {}
#ifdef ASSERT
  Address(Register base, ByteSize disp)
    : _mode(base_plus_offset), _base(base), _offset(in_bytes(disp)), _target(NULL), _rspec() {}
#endif
  Address(address target, const RelocationHolder& rspec)
    : _mode(literal), _base(noreg), _offset(0), _target(target), _rspec(rspec) {}
  Address(address target, relocInfo::relocType rtype = relocInfo::external_word_type);

  mode     getMode() const { return _mode; }
  Register base()    const { return _base; }
  int32_t  offset()  const { return _offset; }
  address  target()  const { return _target; }
  const RelocationHolder& rspec() const { return _rspec; }

  bool is_simm12() const {
    return -2048 <= _offset && _offset <= 2047;
  }
};

// Convenience classes
class RuntimeAddress: public Address {
 public:
  RuntimeAddress(address target) : Address(target, relocInfo::runtime_call_type) {}
  ~RuntimeAddress() {}
};

class OopAddress: public Address {
 public:
  OopAddress(address target) : Address(target, relocInfo::oop_type) {}
  ~OopAddress() {}
};

class ExternalAddress: public Address {
 private:
  static relocInfo::relocType reloc_for_target(address target) {
    return external_word_Relocation::can_be_relocated(target) ? relocInfo::external_word_type : relocInfo::none;
  }

 public:
  ExternalAddress(address target) : Address(target, reloc_for_target(target)) {}
  ~ExternalAddress() {}
};

class InternalAddress: public Address {
 public:
  InternalAddress(address target) : Address(target, relocInfo::internal_word_type) {}
  ~InternalAddress() {}
};

extern const Register g_INTArgReg[Argument::n_int_register_parameters_c];
extern const FloatRegister g_FPArgReg[Argument::n_float_register_parameters_c];

class Assembler : public AbstractAssembler {
 public:
  enum {
    instruction_size = 4,
    compressed_instruction_size = 2
  };

  // The maximum range of a branch (jal) is fixed for the RISCV architecture.
  static const unsigned long branch_range = 1 * M;

  static bool reachable_from_branch_at(address branch, address target) {
    return uabs(target - branch) < branch_range;
  }

  // Immediate validation predicates
  static inline bool is_simm12(intptr_t x) {
    return -2048 <= x && x <= 2047;
  }
  static inline bool is_uimm12(intptr_t x) {
    return 0 <= x && x <= 4095;
  }
  static inline bool is_simm13(intptr_t x) {
    return -4096 <= x && x <= 4095 && ((x & 1) == 0);
  }
  static inline bool is_simm21(intptr_t x) {
    return -1048576 <= x && x <= 1048575 && ((x & 1) == 0);
  }
  static inline bool is_simm32(intptr_t x) {
    return (int32_t)x == x;
  }
  static inline bool is_imm_in_range(int64_t val, int nbits, int shift) {
    int64_t max = (1LL << (nbits - 1)) - 1;
    int64_t min = -(1LL << (nbits - 1));
    int64_t s_val = val >> shift;
    return (val == (s_val << shift)) && (s_val >= min) && (s_val <= max);
  }
  static inline bool is_offset_in_range(int64_t offset, int nbits) {
    if (nbits == 32) {
      return offset >= -((1LL << 31) + (1LL << 11)) && offset < ((1LL << 31) - (1LL << 11));
    }
    return is_imm_in_range(offset, nbits, 0);
  }

  static inline uint32_t extract(uint32_t val, unsigned msb, unsigned lsb) {
    assert(msb >= lsb && msb <= 31, "invalid bit range");
    unsigned nbits = msb - lsb + 1;
    uint32_t mask = (nbits == 32) ? ~0U : ((1U << nbits) - 1);
    uint32_t result = val >> lsb;
    result &= mask;
    return result;
  }

  static inline int32_t sextract(uint32_t val, unsigned msb, unsigned lsb) {
    assert(msb >= lsb && msb <= 31, "invalid bit range");
    int32_t result = val << (31 - msb);
    result >>= (31 - msb + lsb);
    return result;
  }

  static void patch(address a, unsigned msb, unsigned lsb, unsigned val) {
    assert(a != NULL, "null address");
    assert(msb >= lsb && msb <= 31, "invalid bit range");
    unsigned nbits = msb - lsb + 1;
    guarantee(nbits == 32 || val < (1U << nbits), "Field too big for insn");
    unsigned mask = (nbits == 32) ? ~0U : ((1U << nbits) - 1);
    val <<= lsb;
    mask <<= lsb;
    unsigned target = *(unsigned *)a;
    target &= ~mask;
    target |= val;
    *(unsigned *)a = target;
  }

  static void patch(address a, unsigned bit, unsigned val) {
    patch(a, bit, bit, val);
  }

  static void patch_reg(address a, unsigned lsb, Register reg) {
    patch(a, lsb + 4, lsb, reg->encoding_nocheck());
  }

  static void patch_reg(address a, unsigned msb, unsigned lsb, Register reg) {
    patch(a, msb, lsb, reg->encoding_nocheck());
  }

  static void patch_reg(address a, unsigned lsb, FloatRegister reg) {
    patch(a, lsb + 4, lsb, reg->encoding_nocheck());
  }

  // Opcodes according to RISC-V Unprivileged ISA Specification
  enum Opcode {
    LOAD      = 0x03,
    LOAD_FP   = 0x07,
    MISC_MEM  = 0x0f,
    OP_IMM    = 0x13,
    AUIPC     = 0x17,
    OP_IMM_32 = 0x1b,
    STORE     = 0x23,
    STORE_FP  = 0x27,
    AMO       = 0x2f,
    OP        = 0x33,
    LUI       = 0x37,
    OP_32     = 0x3b,
    BRANCH    = 0x63,
    JALR      = 0x67,
    JAL       = 0x6f,
    SYSTEM    = 0x73,
    OP_FP     = 0x53
  };

  enum operand_size { int8, int16, int32, uint32, int64 };
  enum Aqrl { relaxed = 0b00, rl = 0b01, aq = 0b10, aqrl = 0b11 };

  Assembler(CodeBuffer* code) : AbstractAssembler(code) {}

  // Emit 32-bit instruction
  void emit_int32(int32_t x) {
    AbstractAssembler::emit_int32(x);
  }

  // Bitfield instruction encoders
  static inline int32_t encode_r(int funct7, Register rs2, Register rs1, int funct3, Register rd, int opcode) {
    return ((funct7 & 0x7f) << 25) |
           ((rs2->encoding() & 0x1f) << 20) |
           ((rs1->encoding() & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           ((rd->encoding() & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_i(int32_t imm, Register rs1, int funct3, Register rd, int opcode) {
    assert(is_simm12(imm), "immediate out of range for I-type");
    return ((imm & 0xfff) << 20) |
           ((rs1->encoding() & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           ((rd->encoding() & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_s(int32_t imm, Register rs2, Register rs1, int funct3, int opcode) {
    assert(is_simm12(imm), "immediate out of range for S-type");
    return (((imm >> 5) & 0x7f) << 25) |
           ((rs2->encoding() & 0x1f) << 20) |
           ((rs1->encoding() & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           ((imm & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_b(int32_t imm, Register rs2, Register rs1, int funct3, int opcode) {
    assert(is_simm13(imm), "offset out of range for B-type");
    return (((imm >> 12) & 0x1) << 31) |
           (((imm >> 5) & 0x3f) << 25) |
           ((rs2->encoding() & 0x1f) << 20) |
           ((rs1->encoding() & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           (((imm >> 1) & 0xf) << 8) |
           (((imm >> 11) & 0x1) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_u(int32_t imm, Register rd, int opcode) {
    return (imm & 0xfffff000) |
           ((rd->encoding() & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_j(int32_t imm, Register rd, int opcode) {
    assert(is_simm21(imm), "offset out of range for J-type");
    return (((imm >> 20) & 0x1) << 31) |
           (((imm >> 1) & 0x3ff) << 21) |
           (((imm >> 11) & 0x1) << 20) |
           (((imm >> 12) & 0xff) << 12) |
           ((rd->encoding() & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  // Floating-point encoders
  static inline int32_t encode_r_fp(int funct7, FloatRegister rs2, FloatRegister rs1, int funct3, FloatRegister rd, int opcode) {
    return ((funct7 & 0x7f) << 25) |
           (((rs2 == fnoreg ? 0 : rs2->encoding()) & 0x1f) << 20) |
           (((rs1 == fnoreg ? 0 : rs1->encoding()) & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           (((rd == fnoreg ? 0 : rd->encoding()) & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_i_fp(int32_t imm, Register rs1, int funct3, FloatRegister rd, int opcode) {
    assert(is_simm12(imm), "immediate out of range for FP I-type");
    return ((imm & 0xfff) << 20) |
           ((rs1->encoding() & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           ((rd->encoding() & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_s_fp(int32_t imm, FloatRegister rs2, Register rs1, int funct3, int opcode) {
    assert(is_simm12(imm), "immediate out of range for FP S-type");
    return (((imm >> 5) & 0x7f) << 25) |
           ((rs2->encoding() & 0x1f) << 20) |
           ((rs1->encoding() & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           ((imm & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_r_fp_to_gpr(int funct7, FloatRegister rs2, FloatRegister rs1, int funct3, Register rd, int opcode) {
    return ((funct7 & 0x7f) << 25) |
           (((rs2 == fnoreg ? 0 : rs2->encoding()) & 0x1f) << 20) |
           (((rs1 == fnoreg ? 0 : rs1->encoding()) & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           (((rd == noreg ? 0 : rd->encoding()) & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  static inline int32_t encode_r_gpr_to_fp(int funct7, Register rs2, Register rs1, int funct3, FloatRegister rd, int opcode) {
    return ((funct7 & 0x7f) << 25) |
           (((rs2 == noreg ? 0 : rs2->encoding()) & 0x1f) << 20) |
           (((rs1 == noreg ? 0 : rs1->encoding()) & 0x1f) << 15) |
           ((funct3 & 0x7) << 12) |
           (((rd == fnoreg ? 0 : rd->encoding()) & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  // -------------------------------------------------------------
  // RV64I Integer Computational Instructions (R-Type)
  // -------------------------------------------------------------
  void add(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b000, rd, OP)); }
  void sub(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0100000, rs2, rs1, 0b000, rd, OP)); }
  void sll(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b001, rd, OP)); }
  void slt(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b010, rd, OP)); }
  void sltu(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b011, rd, OP)); }
  void xorr(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b100, rd, OP)); }
  void srl(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b101, rd, OP)); }
  void sra(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0100000, rs2, rs1, 0b101, rd, OP)); }
  void orr(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b110, rd, OP)); }
  void andr(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b111, rd, OP)); }

  // 32-bit Word variants in RV64
  void addw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b000, rd, OP_32)); }
  void subw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0100000, rs2, rs1, 0b000, rd, OP_32)); }
  void sllw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b001, rd, OP_32)); }
  void srlw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b101, rd, OP_32)); }
  void sraw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0100000, rs2, rs1, 0b101, rd, OP_32)); }

  // -------------------------------------------------------------
  // RV64I Integer Computational Instructions (I-Type)
  // -------------------------------------------------------------
  void addi(Register rd, Register rs1, int32_t imm)  { emit_int32(encode_i(imm, rs1, 0b000, rd, OP_IMM)); }
  void slti(Register rd, Register rs1, int32_t imm)  { emit_int32(encode_i(imm, rs1, 0b010, rd, OP_IMM)); }
  void sltiu(Register rd, Register rs1, int32_t imm) { emit_int32(encode_i(imm, rs1, 0b011, rd, OP_IMM)); }
  void xori(Register rd, Register rs1, int32_t imm)  { emit_int32(encode_i(imm, rs1, 0b100, rd, OP_IMM)); }
  void ori(Register rd, Register rs1, int32_t imm)   { emit_int32(encode_i(imm, rs1, 0b110, rd, OP_IMM)); }
  void andi(Register rd, Register rs1, int32_t imm)  { emit_int32(encode_i(imm, rs1, 0b111, rd, OP_IMM)); }

  void slli(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x3f) == 0, "shift amount out of range for 64-bit slli");
    emit_int32(((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void srli(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x3f) == 0, "shift amount out of range for 64-bit srli");
    emit_int32(((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void srai(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x3f) == 0, "shift amount out of range for 64-bit srai");
    emit_int32((0b010000 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }

  // 32-bit Word variants (I-Type)
  void addiw(Register rd, Register rs1, int32_t imm) { emit_int32(encode_i(imm, rs1, 0b000, rd, OP_IMM_32)); }
  void slliw(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x1f) == 0, "shift amount out of range for slliw");
    emit_int32(((shamt & 0x1f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM_32);
  }
  void srliw(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x1f) == 0, "shift amount out of range for srliw");
    emit_int32(((shamt & 0x1f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM_32);
  }
  void sraiw(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x1f) == 0, "shift amount out of range for sraiw");
    emit_int32((0b0100000 << 25) | ((shamt & 0x1f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM_32);
  }

  // -------------------------------------------------------------
  // RV64I Load and Store Instructions
  // -------------------------------------------------------------
  void lb(Register rd, Register rs1, int32_t offset = 0)  { emit_int32(encode_i(offset, rs1, 0b000, rd, LOAD)); }
  void lh(Register rd, Register rs1, int32_t offset = 0)  { emit_int32(encode_i(offset, rs1, 0b001, rd, LOAD)); }
  void lw(Register rd, Register rs1, int32_t offset = 0)  { emit_int32(encode_i(offset, rs1, 0b010, rd, LOAD)); }
  void ld(Register rd, Register rs1, int32_t offset = 0)  { emit_int32(encode_i(offset, rs1, 0b011, rd, LOAD)); }
  void lbu(Register rd, Register rs1, int32_t offset = 0) { emit_int32(encode_i(offset, rs1, 0b100, rd, LOAD)); }
  void lhu(Register rd, Register rs1, int32_t offset = 0) { emit_int32(encode_i(offset, rs1, 0b101, rd, LOAD)); }
  void lwu(Register rd, Register rs1, int32_t offset = 0) { emit_int32(encode_i(offset, rs1, 0b110, rd, LOAD)); }

  void sb(Register rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s(offset, rs2, rs1, 0b000, STORE)); }
  void sh(Register rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s(offset, rs2, rs1, 0b001, STORE)); }
  void sw(Register rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s(offset, rs2, rs1, 0b010, STORE)); }
  void sd(Register rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s(offset, rs2, rs1, 0b011, STORE)); }

  // -------------------------------------------------------------
  // RV64I Branches and Jumps
  // -------------------------------------------------------------
  void beq(Register rs1, Register rs2, int32_t offset)  { emit_int32(encode_b(offset, rs2, rs1, 0b000, BRANCH)); }
  void bne(Register rs1, Register rs2, int32_t offset)  { emit_int32(encode_b(offset, rs2, rs1, 0b001, BRANCH)); }
  void blt(Register rs1, Register rs2, int32_t offset)  { emit_int32(encode_b(offset, rs2, rs1, 0b100, BRANCH)); }
  void bge(Register rs1, Register rs2, int32_t offset)  { emit_int32(encode_b(offset, rs2, rs1, 0b101, BRANCH)); }
  void bltu(Register rs1, Register rs2, int32_t offset) { emit_int32(encode_b(offset, rs2, rs1, 0b110, BRANCH)); }
  void bgeu(Register rs1, Register rs2, int32_t offset) { emit_int32(encode_b(offset, rs2, rs1, 0b111, BRANCH)); }

  void lui(Register rd, int32_t imm20)   { emit_int32(encode_u(imm20, rd, LUI)); }
  void auipc(Register rd, int32_t imm20) { emit_int32(encode_u(imm20, rd, AUIPC)); }
  void jal(Register rd, int32_t offset)  { emit_int32(encode_j(offset, rd, JAL)); }
  void jalr(Register rd, Register rs1, int32_t offset = 0) { emit_int32(encode_i(offset, rs1, 0b000, rd, JALR)); }

  // -------------------------------------------------------------
  // RV64M Standard Extension (Multiply and Divide)
  // -------------------------------------------------------------
  void mul(Register rd, Register rs1, Register rs2)    { emit_int32(encode_r(0b0000001, rs2, rs1, 0b000, rd, OP)); }
  void mulh(Register rd, Register rs1, Register rs2)   { emit_int32(encode_r(0b0000001, rs2, rs1, 0b001, rd, OP)); }
  void mulhsu(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000001, rs2, rs1, 0b010, rd, OP)); }
  void mulhu(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000001, rs2, rs1, 0b011, rd, OP)); }
  void div(Register rd, Register rs1, Register rs2)    { emit_int32(encode_r(0b0000001, rs2, rs1, 0b100, rd, OP)); }
  void divu(Register rd, Register rs1, Register rs2)   { emit_int32(encode_r(0b0000001, rs2, rs1, 0b101, rd, OP)); }
  void rem(Register rd, Register rs1, Register rs2)    { emit_int32(encode_r(0b0000001, rs2, rs1, 0b110, rd, OP)); }
  void remu(Register rd, Register rs1, Register rs2)   { emit_int32(encode_r(0b0000001, rs2, rs1, 0b111, rd, OP)); }

  void mulw(Register rd, Register rs1, Register rs2)   { emit_int32(encode_r(0b0000001, rs2, rs1, 0b000, rd, OP_32)); }
  void divw(Register rd, Register rs1, Register rs2)   { emit_int32(encode_r(0b0000001, rs2, rs1, 0b100, rd, OP_32)); }
  void divuw(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000001, rs2, rs1, 0b101, rd, OP_32)); }
  void remw(Register rd, Register rs1, Register rs2)   { emit_int32(encode_r(0b0000001, rs2, rs1, 0b110, rd, OP_32)); }
  void remuw(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000001, rs2, rs1, 0b111, rd, OP_32)); }

  // -------------------------------------------------------------
  // RV64A Standard Extension (Atomic Operations)
  // -------------------------------------------------------------
  void lr_w(Register rd, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00010 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, zr, rs1, 0b010, rd, AMO));
  }
  void sc_w(Register rd, Register rs2, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00011 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, rs2, rs1, 0b010, rd, AMO));
  }
  void amoadd_w(Register rd, Register rs2, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00000 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, rs2, rs1, 0b010, rd, AMO));
  }
  void amoswap_w(Register rd, Register rs2, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00001 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, rs2, rs1, 0b010, rd, AMO));
  }

  void lr_d(Register rd, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00010 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, zr, rs1, 0b011, rd, AMO));
  }
  void sc_d(Register rd, Register rs2, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00011 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, rs2, rs1, 0b011, rd, AMO));
  }
  void amoadd_d(Register rd, Register rs2, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00000 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, rs2, rs1, 0b011, rd, AMO));
  }
  void amoswap_d(Register rd, Register rs2, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b00001 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
    emit_int32(encode_r(funct7, rs2, rs1, 0b011, rd, AMO));
  }

  // -------------------------------------------------------------
  // System and Memory Ordering Instructions
  // -------------------------------------------------------------
  void fence(uint32_t pred = 0xf, uint32_t succ = 0xf) {
    emit_int32(((pred & 0xf) << 24) | ((succ & 0xf) << 20) | (0b000 << 12) | MISC_MEM);
  }
  void fence_i() {
    emit_int32((0b001 << 12) | MISC_MEM);
  }
  void ecall()  { emit_int32((0b000 << 12) | SYSTEM); }
  void ebreak() { emit_int32((1 << 20) | (0b000 << 12) | SYSTEM); }

  void csrrw(Register rd, unsigned csr, Register rs1) {
    emit_int32(((csr & 0xfff) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | SYSTEM);
  }
  void csrrs(Register rd, unsigned csr, Register rs1) {
    emit_int32(((csr & 0xfff) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b010 << 12) | ((rd->encoding() & 0x1f) << 7) | SYSTEM);
  }
  void csrrc(Register rd, unsigned csr, Register rs1) {
    emit_int32(((csr & 0xfff) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b011 << 12) | ((rd->encoding() & 0x1f) << 7) | SYSTEM);
  }
  void csrrwi(Register rd, unsigned csr, unsigned uimm) {
    emit_int32(((csr & 0xfff) << 20) | ((uimm & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | SYSTEM);
  }
  void csrrsi(Register rd, unsigned csr, unsigned uimm) {
    emit_int32(((csr & 0xfff) << 20) | ((uimm & 0x1f) << 15) | (0b110 << 12) | ((rd->encoding() & 0x1f) << 7) | SYSTEM);
  }
  void csrrci(Register rd, unsigned csr, unsigned uimm) {
    emit_int32(((csr & 0xfff) << 20) | ((uimm & 0x1f) << 15) | (0b111 << 12) | ((rd->encoding() & 0x1f) << 7) | SYSTEM);
  }
  void frflags(Register rd)                { csrrs(rd, 0x001, zr); }
  void fsflags(Register rd, Register rs)   { csrrw(rd, 0x001, rs); }
  void fsflags(Register rs)                { csrrw(zr, 0x001, rs); }
  void fsflagsi(Register rd, unsigned imm) { csrrwi(rd, 0x001, imm); }
  void fsflagsi(unsigned imm)              { csrrwi(zr, 0x001, imm); }

  // -------------------------------------------------------------
  // RV64F and RV64D Floating-Point Standard Extension
  // -------------------------------------------------------------
  void flw(FloatRegister rd, Register rs1, int32_t offset = 0)  { emit_int32(encode_i_fp(offset, rs1, 0b010, rd, LOAD_FP)); }
  void fld(FloatRegister rd, Register rs1, int32_t offset = 0)  { emit_int32(encode_i_fp(offset, rs1, 0b011, rd, LOAD_FP)); }
  void fsw(FloatRegister rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s_fp(offset, rs2, rs1, 0b010, STORE_FP)); }
  void fsd(FloatRegister rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s_fp(offset, rs2, rs1, 0b011, STORE_FP)); }

  void fadd_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000000, rs2, rs1, 0b111, rd, OP_FP)); }
  void fsub_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000100, rs2, rs1, 0b111, rd, OP_FP)); }
  void fmul_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001000, rs2, rs1, 0b111, rd, OP_FP)); }
  void fdiv_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001100, rs2, rs1, 0b111, rd, OP_FP)); }

  void fadd_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000001, rs2, rs1, 0b111, rd, OP_FP)); }
  void fsub_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000101, rs2, rs1, 0b111, rd, OP_FP)); }
  void fmul_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001001, rs2, rs1, 0b111, rd, OP_FP)); }
  void fdiv_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001101, rs2, rs1, 0b111, rd, OP_FP)); }

  void fsqrt_s(FloatRegister rd, FloatRegister rs1) { emit_int32(encode_r_fp(0b0101100, fnoreg, rs1, 0b111, rd, OP_FP)); }
  void fsqrt_d(FloatRegister rd, FloatRegister rs1) { emit_int32(encode_r_fp(0b0101101, fnoreg, rs1, 0b111, rd, OP_FP)); }

  void fsgnj_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2)  { emit_int32(encode_r_fp(0b0010000, rs2, rs1, 0b000, rd, OP_FP)); }
  void fsgnjn_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0010000, rs2, rs1, 0b001, rd, OP_FP)); }
  void fsgnjx_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0010000, rs2, rs1, 0b010, rd, OP_FP)); }

  void fsgnj_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2)  { emit_int32(encode_r_fp(0b0010001, rs2, rs1, 0b000, rd, OP_FP)); }
  void fsgnjn_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0010001, rs2, rs1, 0b001, rd, OP_FP)); }
  void fsgnjx_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0010001, rs2, rs1, 0b010, rd, OP_FP)); }

  void fmin_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2)   { emit_int32(encode_r_fp(0b0010100, rs2, rs1, 0b000, rd, OP_FP)); }
  void fmax_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2)   { emit_int32(encode_r_fp(0b0010100, rs2, rs1, 0b001, rd, OP_FP)); }
  void fmin_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2)   { emit_int32(encode_r_fp(0b0010101, rs2, rs1, 0b000, rd, OP_FP)); }
  void fmax_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2)   { emit_int32(encode_r_fp(0b0010101, rs2, rs1, 0b001, rd, OP_FP)); }

  // Floating-point moves between GPR and FPR
  void fmv_w_x(FloatRegister rd, Register rs1) { emit_int32(encode_r_gpr_to_fp(0b1111000, noreg, rs1, 0b000, rd, OP_FP)); }
  void fmv_x_w(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1110000, fnoreg, rs1, 0b000, rd, OP_FP)); }
  void fmv_d_x(FloatRegister rd, Register rs1) { emit_int32(encode_r_gpr_to_fp(0b1111001, noreg, rs1, 0b000, rd, OP_FP)); }
  void fmv_x_d(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1110001, fnoreg, rs1, 0b000, rd, OP_FP)); }

  // Floating-point conversions
  void fcvt_s_w(FloatRegister rd, Register rs1) { emit_int32(encode_r_gpr_to_fp(0b1101000, noreg, rs1, 0b111, rd, OP_FP)); }
  void fcvt_s_l(FloatRegister rd, Register rs1) { emit_int32(encode_r_gpr_to_fp(0b1101000, as_Register(2), rs1, 0b111, rd, OP_FP)); }
  void fcvt_w_s(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1100000, fnoreg, rs1, 0b001, rd, OP_FP)); }
  void fcvt_l_s(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1100000, as_FloatRegister(2), rs1, 0b001, rd, OP_FP)); }
  void fcvt_d_w(FloatRegister rd, Register rs1) { emit_int32(encode_r_gpr_to_fp(0b1101001, noreg, rs1, 0b111, rd, OP_FP)); }
  void fcvt_d_l(FloatRegister rd, Register rs1) { emit_int32(encode_r_gpr_to_fp(0b1101001, as_Register(2), rs1, 0b111, rd, OP_FP)); }
  void fcvt_w_d(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1100001, fnoreg, rs1, 0b001, rd, OP_FP)); }
  void fcvt_l_d(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1100001, as_FloatRegister(2), rs1, 0b001, rd, OP_FP)); }
  void fcvt_d_s(FloatRegister rd, FloatRegister rs1) { emit_int32(encode_r_fp(0b0100001, fnoreg, rs1, 0b111, rd, OP_FP)); }
  void fcvt_s_d(FloatRegister rd, FloatRegister rs1) { emit_int32(encode_r_fp(0b0100000, as_FloatRegister(1), rs1, 0b111, rd, OP_FP)); }

  // Floating-point comparisons
  void feq_s(Register rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp_to_gpr(0b1010000, rs2, rs1, 0b010, rd, OP_FP)); }
  void flt_s(Register rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp_to_gpr(0b1010000, rs2, rs1, 0b001, rd, OP_FP)); }
  void fle_s(Register rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp_to_gpr(0b1010000, rs2, rs1, 0b000, rd, OP_FP)); }
  void feq_d(Register rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp_to_gpr(0b1010001, rs2, rs1, 0b010, rd, OP_FP)); }
  void flt_d(Register rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp_to_gpr(0b1010001, rs2, rs1, 0b001, rd, OP_FP)); }
  void fle_d(Register rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp_to_gpr(0b1010001, rs2, rs1, 0b000, rd, OP_FP)); }

  void fclass_s(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1110000, fnoreg, rs1, 0b001, rd, OP_FP)); }
  void fclass_d(Register rd, FloatRegister rs1) { emit_int32(encode_r_fp_to_gpr(0b1110001, fnoreg, rs1, 0b001, rd, OP_FP)); }

  // -------------------------------------------------------------
  // RV64Zba Standard Extension (Address Generation Instructions)
  // -------------------------------------------------------------
  void add_uw(Register rd, Register rs1, Register rs2)    { emit_int32(encode_r(0b0000100, rs2, rs1, 0b000, rd, OP_32)); }
  void sh1add(Register rd, Register rs1, Register rs2)    { emit_int32(encode_r(0b0010000, rs2, rs1, 0b010, rd, OP)); }
  void sh2add(Register rd, Register rs1, Register rs2)    { emit_int32(encode_r(0b0010000, rs2, rs1, 0b100, rd, OP)); }
  void sh3add(Register rd, Register rs1, Register rs2)    { emit_int32(encode_r(0b0010000, rs2, rs1, 0b110, rd, OP)); }
  void sh1add_uw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0010000, rs2, rs1, 0b010, rd, OP_32)); }
  void sh2add_uw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0010000, rs2, rs1, 0b100, rd, OP_32)); }
  void sh3add_uw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0010000, rs2, rs1, 0b110, rd, OP_32)); }
  void slli_uw(Register rd, Register rs1, uint32_t shamt) {
    assert(shamt < 64, "shamt out of range");
    emit_int32((0b000010 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM_32);
  }

  // -------------------------------------------------------------
  // RV64Zbb Standard Extension (Basic Bit-Manipulation)
  // -------------------------------------------------------------
  void andn(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0100000, rs2, rs1, 0b111, rd, OP)); }
  void orn(Register rd, Register rs1, Register rs2)       { emit_int32(encode_r(0b0100000, rs2, rs1, 0b110, rd, OP)); }
  void xnor(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0100000, rs2, rs1, 0b100, rd, OP)); }

  void clz(Register rd, Register rs1)                     { emit_int32(encode_i(0b011000000000, rs1, 0b001, rd, OP_IMM)); }
  void clzw(Register rd, Register rs1)                    { emit_int32(encode_i(0b011000000000, rs1, 0b001, rd, OP_IMM_32)); }
  void ctz(Register rd, Register rs1)                     { emit_int32(encode_i(0b011000000001, rs1, 0b001, rd, OP_IMM)); }
  void ctzw(Register rd, Register rs1)                    { emit_int32(encode_i(0b011000000001, rs1, 0b001, rd, OP_IMM_32)); }
  void cpop(Register rd, Register rs1)                    { emit_int32(encode_i(0b011000000010, rs1, 0b001, rd, OP_IMM)); }
  void cpopw(Register rd, Register rs1)                   { emit_int32(encode_i(0b011000000010, rs1, 0b001, rd, OP_IMM_32)); }

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
  void min(Register rd, Register rs1, Register rs2)       { emit_int32(encode_r(0b0000101, rs2, rs1, 0b100, rd, OP)); }
  void max(Register rd, Register rs1, Register rs2)       { emit_int32(encode_r(0b0000101, rs2, rs1, 0b110, rd, OP)); }
  void minu(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0000101, rs2, rs1, 0b101, rd, OP)); }
  void maxu(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0000101, rs2, rs1, 0b111, rd, OP)); }

  void sext_b(Register rd, Register rs1)                  { emit_int32(encode_i(0b011000000100, rs1, 0b001, rd, OP_IMM)); }
  void sext_h(Register rd, Register rs1)                  { emit_int32(encode_i(0b011000000101, rs1, 0b001, rd, OP_IMM)); }
  void zext_h(Register rd, Register rs1)                  { emit_int32(encode_i(0b000010000000, rs1, 0b100, rd, OP_32)); }

  void rol(Register rd, Register rs1, Register rs2)       { emit_int32(encode_r(0b0110000, rs2, rs1, 0b001, rd, OP)); }
  void rolw(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0110000, rs2, rs1, 0b001, rd, OP_32)); }
  void ror(Register rd, Register rs1, Register rs2)       { emit_int32(encode_r(0b0110000, rs2, rs1, 0b101, rd, OP)); }
  void rorw(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0110000, rs2, rs1, 0b101, rd, OP_32)); }
  void rori(Register rd, Register rs1, uint32_t shamt) {
    assert(shamt < 64, "shamt out of range");
    emit_int32((0b011000 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void roriw(Register rd, Register rs1, uint32_t shamt) {
    assert(shamt < 32, "shamt out of range");
    emit_int32((0b0110000 << 25) | ((shamt & 0x1f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM_32);
  }

  void orc_b(Register rd, Register rs1)                   { emit_int32(encode_i(0b001010000111, rs1, 0b101, rd, OP_IMM)); }
  void rev8(Register rd, Register rs1)                    { emit_int32(encode_i(0b011010111000, rs1, 0b101, rd, OP_IMM)); }

  // -------------------------------------------------------------
  // RV64Zbs Standard Extension (Single-Bit Instructions)
  // -------------------------------------------------------------
  void bclr(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0100100, rs2, rs1, 0b001, rd, OP)); }
  void bclri(Register rd, Register rs1, uint32_t shamt) {
    assert(shamt < 64, "shamt out of range");
    emit_int32((0b010010 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void bext(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0100100, rs2, rs1, 0b101, rd, OP)); }
  void bexti(Register rd, Register rs1, uint32_t shamt) {
    assert(shamt < 64, "shamt out of range");
    emit_int32((0b010010 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void binv(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0110100, rs2, rs1, 0b001, rd, OP)); }
  void binvi(Register rd, Register rs1, uint32_t shamt) {
    assert(shamt < 64, "shamt out of range");
    emit_int32((0b011010 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void bset(Register rd, Register rs1, Register rs2)      { emit_int32(encode_r(0b0010100, rs2, rs1, 0b001, rd, OP)); }
  void bseti(Register rd, Register rs1, uint32_t shamt) {
    assert(shamt < 64, "shamt out of range");
    emit_int32((0b001010 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }

  // -------------------------------------------------------------
  // RV64Zicond Standard Extension (Integer Conditional Operations)
  // -------------------------------------------------------------
  void czero_eqz(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000111, rs2, rs1, 0b101, rd, OP)); }
  void czero_nez(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000111, rs2, rs1, 0b111, rd, OP)); }

  // -------------------------------------------------------------
  // Standard Pseudo Instructions
  // -------------------------------------------------------------
  void nop()                           { addi(zr, zr, 0); }
  void mv(Register rd, Register rs)    { addi(rd, rs, 0); }
  void notr(Register rd, Register rs)  { xori(rd, rs, -1); }
  void neg(Register rd, Register rs)   { sub(rd, zr, rs); }
  void negw(Register rd, Register rs)  { subw(rd, zr, rs); }
  void sext_w(Register rd, Register rs) { addiw(rd, rs, 0); }
  void zext_b(Register rd, Register rs) { andi(rd, rs, 0xff); }
  void zext_w(Register rd, Register rs) {
    if (UseZba) {
      add_uw(rd, rs, zr);
    } else {
      slli(rd, rs, 32);
      srli(rd, rd, 32);
    }
  }
  void seqz(Register rd, Register rs)   { sltiu(rd, rs, 1); }
  void snez(Register rd, Register rs)   { sltu(rd, zr, rs); }
  void sltz(Register rd, Register rs)   { slt(rd, rs, zr); }
  void sgtz(Register rd, Register rs)   { slt(rd, zr, rs); }
  void subi(Register rd, Register rs, int32_t imm) { addi(rd, rs, -imm); }
  void j(int32_t offset)               { jal(zr, offset); }
  void jr(Register rs)                 { jalr(zr, rs, 0); }
  void jalr(Register rs)               { jalr(ra, rs, 0); }
  void ret()                           { jalr(zr, ra, 0); }

  void fmv_s(FloatRegister rd, FloatRegister rs) { if (rd != rs) fsgnj_s(rd, rs, rs); }
  void fabs_s(FloatRegister rd, FloatRegister rs) { fsgnjx_s(rd, rs, rs); }
  void fneg_s(FloatRegister rd, FloatRegister rs) { fsgnjn_s(rd, rs, rs); }

  void fmv_d(FloatRegister rd, FloatRegister rs) { if (rd != rs) fsgnj_d(rd, rs, rs); }
  void fabs_d(FloatRegister rd, FloatRegister rs) { fsgnjx_d(rd, rs, rs); }
  void fneg_d(FloatRegister rd, FloatRegister rs) { fsgnjn_d(rd, rs, rs); }

  void li32(Register rd, int32_t imm) {
    int64_t upper = imm, lower = imm;
    lower = (imm << 20) >> 20;
    upper -= lower;
    upper = (int32_t)upper;
    lui(rd, upper);
    addiw(rd, rd, lower);
  }

  void ifence() {
    fence_i();
    if (UseConservativeFence) {
      fence(0xf, 0xf);
    }
  }

  static inline bool operand_valid_for_add_immediate(int64_t imm) {
    return is_simm12(imm);
  }

  virtual RegisterOrConstant delayed_value_impl(intptr_t* delayed_value_addr,
                                                Register tmp,
                                                int offset) {
    ShouldNotCallThis();
    return RegisterOrConstant();
  }

  virtual void bang_stack_with_offset(int offset);

  class CompressibleRegion {
  public:
    CompressibleRegion(Assembler*) {}
  };
};

#endif // CPU_RISCV_VM_ASSEMBLER_RISCV_HPP
