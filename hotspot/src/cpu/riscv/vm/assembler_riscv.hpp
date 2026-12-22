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
  static inline bool is_simm5(intptr_t x) {
    return -16 <= x && x <= 15;
  }
  static inline bool is_uimm3(uint32_t x) {
    return x < 8;
  }
  static inline bool is_uimm5(uint32_t x) {
    return x < 32;
  }
  static inline bool is_uimm6(uint32_t x) {
    return x < 64;
  }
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

  static void patch_reg(address a, unsigned lsb, VectorRegister reg) {
    patch(a, lsb + 4, lsb, reg->encoding_nocheck());
  }

  void emit(unsigned insn) {
    emit_int32((int32_t)insn);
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
    MADD      = 0x43,
    MSUB      = 0x47,
    NMSUB     = 0x4b,
    NMADD     = 0x4f,
    OP_FP     = 0x53
  };

  enum operand_size { int8, int16, int32, uint32, int64 };
  enum Aqrl { relaxed = 0b00, rl = 0b01, aq = 0b10, aqrl = 0b11 };
  enum RoundingMode { rne = 0b000, rtz = 0b001, rdn = 0b010, rup = 0b011, rmm = 0b100, dyn = 0b111 };

 private:
  int _compressible_region_depth;
  int _no_compressible_region_depth;

  bool is_relocated_at_pc() const {
    return code_section()->has_locs() &&
           code_section()->locs_count() > 0 &&
           code_section()->locs_point() == pc();
  }

 public:
  Assembler(CodeBuffer* code)
    : AbstractAssembler(code),
      _compressible_region_depth(0),
      _no_compressible_region_depth(0) {}

  bool in_compressible_region() const {
    return UseRVC && _compressible_region_depth > 0 && _no_compressible_region_depth == 0;
  }

  bool can_compress() const {
    return in_compressible_region() && !is_relocated_at_pc();
  }

  // Emit 16-bit compressed instruction
  void emit_int16(int16_t x) {
    AbstractAssembler::emit_int16(x);
  }

  void emit_c(uint16_t insn) {
    emit_int16((int16_t)insn);
  }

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

  static inline int32_t encode_r4_fp(FloatRegister rs3, int fmt, FloatRegister rs2, FloatRegister rs1, int rm, FloatRegister rd, int opcode) {
    return ((rs3->encoding() & 0x1f) << 27) |
           ((fmt & 0x3) << 25) |
           ((rs2->encoding() & 0x1f) << 20) |
           ((rs1->encoding() & 0x1f) << 15) |
           ((rm & 0x7) << 12) |
           ((rd->encoding() & 0x1f) << 7) |
           (opcode & 0x7f);
  }

  // -------------------------------------------------------------
  // RV64C Standard Extension (16-bit Compressed Instructions)
  // -------------------------------------------------------------
  void c_addi4spn(Register rd, int32_t imm) {
    assert(rd->is_compressed_valid(), "invalid compressed register");
    assert(0 < imm && imm < 1024 && (imm & 3) == 0, "invalid c.addi4spn immediate");
    uint32_t u = (uint32_t)imm;
    uint16_t insn = (0b000 << 13) |
                    (((u >> 4) & 0x3) << 11) |
                    (((u >> 6) & 0xf) << 7) |
                    (((u >> 2) & 0x1) << 6) |
                    (((u >> 3) & 0x1) << 5) |
                    ((rd->compressed_encoding() & 0x7) << 2) |
                    0b00;
    emit_c(insn);
  }

  void c_fld(FloatRegister rd, Register rs1, int32_t offset) {
    assert(rd->is_compressed_valid() && rs1->is_compressed_valid(), "invalid compressed register");
    assert(0 <= offset && offset < 256 && (offset & 7) == 0, "invalid c.fld offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b001 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 6) & 0x3) << 5) |
                    ((rd->compressed_encoding() & 0x7) << 2) |
                    0b00;
    emit_c(insn);
  }

  void c_lw(Register rd, Register rs1, int32_t offset) {
    assert(rd->is_compressed_valid() && rs1->is_compressed_valid(), "invalid compressed register");
    assert(0 <= offset && offset < 128 && (offset & 3) == 0, "invalid c.lw offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b010 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 2) & 0x1) << 6) |
                    (((u >> 6) & 0x1) << 5) |
                    ((rd->compressed_encoding() & 0x7) << 2) |
                    0b00;
    emit_c(insn);
  }

  void c_ld(Register rd, Register rs1, int32_t offset) {
    assert(rd->is_compressed_valid() && rs1->is_compressed_valid(), "invalid compressed register");
    assert(0 <= offset && offset < 256 && (offset & 7) == 0, "invalid c.ld offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b011 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 6) & 0x3) << 5) |
                    ((rd->compressed_encoding() & 0x7) << 2) |
                    0b00;
    emit_c(insn);
  }

  void c_fsd(FloatRegister rs2, Register rs1, int32_t offset) {
    assert(rs2->is_compressed_valid() && rs1->is_compressed_valid(), "invalid compressed register");
    assert(0 <= offset && offset < 256 && (offset & 7) == 0, "invalid c.fsd offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b101 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 6) & 0x3) << 5) |
                    ((rs2->compressed_encoding() & 0x7) << 2) |
                    0b00;
    emit_c(insn);
  }

  void c_sw(Register rs2, Register rs1, int32_t offset) {
    assert(rs2->is_compressed_valid() && rs1->is_compressed_valid(), "invalid compressed register");
    assert(0 <= offset && offset < 128 && (offset & 3) == 0, "invalid c.sw offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b110 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 2) & 0x1) << 6) |
                    (((u >> 6) & 0x1) << 5) |
                    ((rs2->compressed_encoding() & 0x7) << 2) |
                    0b00;
    emit_c(insn);
  }

  void c_sd(Register rs2, Register rs1, int32_t offset) {
    assert(rs2->is_compressed_valid() && rs1->is_compressed_valid(), "invalid compressed register");
    assert(0 <= offset && offset < 256 && (offset & 7) == 0, "invalid c.sd offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b111 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 6) & 0x3) << 5) |
                    ((rs2->compressed_encoding() & 0x7) << 2) |
                    0b00;
    emit_c(insn);
  }

  void c_nop() {
    emit_c(0x0001);
  }

  void c_addi(Register rd, int32_t imm) {
    assert(rd != zr && imm != 0 && is_simm(imm, 6), "invalid c.addi operands");
    uint32_t u = (uint32_t)imm;
    uint16_t insn = (0b000 << 13) |
                    (((u >> 5) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    ((u & 0x1f) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_addiw(Register rd, int32_t imm) {
    assert(rd != zr && is_simm(imm, 6), "invalid c.addiw operands");
    uint32_t u = (uint32_t)imm;
    uint16_t insn = (0b001 << 13) |
                    (((u >> 5) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    ((u & 0x1f) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_li(Register rd, int32_t imm) {
    assert(rd != zr && is_simm(imm, 6), "invalid c.li operands");
    uint32_t u = (uint32_t)imm;
    uint16_t insn = (0b010 << 13) |
                    (((u >> 5) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    ((u & 0x1f) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_addi16sp(int32_t imm) {
    assert(imm != 0 && is_imm_in_range(imm, 6, 4), "invalid c.addi16sp immediate");
    uint32_t u = (uint32_t)imm;
    uint16_t insn = (0b011 << 13) |
                    (((u >> 9) & 0x1) << 12) |
                    ((sp->encoding() & 0x1f) << 7) |
                    (((u >> 4) & 0x1) << 6) |
                    (((u >> 6) & 0x1) << 5) |
                    (((u >> 7) & 0x3) << 3) |
                    (((u >> 5) & 0x1) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_lui(Register rd, int32_t imm) {
    assert(rd != zr && rd != sp && imm != 0 && is_imm_in_range(imm, 6, 12), "invalid c.lui operands");
    uint32_t u = (uint32_t)imm;
    uint16_t insn = (0b011 << 13) |
                    (((u >> 17) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    (((u >> 12) & 0x1f) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_srli(Register rd, uint32_t shamt) {
    assert(rd->is_compressed_valid() && shamt != 0 && shamt < 64, "invalid c.srli operands");
    uint16_t insn = (0b100 << 13) |
                    (((shamt >> 5) & 0x1) << 12) |
                    (0b00 << 10) |
                    ((rd->compressed_encoding() & 0x7) << 7) |
                    ((shamt & 0x1f) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_srai(Register rd, uint32_t shamt) {
    assert(rd->is_compressed_valid() && shamt != 0 && shamt < 64, "invalid c.srai operands");
    uint16_t insn = (0b100 << 13) |
                    (((shamt >> 5) & 0x1) << 12) |
                    (0b01 << 10) |
                    ((rd->compressed_encoding() & 0x7) << 7) |
                    ((shamt & 0x1f) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_andi(Register rd, int32_t imm) {
    assert(rd->is_compressed_valid() && is_simm(imm, 6), "invalid c.andi operands");
    uint32_t u = (uint32_t)imm;
    uint16_t insn = (0b100 << 13) |
                    (((u >> 5) & 0x1) << 12) |
                    (0b10 << 10) |
                    ((rd->compressed_encoding() & 0x7) << 7) |
                    ((u & 0x1f) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_sub(Register rd, Register rs2) {
    assert(rd->is_compressed_valid() && rs2->is_compressed_valid(), "invalid compressed register");
    uint16_t insn = (0b100011 << 10) |
                    ((rd->compressed_encoding() & 0x7) << 7) |
                    (0b00 << 5) |
                    ((rs2->compressed_encoding() & 0x7) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_xor(Register rd, Register rs2) {
    assert(rd->is_compressed_valid() && rs2->is_compressed_valid(), "invalid compressed register");
    uint16_t insn = (0b100011 << 10) |
                    ((rd->compressed_encoding() & 0x7) << 7) |
                    (0b01 << 5) |
                    ((rs2->compressed_encoding() & 0x7) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_or(Register rd, Register rs2) {
    assert(rd->is_compressed_valid() && rs2->is_compressed_valid(), "invalid compressed register");
    uint16_t insn = (0b100011 << 10) |
                    ((rd->compressed_encoding() & 0x7) << 7) |
                    (0b10 << 5) |
                    ((rs2->compressed_encoding() & 0x7) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_and(Register rd, Register rs2) {
    assert(rd->is_compressed_valid() && rs2->is_compressed_valid(), "invalid compressed register");
    uint16_t insn = (0b100011 << 10) |
                    ((rd->compressed_encoding() & 0x7) << 7) |
                    (0b11 << 5) |
                    ((rs2->compressed_encoding() & 0x7) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_j(int32_t offset) {
    assert(is_imm_in_range(offset, 11, 1), "invalid c.j offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b101 << 13) |
                    (((u >> 11) & 0x1) << 12) |
                    (((u >> 4) & 0x1) << 11) |
                    (((u >> 8) & 0x3) << 9) |
                    (((u >> 10) & 0x1) << 8) |
                    (((u >> 6) & 0x1) << 7) |
                    (((u >> 7) & 0x1) << 6) |
                    (((u >> 1) & 0x7) << 3) |
                    (((u >> 5) & 0x1) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_beqz(Register rs1, int32_t offset) {
    assert(rs1->is_compressed_valid() && is_imm_in_range(offset, 8, 1), "invalid c.beqz operands");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b110 << 13) |
                    (((u >> 8) & 0x1) << 12) |
                    (((u >> 3) & 0x3) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 6) & 0x3) << 5) |
                    (((u >> 1) & 0x3) << 3) |
                    (((u >> 5) & 0x1) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_bnez(Register rs1, int32_t offset) {
    assert(rs1->is_compressed_valid() && is_imm_in_range(offset, 8, 1), "invalid c.bnez operands");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b111 << 13) |
                    (((u >> 8) & 0x1) << 12) |
                    (((u >> 3) & 0x3) << 10) |
                    ((rs1->compressed_encoding() & 0x7) << 7) |
                    (((u >> 6) & 0x3) << 5) |
                    (((u >> 1) & 0x3) << 3) |
                    (((u >> 5) & 0x1) << 2) |
                    0b01;
    emit_c(insn);
  }

  void c_slli(Register rd, uint32_t shamt) {
    assert(rd != zr && shamt != 0 && shamt < 64, "invalid c.slli operands");
    uint16_t insn = (0b000 << 13) |
                    (((shamt >> 5) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    ((shamt & 0x1f) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_fldsp(FloatRegister rd, int32_t offset) {
    assert(0 <= offset && offset < 512 && (offset & 7) == 0, "invalid c.fldsp offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b001 << 13) |
                    (((u >> 5) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    (((u >> 3) & 0x3) << 5) |
                    (((u >> 6) & 0x7) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_lwsp(Register rd, int32_t offset) {
    assert(rd != zr && 0 <= offset && offset < 256 && (offset & 3) == 0, "invalid c.lwsp operands");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b010 << 13) |
                    (((u >> 5) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    (((u >> 2) & 0x7) << 4) |
                    (((u >> 6) & 0x3) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_ldsp(Register rd, int32_t offset) {
    assert(rd != zr && 0 <= offset && offset < 512 && (offset & 7) == 0, "invalid c.ldsp operands");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b011 << 13) |
                    (((u >> 5) & 0x1) << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    (((u >> 3) & 0x3) << 5) |
                    (((u >> 6) & 0x7) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_jr(Register rs1) {
    assert(rs1 != zr, "invalid c.jr register");
    uint16_t insn = (0b1000 << 12) | ((rs1->encoding() & 0x1f) << 7) | 0b10;
    emit_c(insn);
  }

  void c_mv(Register rd, Register rs2) {
    assert(rd != zr && rs2 != zr, "invalid c.mv registers");
    uint16_t insn = (0b1000 << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    ((rs2->encoding() & 0x1f) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_ebreak() {
    emit_c(0x9002);
  }

  void c_jalr(Register rs1) {
    assert(rs1 != zr, "invalid c.jalr register");
    uint16_t insn = (0b1001 << 12) | ((rs1->encoding() & 0x1f) << 7) | 0b10;
    emit_c(insn);
  }

  void c_add(Register rd, Register rs2) {
    assert(rd != zr && rs2 != zr, "invalid c.add registers");
    uint16_t insn = (0b1001 << 12) |
                    ((rd->encoding() & 0x1f) << 7) |
                    ((rs2->encoding() & 0x1f) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_fsdsp(FloatRegister rs2, int32_t offset) {
    assert(0 <= offset && offset < 512 && (offset & 7) == 0, "invalid c.fsdsp offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b101 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    (((u >> 6) & 0x7) << 7) |
                    ((rs2->encoding() & 0x1f) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_swsp(Register rs2, int32_t offset) {
    assert(0 <= offset && offset < 256 && (offset & 3) == 0, "invalid c.swsp offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b110 << 13) |
                    (((u >> 2) & 0xf) << 9) |
                    (((u >> 6) & 0x3) << 7) |
                    ((rs2->encoding() & 0x1f) << 2) |
                    0b10;
    emit_c(insn);
  }

  void c_sdsp(Register rs2, int32_t offset) {
    assert(0 <= offset && offset < 512 && (offset & 7) == 0, "invalid c.sdsp offset");
    uint32_t u = (uint32_t)offset;
    uint16_t insn = (0b111 << 13) |
                    (((u >> 3) & 0x7) << 10) |
                    (((u >> 6) & 0x7) << 7) |
                    ((rs2->encoding() & 0x1f) << 2) |
                    0b10;
    emit_c(insn);
  }

  // -------------------------------------------------------------
  // RV64I Integer Computational Instructions (R-Type)
  // -------------------------------------------------------------
  void add(Register rd, Register rs1, Register rs2) {
    if (can_compress()) {
      if ((rd == rs1 || rd == rs2) && rd != zr && rs1 != zr && rs2 != zr) {
        c_add(rd, (rd == rs1) ? rs2 : rs1);
        return;
      }
      if (rs1 == zr && rd != zr && rs2 != zr) {
        c_mv(rd, rs2);
        return;
      }
      if (rs2 == zr && rd != zr && rs1 != zr) {
        c_mv(rd, rs1);
        return;
      }
    }
    emit_int32(encode_r(0b0000000, rs2, rs1, 0b000, rd, OP));
  }
  void sub(Register rd, Register rs1, Register rs2) {
    if (can_compress() && rd == rs1 && rd->is_compressed_valid() && rs2->is_compressed_valid()) {
      c_sub(rd, rs2);
      return;
    }
    emit_int32(encode_r(0b0100000, rs2, rs1, 0b000, rd, OP));
  }
  void sll(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b001, rd, OP)); }
  void slt(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b010, rd, OP)); }
  void sltu(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b011, rd, OP)); }
  void xorr(Register rd, Register rs1, Register rs2) {
    if (can_compress() && (rd == rs1 || rd == rs2) &&
        rd->is_compressed_valid() && rs1->is_compressed_valid() && rs2->is_compressed_valid()) {
      c_xor(rd, (rd == rs1) ? rs2 : rs1);
      return;
    }
    emit_int32(encode_r(0b0000000, rs2, rs1, 0b100, rd, OP));
  }
  void srl(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0000000, rs2, rs1, 0b101, rd, OP)); }
  void sra(Register rd, Register rs1, Register rs2)  { emit_int32(encode_r(0b0100000, rs2, rs1, 0b101, rd, OP)); }
  void orr(Register rd, Register rs1, Register rs2) {
    if (can_compress() && (rd == rs1 || rd == rs2) &&
        rd->is_compressed_valid() && rs1->is_compressed_valid() && rs2->is_compressed_valid()) {
      c_or(rd, (rd == rs1) ? rs2 : rs1);
      return;
    }
    emit_int32(encode_r(0b0000000, rs2, rs1, 0b110, rd, OP));
  }
  void andr(Register rd, Register rs1, Register rs2) {
    if (can_compress() && (rd == rs1 || rd == rs2) &&
        rd->is_compressed_valid() && rs1->is_compressed_valid() && rs2->is_compressed_valid()) {
      c_and(rd, (rd == rs1) ? rs2 : rs1);
      return;
    }
    emit_int32(encode_r(0b0000000, rs2, rs1, 0b111, rd, OP));
  }

  // 32-bit Word variants in RV64
  void addw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b000, rd, OP_32)); }
  void subw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0100000, rs2, rs1, 0b000, rd, OP_32)); }
  void sllw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b001, rd, OP_32)); }
  void srlw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0000000, rs2, rs1, 0b101, rd, OP_32)); }
  void sraw(Register rd, Register rs1, Register rs2) { emit_int32(encode_r(0b0100000, rs2, rs1, 0b101, rd, OP_32)); }

  // -------------------------------------------------------------
  // RV64I Integer Computational Instructions (I-Type)
  // -------------------------------------------------------------
  void addi(Register rd, Register rs1, int32_t imm) {
    if (can_compress()) {
      if (rd == zr && rs1 == zr && imm == 0) {
        c_nop();
        return;
      }
      if (rd == sp && rs1 == sp && imm != 0 && is_imm_in_range(imm, 6, 4)) {
        c_addi16sp(imm);
        return;
      }
      if (rs1 == sp && rd->is_compressed_valid() && imm > 0 && imm < 1024 && (imm & 3) == 0) {
        c_addi4spn(rd, imm);
        return;
      }
      if (rs1 == zr && rd != zr && is_simm(imm, 6)) {
        c_li(rd, imm);
        return;
      }
      if (imm == 0 && rd != zr && rs1 != zr) {
        c_mv(rd, rs1);
        return;
      }
      if (rd == rs1 && rd != zr && imm != 0 && is_simm(imm, 6)) {
        c_addi(rd, imm);
        return;
      }
    }
    emit_int32(encode_i(imm, rs1, 0b000, rd, OP_IMM));
  }
  void slti(Register rd, Register rs1, int32_t imm)  { emit_int32(encode_i(imm, rs1, 0b010, rd, OP_IMM)); }
  void sltiu(Register rd, Register rs1, int32_t imm) { emit_int32(encode_i(imm, rs1, 0b011, rd, OP_IMM)); }
  void xori(Register rd, Register rs1, int32_t imm)  { emit_int32(encode_i(imm, rs1, 0b100, rd, OP_IMM)); }
  void ori(Register rd, Register rs1, int32_t imm)   { emit_int32(encode_i(imm, rs1, 0b110, rd, OP_IMM)); }
  void andi(Register rd, Register rs1, int32_t imm) {
    if (can_compress() && rd == rs1 && rd->is_compressed_valid() && is_simm(imm, 6)) {
      c_andi(rd, imm);
      return;
    }
    emit_int32(encode_i(imm, rs1, 0b111, rd, OP_IMM));
  }

  void slli(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x3f) == 0, "shift amount out of range for 64-bit slli");
    if (can_compress() && rd == rs1 && rd != zr && shamt != 0 && shamt < 64) {
      c_slli(rd, shamt);
      return;
    }
    emit_int32(((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b001 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void srli(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x3f) == 0, "shift amount out of range for 64-bit srli");
    if (can_compress() && rd == rs1 && rd->is_compressed_valid() && shamt != 0 && shamt < 64) {
      c_srli(rd, shamt);
      return;
    }
    emit_int32(((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }
  void srai(Register rd, Register rs1, uint32_t shamt) {
    assert((shamt & ~0x3f) == 0, "shift amount out of range for 64-bit srai");
    if (can_compress() && rd == rs1 && rd->is_compressed_valid() && shamt != 0 && shamt < 64) {
      c_srai(rd, shamt);
      return;
    }
    emit_int32((0b010000 << 26) | ((shamt & 0x3f) << 20) | ((rs1->encoding() & 0x1f) << 15) | (0b101 << 12) | ((rd->encoding() & 0x1f) << 7) | OP_IMM);
  }

  // 32-bit Word variants (I-Type)
  void addiw(Register rd, Register rs1, int32_t imm) {
    if (can_compress() && rd == rs1 && rd != zr && is_simm(imm, 6)) {
      c_addiw(rd, imm);
      return;
    }
    emit_int32(encode_i(imm, rs1, 0b000, rd, OP_IMM_32));
  }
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
  void lw(Register rd, Register rs1, int32_t offset = 0) {
    if (can_compress()) {
      if (rs1 == sp && rd != zr && 0 <= offset && offset < 256 && (offset & 3) == 0) {
        c_lwsp(rd, offset);
        return;
      }
      if (rd->is_compressed_valid() && rs1->is_compressed_valid() &&
          0 <= offset && offset < 128 && (offset & 3) == 0) {
        c_lw(rd, rs1, offset);
        return;
      }
    }
    emit_int32(encode_i(offset, rs1, 0b010, rd, LOAD));
  }
  void ld(Register rd, Register rs1, int32_t offset = 0) {
    if (can_compress()) {
      if (rs1 == sp && rd != zr && 0 <= offset && offset < 512 && (offset & 7) == 0) {
        c_ldsp(rd, offset);
        return;
      }
      if (rd->is_compressed_valid() && rs1->is_compressed_valid() &&
          0 <= offset && offset < 256 && (offset & 7) == 0) {
        c_ld(rd, rs1, offset);
        return;
      }
    }
    emit_int32(encode_i(offset, rs1, 0b011, rd, LOAD));
  }
  void lbu(Register rd, Register rs1, int32_t offset = 0) { emit_int32(encode_i(offset, rs1, 0b100, rd, LOAD)); }
  void lhu(Register rd, Register rs1, int32_t offset = 0) { emit_int32(encode_i(offset, rs1, 0b101, rd, LOAD)); }
  void lwu(Register rd, Register rs1, int32_t offset = 0) { emit_int32(encode_i(offset, rs1, 0b110, rd, LOAD)); }

  void sb(Register rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s(offset, rs2, rs1, 0b000, STORE)); }
  void sh(Register rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s(offset, rs2, rs1, 0b001, STORE)); }
  void sw(Register rs2, Register rs1, int32_t offset = 0) {
    if (can_compress()) {
      if (rs1 == sp && 0 <= offset && offset < 256 && (offset & 3) == 0) {
        c_swsp(rs2, offset);
        return;
      }
      if (rs2->is_compressed_valid() && rs1->is_compressed_valid() &&
          0 <= offset && offset < 128 && (offset & 3) == 0) {
        c_sw(rs2, rs1, offset);
        return;
      }
    }
    emit_int32(encode_s(offset, rs2, rs1, 0b010, STORE));
  }
  void sd(Register rs2, Register rs1, int32_t offset = 0) {
    if (can_compress()) {
      if (rs1 == sp && 0 <= offset && offset < 512 && (offset & 7) == 0) {
        c_sdsp(rs2, offset);
        return;
      }
      if (rs2->is_compressed_valid() && rs1->is_compressed_valid() &&
          0 <= offset && offset < 256 && (offset & 7) == 0) {
        c_sd(rs2, rs1, offset);
        return;
      }
    }
    emit_int32(encode_s(offset, rs2, rs1, 0b011, STORE));
  }

  // -------------------------------------------------------------
  // RV64I Branches and Jumps
  // -------------------------------------------------------------
  void beq(Register rs1, Register rs2, int32_t offset) {
    if (can_compress() && is_imm_in_range(offset, 8, 1)) {
      if (rs2 == zr && rs1->is_compressed_valid()) {
        c_beqz(rs1, offset);
        return;
      }
      if (rs1 == zr && rs2->is_compressed_valid()) {
        c_beqz(rs2, offset);
        return;
      }
    }
    emit_int32(encode_b(offset, rs2, rs1, 0b000, BRANCH));
  }
  void bne(Register rs1, Register rs2, int32_t offset) {
    if (can_compress() && is_imm_in_range(offset, 8, 1)) {
      if (rs2 == zr && rs1->is_compressed_valid()) {
        c_bnez(rs1, offset);
        return;
      }
      if (rs1 == zr && rs2->is_compressed_valid()) {
        c_bnez(rs2, offset);
        return;
      }
    }
    emit_int32(encode_b(offset, rs2, rs1, 0b001, BRANCH));
  }
  void blt(Register rs1, Register rs2, int32_t offset)  { emit_int32(encode_b(offset, rs2, rs1, 0b100, BRANCH)); }
  void bge(Register rs1, Register rs2, int32_t offset)  { emit_int32(encode_b(offset, rs2, rs1, 0b101, BRANCH)); }
  void bltu(Register rs1, Register rs2, int32_t offset) { emit_int32(encode_b(offset, rs2, rs1, 0b110, BRANCH)); }
  void bgeu(Register rs1, Register rs2, int32_t offset) { emit_int32(encode_b(offset, rs2, rs1, 0b111, BRANCH)); }

  void lui(Register rd, int32_t imm20) {
    int64_t imm = (int32_t)((uint32_t)imm20 & 0xfffff000U);
    if (can_compress() && rd != zr && rd != sp && imm != 0 && is_imm_in_range(imm, 6, 12)) {
      c_lui(rd, (int32_t)imm);
      return;
    }
    emit_int32(encode_u(imm20, rd, LUI));
  }
  void auipc(Register rd, int32_t imm20) { emit_int32(encode_u(imm20, rd, AUIPC)); }
  void jal(Register rd, int32_t offset) {
    if (can_compress() && rd == zr && is_imm_in_range(offset, 11, 1)) {
      c_j(offset);
      return;
    }
    emit_int32(encode_j(offset, rd, JAL));
  }
  void jalr(Register rd, Register rs1, int32_t offset = 0) {
    if (can_compress() && offset == 0 && rs1 != zr) {
      if (rd == zr) {
        c_jr(rs1);
        return;
      }
      if (rd == ra) {
        c_jalr(rs1);
        return;
      }
    }
    emit_int32(encode_i(offset, rs1, 0b000, rd, JALR));
  }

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
  void amomaxu_d(Register rd, Register rs2, Register rs1, bool aq = false, bool rl = false) {
    int funct7 = (0b11100 << 2) | ((aq ? 1 : 0) << 1) | (rl ? 1 : 0);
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
  void ebreak() {
    if (can_compress()) {
      c_ebreak();
      return;
    }
    emit_int32((1 << 20) | (0b000 << 12) | SYSTEM);
  }

  // RV64 Zicboz (Cache-Block Zero) & Zicbop (Cache-Block Prefetch)
  void cbo_zero(Register rs1) {
    emit_int32(encode_i(0x004, rs1, 0b010, zr, MISC_MEM));
  }

  void prefetch_i(Register rs1, int32_t offset = 0) {
    assert(is_imm_in_range(offset, 7, 5), "invalid offset for prefetch.i");
    emit_int32(encode_i((offset & ~0x1f) | 0b00000, rs1, 0b110, zr, OP_IMM));
  }

  void prefetch_r(Register rs1, int32_t offset = 0) {
    assert(is_imm_in_range(offset, 7, 5), "invalid offset for prefetch.r");
    emit_int32(encode_i((offset & ~0x1f) | 0b00001, rs1, 0b110, zr, OP_IMM));
  }

  void prefetch_w(Register rs1, int32_t offset = 0) {
    assert(is_imm_in_range(offset, 7, 5), "invalid offset for prefetch.w");
    emit_int32(encode_i((offset & ~0x1f) | 0b00011, rs1, 0b110, zr, OP_IMM));
  }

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
  void csrr(Register rd, unsigned csr)     { csrrs(rd, csr, zr); }
  void csrw(unsigned csr, Register rs)     { csrrw(zr, csr, rs); }
  void csrc(unsigned csr, Register rs)     { csrrc(zr, csr, rs); }
  void csrsi(unsigned csr, unsigned uimm)  { csrrsi(zr, csr, uimm); }
  void csrci(unsigned csr, unsigned uimm)  { csrrci(zr, csr, uimm); }
  void csrwi(unsigned csr, unsigned uimm)  { csrrwi(zr, csr, uimm); }
  void frflags(Register rd)                { csrrs(rd, 0x001, zr); }
  void fsflags(Register rd, Register rs)   { csrrw(rd, 0x001, rs); }
  void fsflags(Register rs)                { csrrw(zr, 0x001, rs); }
  void fsflagsi(Register rd, unsigned imm) { csrrwi(rd, 0x001, imm); }
  void fsflagsi(unsigned imm)              { csrrwi(zr, 0x001, imm); }

  // -------------------------------------------------------------
  // RV64F and RV64D Floating-Point Standard Extension
  // -------------------------------------------------------------
  void flw(FloatRegister rd, Register rs1, int32_t offset = 0)  { emit_int32(encode_i_fp(offset, rs1, 0b010, rd, LOAD_FP)); }
  void fld(FloatRegister rd, Register rs1, int32_t offset = 0) {
    if (can_compress()) {
      if (rs1 == sp && 0 <= offset && offset < 512 && (offset & 7) == 0) {
        c_fldsp(rd, offset);
        return;
      }
      if (rd->is_compressed_valid() && rs1->is_compressed_valid() &&
          0 <= offset && offset < 256 && (offset & 7) == 0) {
        c_fld(rd, rs1, offset);
        return;
      }
    }
    emit_int32(encode_i_fp(offset, rs1, 0b011, rd, LOAD_FP));
  }
  void fsw(FloatRegister rs2, Register rs1, int32_t offset = 0) { emit_int32(encode_s_fp(offset, rs2, rs1, 0b010, STORE_FP)); }
  void fsd(FloatRegister rs2, Register rs1, int32_t offset = 0) {
    if (can_compress()) {
      if (rs1 == sp && 0 <= offset && offset < 512 && (offset & 7) == 0) {
        c_fsdsp(rs2, offset);
        return;
      }
      if (rs2->is_compressed_valid() && rs1->is_compressed_valid() &&
          0 <= offset && offset < 256 && (offset & 7) == 0) {
        c_fsd(rs2, rs1, offset);
        return;
      }
    }
    emit_int32(encode_s_fp(offset, rs2, rs1, 0b011, STORE_FP));
  }

  void fadd_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000000, rs2, rs1, 0b111, rd, OP_FP)); }
  void fsub_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000100, rs2, rs1, 0b111, rd, OP_FP)); }
  void fmul_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001000, rs2, rs1, 0b111, rd, OP_FP)); }
  void fdiv_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001100, rs2, rs1, 0b111, rd, OP_FP)); }

  void fadd_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000001, rs2, rs1, 0b111, rd, OP_FP)); }
  void fsub_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0000101, rs2, rs1, 0b111, rd, OP_FP)); }
  void fmul_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001001, rs2, rs1, 0b111, rd, OP_FP)); }
  void fdiv_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2) { emit_int32(encode_r_fp(0b0001101, rs2, rs1, 0b111, rd, OP_FP)); }

  void fmadd_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3)  { emit_int32(encode_r4_fp(rs3, 0b00, rs2, rs1, 0b111, rd, MADD)); }
  void fmsub_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3)  { emit_int32(encode_r4_fp(rs3, 0b00, rs2, rs1, 0b111, rd, MSUB)); }
  void fnmsub_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3) { emit_int32(encode_r4_fp(rs3, 0b00, rs2, rs1, 0b111, rd, NMSUB)); }
  void fnmadd_s(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3) { emit_int32(encode_r4_fp(rs3, 0b00, rs2, rs1, 0b111, rd, NMADD)); }

  void fmadd_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3)  { emit_int32(encode_r4_fp(rs3, 0b01, rs2, rs1, 0b111, rd, MADD)); }
  void fmsub_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3)  { emit_int32(encode_r4_fp(rs3, 0b01, rs2, rs1, 0b111, rd, MSUB)); }
  void fnmsub_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3) { emit_int32(encode_r4_fp(rs3, 0b01, rs2, rs1, 0b111, rd, NMSUB)); }
  void fnmadd_d(FloatRegister rd, FloatRegister rs1, FloatRegister rs2, FloatRegister rs3) { emit_int32(encode_r4_fp(rs3, 0b01, rs2, rs1, 0b111, rd, NMADD)); }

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
  void fcvt_w_d(Register rd, FloatRegister rs1, RoundingMode rm = rtz) { emit_int32(encode_r_fp_to_gpr(0b1100001, fnoreg, rs1, rm, rd, OP_FP)); }
  void fcvt_l_d(Register rd, FloatRegister rs1, RoundingMode rm = rtz) { emit_int32(encode_r_fp_to_gpr(0b1100001, as_FloatRegister(2), rs1, rm, rd, OP_FP)); }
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

  // ==========================
  // RISC-V Vector Extension
  // ==========================
  enum SEW {
    e8,
    e16,
    e32,
    e64,
    RESERVED
  };

  enum LMUL {
    mf8 = 0b101,
    mf4 = 0b110,
    mf2 = 0b111,
    m1  = 0b000,
    m2  = 0b001,
    m4  = 0b010,
    m8  = 0b011
  };

  enum VMA {
    mu, // undisturbed
    ma  // agnostic
  };

  enum VTA {
    tu, // undisturbed
    ta  // agnostic
  };

  static Assembler::SEW elembytes_to_sew(int ebytes) {
    assert(ebytes > 0 && ebytes <= 8, "unsupported element size");
    return (Assembler::SEW) exact_log2(ebytes);
  }

  static Assembler::SEW elemtype_to_sew(BasicType etype) {
    return Assembler::elembytes_to_sew(type2aelembytes(etype));
  }

#define patch_vtype(hsb, lsb, vlmul, vsew, vta, vma, vill)   \
    /* If vill then other bits of vtype must be zero. */     \
    guarantee(!vill, "vill not supported");                  \
    patch((address)&insn, lsb + 2, lsb, vlmul);              \
    patch((address)&insn, lsb + 5, lsb + 3, vsew);           \
    patch((address)&insn, lsb + 6, vta);                     \
    patch((address)&insn, lsb + 7, vma);                     \
    patch((address)&insn, hsb - 1, lsb + 8, 0);              \
    patch((address)&insn, hsb, vill)

#define INSN(NAME, op, funct3)                                            \
  void NAME(Register Rd, Register Rs1, SEW sew, LMUL lmul = m1,           \
            VMA vma = mu, VTA vta = tu, bool vill = false) {              \
    unsigned insn = 0;                                                    \
    patch((address)&insn, 6, 0, op);                                      \
    patch((address)&insn, 14, 12, funct3);                                \
    patch_vtype(30, 20, lmul, sew, vta, vma, vill);                       \
    patch((address)&insn, 31, 0);                                         \
    patch_reg((address)&insn, 7, Rd);                                     \
    patch_reg((address)&insn, 15, Rs1);                                   \
    emit(insn);                                                           \
  }

  INSN(vsetvli, 0b1010111, 0b111);

#undef INSN

#define INSN(NAME, op, funct3)                                            \
  void NAME(Register Rd, uint32_t imm, SEW sew, LMUL lmul = m1,           \
            VMA vma = mu, VTA vta = tu, bool vill = false) {              \
    unsigned insn = 0;                                                    \
    guarantee(is_uimm5(imm), "uimm is invalid");                          \
    patch((address)&insn, 6, 0, op);                                      \
    patch((address)&insn, 14, 12, funct3);                                \
    patch((address)&insn, 19, 15, imm);                                   \
    patch_vtype(29, 20, lmul, sew, vta, vma, vill);                       \
    patch((address)&insn, 31, 30, 0b11);                                  \
    patch_reg((address)&insn, 7, Rd);                                     \
    emit(insn);                                                           \
  }

  INSN(vsetivli, 0b1010111, 0b111);

#undef INSN

#undef patch_vtype

#define INSN(NAME, op, funct3, funct7)                          \
  void NAME(Register Rd, Register Rs1, Register Rs2) {          \
    unsigned insn = 0;                                          \
    patch((address)&insn, 6,  0, op);                           \
    patch((address)&insn, 14, 12, funct3);                      \
    patch((address)&insn, 31, 25, funct7);                      \
    patch_reg((address)&insn, 7, Rd);                           \
    patch_reg((address)&insn, 15, Rs1);                         \
    patch_reg((address)&insn, 20, Rs2);                         \
    emit(insn);                                                 \
  }

  // Vector Configuration Instruction
  INSN(vsetvl, 0b1010111, 0b111, 0b1000000);

#undef INSN

  enum VectorMask {
    v0_t = 0b0,
    unmasked = 0b1
  };

#define patch_VArith(op, Reg, funct3, Reg_or_Imm5, Vs2, vm, funct6)            \
    unsigned insn = 0;                                                         \
    patch((address)&insn, 6, 0, op);                                           \
    patch((address)&insn, 14, 12, funct3);                                     \
    patch((address)&insn, 19, 15, Reg_or_Imm5);                                \
    patch((address)&insn, 25, vm);                                             \
    patch((address)&insn, 31, 26, funct6);                                     \
    patch_reg((address)&insn, 7, Reg);                                         \
    patch_reg((address)&insn, 20, Vs2);                                        \
    emit(insn)

  // r2_vm
#define INSN(NAME, op, funct3, Vs1, funct6)                                    \
  void NAME(Register Rd, VectorRegister Vs2, VectorMask vm = unmasked) {       \
    patch_VArith(op, Rd, funct3, Vs1, Vs2, vm, funct6);                        \
  }

  // Vector Mask
  INSN(vcpop_m,  0b1010111, 0b010, 0b10000, 0b010000);
  INSN(vfirst_m, 0b1010111, 0b010, 0b10001, 0b010000);
#undef INSN

#define INSN(NAME, op, funct3, Vs1, funct6)                                    \
  void NAME(VectorRegister Vd, VectorRegister Vs2, VectorMask vm = unmasked) { \
    patch_VArith(op, Vd, funct3, Vs1, Vs2, vm, funct6);                        \
  }

  // Vector Integer Extension
  INSN(vzext_vf2, 0b1010111, 0b010, 0b00110, 0b010010);
  INSN(vzext_vf4, 0b1010111, 0b010, 0b00100, 0b010010);
  INSN(vzext_vf8, 0b1010111, 0b010, 0b00010, 0b010010);
  INSN(vsext_vf2, 0b1010111, 0b010, 0b00111, 0b010010);
  INSN(vsext_vf4, 0b1010111, 0b010, 0b00101, 0b010010);
  INSN(vsext_vf8, 0b1010111, 0b010, 0b00011, 0b010010);

  // Vector Mask
  INSN(vmsbf_m,   0b1010111, 0b010, 0b00001, 0b010100);
  INSN(vmsif_m,   0b1010111, 0b010, 0b00011, 0b010100);
  INSN(vmsof_m,   0b1010111, 0b010, 0b00010, 0b010100);
  INSN(viota_m,   0b1010111, 0b010, 0b10000, 0b010100);

  // Vector Single-Width Floating-Point/Integer Type-Convert Instructions
  INSN(vfcvt_x_f_v,      0b1010111, 0b001, 0b00001, 0b010010);
  INSN(vfcvt_f_x_v,      0b1010111, 0b001, 0b00011, 0b010010);
  INSN(vfcvt_rtz_x_f_v,  0b1010111, 0b001, 0b00111, 0b010010);

  // Vector Widening Floating-Point/Integer Type-Convert Instructions
  INSN(vfwcvt_f_x_v,      0b1010111, 0b001, 0b01011, 0b010010);
  INSN(vfwcvt_f_f_v,      0b1010111, 0b001, 0b01100, 0b010010);
  INSN(vfwcvt_rtz_x_f_v,  0b1010111, 0b001, 0b01111, 0b010010);

  // Vector Narrowing Floating-Point/Integer Type-Convert Instructions
  INSN(vfncvt_f_x_w,      0b1010111, 0b001, 0b10011, 0b010010);
  INSN(vfncvt_f_f_w,      0b1010111, 0b001, 0b10100, 0b010010);
  INSN(vfncvt_rtz_x_f_w,  0b1010111, 0b001, 0b10111, 0b010010);

  // Vector Floating-Point Instruction
  INSN(vfsqrt_v,  0b1010111, 0b001, 0b00000, 0b010011);
  INSN(vfclass_v, 0b1010111, 0b001, 0b10000, 0b010011);

#undef INSN

  // r2rd
#define INSN(NAME, op, funct3, simm5, vm, funct6)         \
  void NAME(VectorRegister Vd, VectorRegister Vs2) {      \
    patch_VArith(op, Vd, funct3, simm5, Vs2, vm, funct6); \
  }

  // Vector Whole Vector Register Move
  INSN(vmv1r_v, 0b1010111, 0b011, 0b00000, 0b1, 0b100111);
  INSN(vmv2r_v, 0b1010111, 0b011, 0b00001, 0b1, 0b100111);
  INSN(vmv4r_v, 0b1010111, 0b011, 0b00011, 0b1, 0b100111);
  INSN(vmv8r_v, 0b1010111, 0b011, 0b00111, 0b1, 0b100111);

#undef INSN

#define INSN(NAME, op, funct3, Vs1, vm, funct6)           \
  void NAME(FloatRegister Rd, VectorRegister Vs2) {       \
    patch_VArith(op, Rd, funct3, Vs1, Vs2, vm, funct6);   \
  }

  // Vector Floating-Point Move Instruction
  INSN(vfmv_f_s, 0b1010111, 0b001, 0b00000, 0b1, 0b010000);

#undef INSN

#define INSN(NAME, op, funct3, Vs1, vm, funct6)          \
  void NAME(Register Rd, VectorRegister Vs2) {           \
    patch_VArith(op, Rd, funct3, Vs1, Vs2, vm, funct6);  \
  }

  // Vector Integer Scalar Move Instructions
  INSN(vmv_x_s, 0b1010111, 0b010, 0b00000, 0b1, 0b010000);

#undef INSN

  // r_vm
#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, uint32_t imm, VectorMask vm = unmasked) {       \
    guarantee(is_uimm5(imm), "uimm is invalid");                                                   \
    patch_VArith(op, Vd, funct3, (uint32_t)(imm & 0x1f), Vs2, vm, funct6);                         \
  }

  // Vector Single-Width Bit Shift Instructions
  INSN(vsra_vi,    0b1010111, 0b011, 0b101001);
  INSN(vsrl_vi,    0b1010111, 0b011, 0b101000);
  INSN(vsll_vi,    0b1010111, 0b011, 0b100101);

  // Vector Slide Instructions
  INSN(vslideup_vi,   0b1010111, 0b011, 0b001110);
  INSN(vslidedown_vi, 0b1010111, 0b011, 0b001111);

  // Vector Narrowing Integer Right Shift Instructions
  INSN(vnsra_wi, 0b1010111, 0b011, 0b101101);
  INSN(vnsrl_wi, 0b1010111, 0b011, 0b101100);

  // Vector Widening Shift Left Logical (Zvbb) Extension
  INSN(vwsll_vi, 0b1010111, 0b011, 0b110101);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs1, VectorRegister Vs2, VectorMask vm = unmasked) { \
    patch_VArith(op, Vd, funct3, Vs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Single-Width Floating-Point Fused Multiply-Add Instructions
  INSN(vfnmsub_vv, 0b1010111, 0b001, 0b101011);
  INSN(vfmsub_vv,  0b1010111, 0b001, 0b101010);
  INSN(vfnmadd_vv, 0b1010111, 0b001, 0b101001);
  INSN(vfmadd_vv,  0b1010111, 0b001, 0b101000);
  INSN(vfnmsac_vv, 0b1010111, 0b001, 0b101111);
  INSN(vfmsac_vv,  0b1010111, 0b001, 0b101110);
  INSN(vfmacc_vv,  0b1010111, 0b001, 0b101100);
  INSN(vfnmacc_vv, 0b1010111, 0b001, 0b101101);

  // Vector Single-Width Integer Multiply-Add Instructions
  INSN(vnmsub_vv, 0b1010111, 0b010, 0b101011);
  INSN(vmadd_vv,  0b1010111, 0b010, 0b101001);
  INSN(vnmsac_vv, 0b1010111, 0b010, 0b101111);
  INSN(vmacc_vv,  0b1010111, 0b010, 0b101101);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, Register Rs1, VectorRegister Vs2, VectorMask vm = unmasked) {       \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Single-Width Integer Multiply-Add Instructions
  INSN(vnmsub_vx, 0b1010111, 0b110, 0b101011);
  INSN(vmadd_vx,  0b1010111, 0b110, 0b101001);
  INSN(vnmsac_vx, 0b1010111, 0b110, 0b101111);
  INSN(vmacc_vx,  0b1010111, 0b110, 0b101101);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, FloatRegister Rs1, VectorRegister Vs2, VectorMask vm = unmasked) {  \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Single-Width Floating-Point Fused Multiply-Add Instructions
  INSN(vfnmsub_vf, 0b1010111, 0b101, 0b101011);
  INSN(vfmsub_vf,  0b1010111, 0b101, 0b101010);
  INSN(vfnmadd_vf, 0b1010111, 0b101, 0b101001);
  INSN(vfmadd_vf,  0b1010111, 0b101, 0b101000);
  INSN(vfnmsac_vf, 0b1010111, 0b101, 0b101111);
  INSN(vfmsac_vf,  0b1010111, 0b101, 0b101110);
  INSN(vfmacc_vf,  0b1010111, 0b101, 0b101100);
  INSN(vfnmacc_vf, 0b1010111, 0b101, 0b101101);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, VectorRegister Vs1, VectorMask vm = unmasked) { \
    patch_VArith(op, Vd, funct3, Vs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Single-Width Floating-Point Reduction Instructions
  INSN(vfredusum_vs,  0b1010111, 0b001, 0b000001);
  INSN(vfredosum_vs,  0b1010111, 0b001, 0b000011);
  INSN(vfredmin_vs,   0b1010111, 0b001, 0b000101);
  INSN(vfredmax_vs,   0b1010111, 0b001, 0b000111);

  // Vector Single-Width Integer Reduction Instructions
  INSN(vredsum_vs,    0b1010111, 0b010, 0b000000);
  INSN(vredand_vs,    0b1010111, 0b010, 0b000001);
  INSN(vredor_vs,     0b1010111, 0b010, 0b000010);
  INSN(vredxor_vs,    0b1010111, 0b010, 0b000011);
  INSN(vredminu_vs,   0b1010111, 0b010, 0b000100);
  INSN(vredmin_vs,    0b1010111, 0b010, 0b000101);
  INSN(vredmaxu_vs,   0b1010111, 0b010, 0b000110);
  INSN(vredmax_vs,    0b1010111, 0b010, 0b000111);

  // Vector Widening Integer Reduction Instructions
  INSN(vwredsum_vs,    0b1010111, 0b000, 0b110001);
  INSN(vwredsumu_vs,   0b1010111, 0b000, 0b110000);

  // Vector Floating-Point Compare Instructions
  INSN(vmfle_vv, 0b1010111, 0b001, 0b011001);
  INSN(vmflt_vv, 0b1010111, 0b001, 0b011011);
  INSN(vmfne_vv, 0b1010111, 0b001, 0b011100);
  INSN(vmfeq_vv, 0b1010111, 0b001, 0b011000);

  // Vector Floating-Point Sign-Injection Instructions
  INSN(vfsgnj_vv, 0b1010111, 0b001, 0b001000);
  INSN(vfsgnjx_vv, 0b1010111, 0b001, 0b001010);
  INSN(vfsgnjn_vv, 0b1010111, 0b001, 0b001001);

  // Vector Floating-Point MIN/MAX Instructions
  INSN(vfmax_vv,   0b1010111, 0b001, 0b000110);
  INSN(vfmin_vv,   0b1010111, 0b001, 0b000100);

  // Vector Single-Width Floating-Point Multiply/Divide Instructions
  INSN(vfdiv_vv,   0b1010111, 0b001, 0b100000);
  INSN(vfmul_vv,   0b1010111, 0b001, 0b100100);

  // Vector Single-Width Floating-Point Add/Subtract Instructions
  INSN(vfsub_vv, 0b1010111, 0b001, 0b000010);
  INSN(vfadd_vv, 0b1010111, 0b001, 0b000000);

  // Vector Single-Width Fractional Multiply with Rounding and Saturation
  INSN(vsmul_vv, 0b1010111, 0b000, 0b100111);

  // Vector Integer Divide Instructions
  INSN(vrem_vv,  0b1010111, 0b010, 0b100011);
  INSN(vremu_vv, 0b1010111, 0b010, 0b100010);
  INSN(vdiv_vv,  0b1010111, 0b010, 0b100001);
  INSN(vdivu_vv, 0b1010111, 0b010, 0b100000);

  // Vector Single-Width Integer Multiply Instructions
  INSN(vmulhsu_vv, 0b1010111, 0b010, 0b100110);
  INSN(vmulhu_vv,  0b1010111, 0b010, 0b100100);
  INSN(vmulh_vv,   0b1010111, 0b010, 0b100111);
  INSN(vmul_vv,    0b1010111, 0b010, 0b100101);

  // Vector Widening Integer Multiply Instructions
  INSN(vwmul_vv,    0b1010111, 0b010, 0b111011);
  INSN(vwmulu_vv,   0b1010111, 0b010, 0b111000);

  // Vector Integer Min/Max Instructions
  INSN(vmax_vv,  0b1010111, 0b000, 0b000111);
  INSN(vmaxu_vv, 0b1010111, 0b000, 0b000110);
  INSN(vmin_vv,  0b1010111, 0b000, 0b000101);
  INSN(vminu_vv, 0b1010111, 0b000, 0b000100);

  // Vector Integer Comparison Instructions
  INSN(vmsle_vv,  0b1010111, 0b000, 0b011101);
  INSN(vmsleu_vv, 0b1010111, 0b000, 0b011100);
  INSN(vmslt_vv,  0b1010111, 0b000, 0b011011);
  INSN(vmsltu_vv, 0b1010111, 0b000, 0b011010);
  INSN(vmsne_vv,  0b1010111, 0b000, 0b011001);
  INSN(vmseq_vv,  0b1010111, 0b000, 0b011000);

  // Vector Single-Width Bit Shift Instructions
  INSN(vsra_vv, 0b1010111, 0b000, 0b101001);
  INSN(vsrl_vv, 0b1010111, 0b000, 0b101000);
  INSN(vsll_vv, 0b1010111, 0b000, 0b100101);

  // Vector Bitwise Logical Instructions
  INSN(vxor_vv, 0b1010111, 0b000, 0b001011);
  INSN(vor_vv,  0b1010111, 0b000, 0b001010);
  INSN(vand_vv, 0b1010111, 0b000, 0b001001);

  // Vector Single-Width Integer Add and Subtract
  INSN(vadd_vv, 0b1010111, 0b000, 0b000000);
  INSN(vsub_vv, 0b1010111, 0b000, 0b000010);

  // Vector Saturating Integer Add and Subtract
  INSN(vsadd_vv,  0b1010111, 0b000, 0b100001);
  INSN(vsaddu_vv, 0b1010111, 0b000, 0b100000);
  INSN(vssub_vv,  0b1010111, 0b000, 0b100011);
  INSN(vssubu_vv, 0b1010111, 0b000, 0b100010);

  // Vector Register Gather Instructions
  INSN(vrgather_vv,     0b1010111, 0b000, 0b001100);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, Register Rs1, VectorMask vm = unmasked) {       \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Integer Divide Instructions
  INSN(vrem_vx,  0b1010111, 0b110, 0b100011);
  INSN(vremu_vx, 0b1010111, 0b110, 0b100010);
  INSN(vdiv_vx,  0b1010111, 0b110, 0b100001);
  INSN(vdivu_vx, 0b1010111, 0b110, 0b100000);

  // Vector Single-Width Integer Multiply Instructions
  INSN(vmulhsu_vx, 0b1010111, 0b110, 0b100110);
  INSN(vmulhu_vx,  0b1010111, 0b110, 0b100100);
  INSN(vmulh_vx,   0b1010111, 0b110, 0b100111);
  INSN(vmul_vx,    0b1010111, 0b110, 0b100101);

  // Vector Widening Integer Add/Subtract
  INSN(vwadd_vx, 0b1010111, 0b110, 0b110001);

  // Vector Integer Min/Max Instructions
  INSN(vmax_vx,  0b1010111, 0b100, 0b000111);
  INSN(vmaxu_vx, 0b1010111, 0b100, 0b000110);
  INSN(vmin_vx,  0b1010111, 0b100, 0b000101);
  INSN(vminu_vx, 0b1010111, 0b100, 0b000100);

  // Vector Integer Comparison Instructions
  INSN(vmsgt_vx,  0b1010111, 0b100, 0b011111);
  INSN(vmsgtu_vx, 0b1010111, 0b100, 0b011110);
  INSN(vmsle_vx,  0b1010111, 0b100, 0b011101);
  INSN(vmsleu_vx, 0b1010111, 0b100, 0b011100);
  INSN(vmslt_vx,  0b1010111, 0b100, 0b011011);
  INSN(vmsltu_vx, 0b1010111, 0b100, 0b011010);
  INSN(vmsne_vx,  0b1010111, 0b100, 0b011001);
  INSN(vmseq_vx,  0b1010111, 0b100, 0b011000);

  // Vector Narrowing Integer Right Shift Instructions
  INSN(vnsra_wx, 0b1010111, 0b100, 0b101101);
  INSN(vnsrl_wx, 0b1010111, 0b100, 0b101100);

  // Vector Single-Width Bit Shift Instructions
  INSN(vsra_vx, 0b1010111, 0b100, 0b101001);
  INSN(vsrl_vx, 0b1010111, 0b100, 0b101000);
  INSN(vsll_vx, 0b1010111, 0b100, 0b100101);

  // Vector Bitwise Logical Instructions
  INSN(vxor_vx, 0b1010111, 0b100, 0b001011);
  INSN(vor_vx,  0b1010111, 0b100, 0b001010);
  INSN(vand_vx, 0b1010111, 0b100, 0b001001);

  // Vector Single-Width Integer Add and Subtract
  INSN(vsub_vx,  0b1010111, 0b100, 0b000010);
  INSN(vadd_vx,  0b1010111, 0b100, 0b000000);

  // Vector Integer reverse subtract
  INSN(vrsub_vx, 0b1010111, 0b100, 0b000011);

  // Vector Slide Instructions
  INSN(vslidedown_vx, 0b1010111, 0b100, 0b001111);

#undef INSN

#define INSN(NAME, op, funct3, vm, funct6)                                                         \
  void NAME(VectorRegister Vd, VectorRegister Vs2, Register Rs1) {                                 \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Integer Merge Instructions
  INSN(vmerge_vxm,  0b1010111, 0b100, 0b0, 0b010111);

#undef INSN

#define INSN(NAME, op, funct3, vm, funct6)                                                         \
  void NAME(VectorRegister Vd, VectorRegister Vs2, FloatRegister Rs1) {                            \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Floating-Point Merge Instruction
  INSN(vfmerge_vfm,  0b1010111, 0b101, 0b0, 0b010111);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, FloatRegister Rs1, VectorMask vm = unmasked) {  \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Floating-Point Compare Instructions
  INSN(vmfge_vf, 0b1010111, 0b101, 0b011111);
  INSN(vmfgt_vf, 0b1010111, 0b101, 0b011101);
  INSN(vmfle_vf, 0b1010111, 0b101, 0b011001);
  INSN(vmflt_vf, 0b1010111, 0b101, 0b011011);
  INSN(vmfne_vf, 0b1010111, 0b101, 0b011100);
  INSN(vmfeq_vf, 0b1010111, 0b101, 0b011000);

  // Vector Floating-Point MIN/MAX Instructions
  INSN(vfmax_vf, 0b1010111, 0b101, 0b000110);
  INSN(vfmin_vf, 0b1010111, 0b101, 0b000100);

  // Vector Single-Width Floating-Point Multiply/Divide Instructions
  INSN(vfdiv_vf,  0b1010111, 0b101, 0b100000);
  INSN(vfmul_vf,  0b1010111, 0b101, 0b100100);
  INSN(vfrdiv_vf, 0b1010111, 0b101, 0b100001);

  // Vector Single-Width Floating-Point Add/Subtract Instructions
  INSN(vfsub_vf,  0b1010111, 0b101, 0b000010);
  INSN(vfadd_vf,  0b1010111, 0b101, 0b000000);
  INSN(vfrsub_vf, 0b1010111, 0b101, 0b100111);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, int32_t imm, VectorMask vm = unmasked) {        \
    guarantee(is_simm5(imm), "imm is invalid");                                                    \
    patch_VArith(op, Vd, funct3, (uint32_t)(imm & 0x1f), Vs2, vm, funct6);                         \
  }

  // Vector Integer Comparison Instructions
  INSN(vmsgt_vi,  0b1010111, 0b011, 0b011111);
  INSN(vmsgtu_vi, 0b1010111, 0b011, 0b011110);
  INSN(vmsle_vi,  0b1010111, 0b011, 0b011101);
  INSN(vmsleu_vi, 0b1010111, 0b011, 0b011100);
  INSN(vmsne_vi,  0b1010111, 0b011, 0b011001);
  INSN(vmseq_vi,  0b1010111, 0b011, 0b011000);

  // Vector Bitwise Logical Instructions
  INSN(vxor_vi,   0b1010111, 0b011, 0b001011);
  INSN(vor_vi,    0b1010111, 0b011, 0b001010);
  INSN(vand_vi,   0b1010111, 0b011, 0b001001);

  // Vector Single-Width Integer Add and Subtract
  INSN(vadd_vi,   0b1010111, 0b011, 0b000000);

  // Vector Integer reverse subtract
  INSN(vrsub_vi,  0b1010111, 0b011, 0b000011);

#undef INSN

#define INSN(NAME, op, funct3, vm, funct6)                                    \
  void NAME(VectorRegister Vd, VectorRegister Vs2, int32_t imm) {             \
    guarantee(is_simm5(imm), "imm is invalid");                               \
    patch_VArith(op, Vd, funct3, (uint32_t)(imm & 0x1f), Vs2, vm, funct6);    \
  }

  // Vector Integer Merge Instructions
  INSN(vmerge_vim,  0b1010111, 0b011, 0b0, 0b010111);

#undef INSN

#define INSN(NAME, op, funct3, vm, funct6)                                   \
  void NAME(VectorRegister Vd, VectorRegister Vs2, VectorRegister Vs1) {     \
    patch_VArith(op, Vd, funct3, Vs1->raw_encoding(), Vs2, vm, funct6);      \
  }

  // Vector Compress Instruction
  INSN(vcompress_vm, 0b1010111, 0b010, 0b1, 0b010111);

  // Vector Mask-Register Logical Instructions
  INSN(vmxnor_mm,   0b1010111, 0b010, 0b1, 0b011111);
  INSN(vmorn_mm,    0b1010111, 0b010, 0b1, 0b011100);
  INSN(vmnor_mm,    0b1010111, 0b010, 0b1, 0b011110);
  INSN(vmor_mm,     0b1010111, 0b010, 0b1, 0b011010);
  INSN(vmxor_mm,    0b1010111, 0b010, 0b1, 0b011011);
  INSN(vmandn_mm,   0b1010111, 0b010, 0b1, 0b011000);
  INSN(vmnand_mm,   0b1010111, 0b010, 0b1, 0b011101);
  INSN(vmand_mm,    0b1010111, 0b010, 0b1, 0b011001);

  // Vector Integer Merge Instructions
  INSN(vmerge_vvm,  0b1010111, 0b000, 0b0, 0b010111);

#undef INSN

#define INSN(NAME, op, funct3, Vs2, vm, funct6)                            \
  void NAME(VectorRegister Vd, int32_t imm) {                              \
    guarantee(is_simm5(imm), "imm is invalid");                            \
    patch_VArith(op, Vd, funct3, (uint32_t)(imm & 0x1f), Vs2, vm, funct6); \
  }

  // Vector Integer Move Instructions
  INSN(vmv_v_i, 0b1010111, 0b011, v0, 0b1, 0b010111);

#undef INSN

#define INSN(NAME, op, funct3, Vs2, vm, funct6)                             \
  void NAME(VectorRegister Vd, FloatRegister Rs1) {                         \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);     \
  }

  // Floating-Point Scalar Move Instructions
  INSN(vfmv_s_f, 0b1010111, 0b101, v0, 0b1, 0b010000);
  // Vector Floating-Point Move Instruction
  INSN(vfmv_v_f, 0b1010111, 0b101, v0, 0b1, 0b010111);

#undef INSN

#define INSN(NAME, op, funct3, Vs2, vm, funct6)                             \
  void NAME(VectorRegister Vd, VectorRegister Vs1) {                        \
    patch_VArith(op, Vd, funct3, Vs1->raw_encoding(), Vs2, vm, funct6);     \
  }

  // Vector Integer Move Instructions
  INSN(vmv_v_v, 0b1010111, 0b000, v0, 0b1, 0b010111);

#undef INSN

#define INSN(NAME, op, funct3, Vs2, vm, funct6)                             \
   void NAME(VectorRegister Vd, Register Rs1) {                             \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);     \
   }

  // Integer Scalar Move Instructions
  INSN(vmv_s_x, 0b1010111, 0b110, v0, 0b1, 0b010000);

  // Vector Integer Move Instructions
  INSN(vmv_v_x, 0b1010111, 0b100, v0, 0b1, 0b010111);

#undef INSN

#define INSN(NAME, op, funct13, funct6)                    \
  void NAME(VectorRegister Vd, VectorMask vm = unmasked) { \
    unsigned insn = 0;                                     \
    patch((address)&insn, 6, 0, op);                       \
    patch((address)&insn, 24, 12, funct13);                \
    patch((address)&insn, 25, vm);                         \
    patch((address)&insn, 31, 26, funct6);                 \
    patch_reg((address)&insn, 7, Vd);                      \
    emit(insn);                                            \
  }

  // Vector Element Index Instruction
  INSN(vid_v, 0b1010111, 0b0000010001010, 0b010100);

#undef INSN

  enum Nf {
    g1 = 0b000,
    g2 = 0b001,
    g3 = 0b010,
    g4 = 0b011,
    g5 = 0b100,
    g6 = 0b101,
    g7 = 0b110,
    g8 = 0b111
  };

#define patch_VLdSt(op, VReg, width, Rs1, Reg_or_umop, vm, mop, mew, nf) \
    unsigned insn = 0;                                                   \
    patch((address)&insn, 6, 0, op);                                     \
    patch((address)&insn, 14, 12, width);                                \
    patch((address)&insn, 24, 20, Reg_or_umop);                          \
    patch((address)&insn, 25, vm);                                       \
    patch((address)&insn, 27, 26, mop);                                  \
    patch((address)&insn, 28, mew);                                      \
    patch((address)&insn, 31, 29, nf);                                   \
    patch_reg((address)&insn, 7, VReg);                                  \
    patch_reg((address)&insn, 15, Rs1);                                  \
    emit(insn)

#define INSN(NAME, op, width, lumop, vm, mop, mew, nf)                               \
  void NAME(VectorRegister Vd, Register Rs1) {                                       \
    guarantee(is_uimm3(width), "width is invalid");                                  \
    patch_VLdSt(op, Vd, width, Rs1, lumop, vm, mop, mew, nf);                        \
  }

  // Vector Load/Store Instructions
  INSN(vl1re8_v,  0b0000111, 0b000, 0b01000, 0b1, 0b00, 0b0, g1);
  INSN(vl1re16_v, 0b0000111, 0b101, 0b01000, 0b1, 0b00, 0b0, g1);
  INSN(vl1re32_v, 0b0000111, 0b110, 0b01000, 0b1, 0b00, 0b0, g1);
  INSN(vl1re64_v, 0b0000111, 0b111, 0b01000, 0b1, 0b00, 0b0, g1);
  INSN(vl2re8_v,  0b0000111, 0b000, 0b01000, 0b1, 0b00, 0b0, g2);
  INSN(vl2re16_v, 0b0000111, 0b101, 0b01000, 0b1, 0b00, 0b0, g2);
  INSN(vl2re32_v, 0b0000111, 0b110, 0b01000, 0b1, 0b00, 0b0, g2);
  INSN(vl2re64_v, 0b0000111, 0b111, 0b01000, 0b1, 0b00, 0b0, g2);
  INSN(vl4re8_v,  0b0000111, 0b000, 0b01000, 0b1, 0b00, 0b0, g4);
  INSN(vl4re16_v, 0b0000111, 0b101, 0b01000, 0b1, 0b00, 0b0, g4);
  INSN(vl4re32_v, 0b0000111, 0b110, 0b01000, 0b1, 0b00, 0b0, g4);
  INSN(vl4re64_v, 0b0000111, 0b111, 0b01000, 0b1, 0b00, 0b0, g4);
  INSN(vl8re8_v,  0b0000111, 0b000, 0b01000, 0b1, 0b00, 0b0, g8);
  INSN(vl8re16_v, 0b0000111, 0b101, 0b01000, 0b1, 0b00, 0b0, g8);
  INSN(vl8re32_v, 0b0000111, 0b110, 0b01000, 0b1, 0b00, 0b0, g8);
  INSN(vl8re64_v, 0b0000111, 0b111, 0b01000, 0b1, 0b00, 0b0, g8);

#undef INSN

#define INSN(NAME, op, width, sumop, vm, mop, mew, nf)           \
  void NAME(VectorRegister Vs3, Register Rs1) {                  \
    patch_VLdSt(op, Vs3, width, Rs1, sumop, vm, mop, mew, nf);   \
  }

  // Vector Load/Store Instructions
  INSN(vs1r_v, 0b0100111, 0b000, 0b01000, 0b1, 0b00, 0b0, g1);
  INSN(vs2r_v, 0b0100111, 0b000, 0b01000, 0b1, 0b00, 0b0, g2);
  INSN(vs4r_v, 0b0100111, 0b000, 0b01000, 0b1, 0b00, 0b0, g4);
  INSN(vs8r_v, 0b0100111, 0b000, 0b01000, 0b1, 0b00, 0b0, g8);

#undef INSN

  // r2_nfvm
#define INSN(NAME, op, width, umop, mop, mew)                         \
  void NAME(VectorRegister Vd_or_Vs3, Register Rs1, Nf nf = g1) {     \
    patch_VLdSt(op, Vd_or_Vs3, width, Rs1, umop, 1, mop, mew, nf);    \
  }

  // Vector Unit-Stride Instructions
  INSN(vlm_v, 0b0000111, 0b000, 0b01011, 0b00, 0b0);
  INSN(vsm_v, 0b0100111, 0b000, 0b01011, 0b00, 0b0);

#undef INSN

#define INSN(NAME, op, width, umop, mop, mew)                                               \
  void NAME(VectorRegister Vd_or_Vs3, Register Rs1, VectorMask vm = unmasked, Nf nf = g1) { \
    patch_VLdSt(op, Vd_or_Vs3, width, Rs1, umop, vm, mop, mew, nf);                         \
  }

  // Vector Unit-Stride Instructions
  INSN(vle8_v,    0b0000111, 0b000, 0b00000, 0b00, 0b0);
  INSN(vle16_v,   0b0000111, 0b101, 0b00000, 0b00, 0b0);
  INSN(vle32_v,   0b0000111, 0b110, 0b00000, 0b00, 0b0);
  INSN(vle64_v,   0b0000111, 0b111, 0b00000, 0b00, 0b0);

  // Vector unit-stride fault-only-first Instructions
  INSN(vle8ff_v,  0b0000111, 0b000, 0b10000, 0b00, 0b0);
  INSN(vle16ff_v, 0b0000111, 0b101, 0b10000, 0b00, 0b0);
  INSN(vle32ff_v, 0b0000111, 0b110, 0b10000, 0b00, 0b0);
  INSN(vle64ff_v, 0b0000111, 0b111, 0b10000, 0b00, 0b0);

  INSN(vse8_v,  0b0100111, 0b000, 0b00000, 0b00, 0b0);
  INSN(vse16_v, 0b0100111, 0b101, 0b00000, 0b00, 0b0);
  INSN(vse32_v, 0b0100111, 0b110, 0b00000, 0b00, 0b0);
  INSN(vse64_v, 0b0100111, 0b111, 0b00000, 0b00, 0b0);

#undef INSN

#define INSN(NAME, op, width, umop, mop, mew, nf)                                 \
  void NAME(VectorRegister Vd_or_Vs3, Register Rs1, VectorMask vm = unmasked) {   \
    patch_VLdSt(op, Vd_or_Vs3, width, Rs1, umop, vm, mop, mew, nf);               \
  }

  // Vector Unit-Stride Segment Load Instructions
  INSN(vlseg3e8_v, 0b0000111, 0b000, 0b00000, 0b00, 0b0, g3);
  INSN(vlseg4e8_v, 0b0000111, 0b000, 0b00000, 0b00, 0b0, g4);

  // Vector Unit-Stride Segment Store Instructions
  INSN(vsseg3e8_v, 0b0100111, 0b000, 0b00000, 0b00, 0b0, g3);
  INSN(vsseg4e8_v, 0b0100111, 0b000, 0b00000, 0b00, 0b0, g4);

#undef INSN

#define INSN(NAME, op, width, mop, mew)                                                                  \
  void NAME(VectorRegister Vd, Register Rs1, VectorRegister Vs2, VectorMask vm = unmasked, Nf nf = g1) { \
    patch_VLdSt(op, Vd, width, Rs1, Vs2->raw_encoding(), vm, mop, mew, nf);                              \
  }

  // Vector unordered indexed load instructions
  INSN( vluxei8_v, 0b0000111, 0b000, 0b01, 0b0);
  INSN(vluxei32_v, 0b0000111, 0b110, 0b01, 0b0);
  INSN(vluxei64_v, 0b0000111, 0b111, 0b01, 0b0);

  // Vector unordered indexed store instructions
  INSN( vsuxei8_v, 0b0100111, 0b000, 0b01, 0b0);
  INSN(vsuxei32_v, 0b0100111, 0b110, 0b01, 0b0);
  INSN(vsuxei64_v, 0b0100111, 0b111, 0b01, 0b0);

#undef INSN

#define INSN(NAME, op, width, mop, mew)                                                                  \
  void NAME(VectorRegister Vd, Register Rs1, Register Rs2, VectorMask vm = unmasked, Nf nf = g1) {       \
    patch_VLdSt(op, Vd, width, Rs1, Rs2->raw_encoding(), vm, mop, mew, nf);                              \
  }

  // Vector Strided Instructions
  INSN(vlse8_v,  0b0000111, 0b000, 0b10, 0b0);
  INSN(vlse16_v, 0b0000111, 0b101, 0b10, 0b0);
  INSN(vlse32_v, 0b0000111, 0b110, 0b10, 0b0);
  INSN(vlse64_v, 0b0000111, 0b111, 0b10, 0b0);

  INSN(vsse8_v,  0b0100111, 0b000, 0b10, 0b0);
  INSN(vsse16_v, 0b0100111, 0b101, 0b10, 0b0);
  INSN(vsse32_v, 0b0100111, 0b110, 0b10, 0b0);
  INSN(vsse64_v, 0b0100111, 0b111, 0b10, 0b0);

#undef INSN
#undef patch_VLdSt

  // ====================================
  // RISC-V Vector Crypto Extension
  // ====================================

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, VectorRegister Vs1, VectorMask vm = unmasked) { \
    patch_VArith(op, Vd, funct3, Vs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Bit-manipulation used in Cryptography (Zvbb) Extension
  INSN(vandn_vv,   0b1010111, 0b000, 0b000001);
  INSN(vror_vv,    0b1010111, 0b000, 0b010100);
  INSN(vrol_vv,    0b1010111, 0b000, 0b010101);

  // Vector Bit-manipulation used in Cryptography (Zvbc) Extension
  INSN(vclmul_vv,  0b1010111, 0b010, 0b001100);
  INSN(vclmulh_vv, 0b1010111, 0b010, 0b001101);

#undef INSN

#define INSN(NAME, op, funct3, funct6)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, Register Rs1, VectorMask vm = unmasked) {       \
    patch_VArith(op, Vd, funct3, Rs1->raw_encoding(), Vs2, vm, funct6);                            \
  }

  // Vector Bit-manipulation used in Cryptography (Zvbb) Extension
  INSN(vandn_vx,   0b1010111, 0b100, 0b000001);
  INSN(vrol_vx,    0b1010111, 0b100, 0b010101);
  INSN(vror_vx,    0b1010111, 0b100, 0b010100);

#undef INSN

#define patch_VArith_imm6(op, Reg, funct3, Reg_or_Imm5, I5, Vs2, vm, funct5)   \
    unsigned insn = 0;                                                         \
    patch((address)&insn, 6, 0, op);                                           \
    patch((address)&insn, 14, 12, funct3);                                     \
    patch((address)&insn, 19, 15, Reg_or_Imm5);                                \
    patch((address)&insn, 25, vm);                                             \
    patch((address)&insn, 26, I5);                                             \
    patch((address)&insn, 31, 27, funct5);                                     \
    patch_reg((address)&insn, 7, Reg);                                         \
    patch_reg((address)&insn, 20, Vs2);                                        \
    emit(insn)

#define INSN(NAME, op, funct3, funct5)                                                             \
  void NAME(VectorRegister Vd, VectorRegister Vs2, uint32_t imm, VectorMask vm = unmasked) {       \
    guarantee(is_uimm6(imm), "uimm is invalid");                                                   \
    patch_VArith_imm6(op, Vd, funct3, (uint32_t)(imm & 0x1f), (uint32_t)((imm >> 5) & 0x1), Vs2, vm, funct5);  \
  }

  // Vector Bit-manipulation used in Cryptography (Zvbb) Extension
  INSN(vror_vi,    0b1010111, 0b011, 0b01010);

#undef INSN
#undef patch_VArith_imm6

#define INSN(NAME, op, funct3, Vs1, funct6)                                    \
  void NAME(VectorRegister Vd, VectorRegister Vs2, VectorMask vm = unmasked) { \
    patch_VArith(op, Vd, funct3, Vs1, Vs2, vm, funct6);                        \
  }

  // Vector Bit-manipulation used in Cryptography (Zvkb) Extension
  INSN(vbrev_v,  0b1010111, 0b010, 0b01010, 0b010010); // reverse bits in every element
  INSN(vbrev8_v, 0b1010111, 0b010, 0b01000, 0b010010); // reverse bits in every byte of element
  INSN(vrev8_v,  0b1010111, 0b010, 0b01001, 0b010010); // reverse bytes in every element

  // Vector AES instructions (Zvkned extension)
  INSN(vaesem_vv,   0b1110111, 0b010, 0b00010, 0b101000);
  INSN(vaesef_vv,   0b1110111, 0b010, 0b00011, 0b101000);

  INSN(vaesdm_vv,   0b1110111, 0b010, 0b00000, 0b101000);
  INSN(vaesdf_vv,   0b1110111, 0b010, 0b00001, 0b101000);

  // Vector AES instructions - scalar form (Zvkned extension)
  INSN(vaesz_vs,   0b1110111, 0b010, 0b00111, 0b101001);
  INSN(vaesem_vs,  0b1110111, 0b010, 0b00010, 0b101001);
  INSN(vaesef_vs,  0b1110111, 0b010, 0b00011, 0b101001);
  INSN(vaesdm_vs,  0b1110111, 0b010, 0b00000, 0b101001);
  INSN(vaesdf_vs,  0b1110111, 0b010, 0b00001, 0b101001);

  INSN(vclz_v,  0b1010111, 0b010, 0b01100, 0b010010); // count leading zeros
  INSN(vctz_v,  0b1010111, 0b010, 0b01101, 0b010010); // count trailing zeros
  INSN(vcpop_v, 0b1010111, 0b010, 0b01110, 0b010010); // population count

#undef INSN

#define INSN(NAME, op, funct3, vm, funct6)                                   \
  void NAME(VectorRegister Vd, VectorRegister Vs2, VectorRegister Vs1) {     \
    patch_VArith(op, Vd, funct3, Vs1->raw_encoding(), Vs2, vm, funct6);      \
  }

  // Vector SHA-2 Secure Hash (Zvknh[ab]) Extension
  INSN(vsha2ms_vv,  0b1110111, 0b010, 0b1, 0b101101);
  INSN(vsha2ch_vv,  0b1110111, 0b010, 0b1, 0b101110);
  INSN(vsha2cl_vv,  0b1110111, 0b010, 0b1, 0b101111);

  // Vector GHASH (Zvkg) Extension
  INSN(vghsh_vv,    0b1110111, 0b010, 0b1, 0b101100);

#undef INSN

#undef patch_VArith

  class CompressibleRegion : public StackObj {
   private:
    Assembler* _assm;
   public:
    CompressibleRegion(Assembler* assm) : _assm(assm) {
      assert(_assm != NULL, "must be non-null");
      _assm->_compressible_region_depth++;
    }
    ~CompressibleRegion() {
      assert(_assm->_compressible_region_depth > 0, "unbalanced CompressibleRegion");
      _assm->_compressible_region_depth--;
    }
  };
  friend class CompressibleRegion;

  class NoCompressibleRegion : public StackObj {
   private:
    Assembler* _assm;
   public:
    NoCompressibleRegion(Assembler* assm) : _assm(assm) {
      assert(_assm != NULL, "must be non-null");
      _assm->_no_compressible_region_depth++;
    }
    ~NoCompressibleRegion() {
      assert(_assm->_no_compressible_region_depth > 0, "unbalanced NoCompressibleRegion");
      _assm->_no_compressible_region_depth--;
    }
  };
  friend class NoCompressibleRegion;
};

#endif // CPU_RISCV_VM_ASSEMBLER_RISCV_HPP
