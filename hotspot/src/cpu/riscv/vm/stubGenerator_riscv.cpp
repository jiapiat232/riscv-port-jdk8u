/*
 * Copyright (c) 1997, 2026, Oracle and/or its affiliates. All rights reserved.
 * Copyright (c) 2013, 2015, Red Hat Inc. All rights reserved.
 * Copyright (c) 2020, 2023, Huawei Technologies Co., Ltd. All rights reserved.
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
#include "asm/macroAssembler.hpp"
#include "asm/macroAssembler.inline.hpp"
#include "interpreter/interpreter.hpp"
#include "memory/barrierSet.hpp"
#include "memory/cardTableModRefBS.hpp"
#include "memory/universe.hpp"
#include "nativeInst_riscv.hpp"
#include "oops/instanceOop.hpp"
#include "oops/method.hpp"
#include "oops/objArrayKlass.hpp"
#include "oops/oop.inline.hpp"
#include "prims/methodHandles.hpp"
#include "runtime/frame.inline.hpp"
#include "runtime/handles.inline.hpp"
#include "runtime/sharedRuntime.hpp"
#include "runtime/stubCodeGenerator.hpp"
#include "runtime/stubRoutines.hpp"
#include "runtime/thread.inline.hpp"
#include "utilities/top.hpp"
#ifdef COMPILER2
#include "opto/runtime.hpp"
#endif

// Declaration and definition of StubGenerator (no .hpp file).
// For a more detailed description of the stub routine structure
// see the comment in stubRoutines.hpp

#undef __
#define __ _masm->

#ifdef PRODUCT
#define BLOCK_COMMENT(str) /* nothing */
#else
#define BLOCK_COMMENT(str) __ block_comment(str)
#endif

#define BIND(label) bind(label); BLOCK_COMMENT(#label ":")

class StubGenerator: public StubCodeGenerator {
 private:

  // Call stub stack layout word offsets from fp
  enum call_stub_layout {
    // Top of entry frame is at fp.
    // fp[ 0] = caller sp (sender_sp_offset = 0)
    // fp[-1] = return address ra (return_addr_offset = -1)
    // fp[-2] = saved fp (link_offset = -2)

    // C arguments:
    thread_off         =  -3, // c_rarg7 (a7)
    parameter_size_off =  -4, // c_rarg6 (a6)
    parameters_off     =  -5, // c_rarg5 (a5)
    entry_point_off    =  -6, // c_rarg4 (a4)
    method_off         =  -7, // c_rarg3 (a3)
    result_type_off    =  -8, // c_rarg2 (a2)
    result_off         =  -9, // c_rarg1 (a1)
    call_wrapper_off   = -10, // c_rarg0 (a0) -- entry_frame_call_wrapper_offset

    // Callee-saved integer registers s1-s11:
    s11_off            = -11, // x27 (s11 / xheapbase)
    s10_off            = -12, // x26 (s10 / xcpool)
    s9_off             = -13, // x25 (s9 / xmonitors)
    s8_off             = -14, // x24 (s8 / xlocals)
    s7_off             = -15, // x23 (s7 / xthread)
    s6_off             = -16, // x22 (s6 / xbcp)
    s5_off             = -17, // x21 (s5 / xdispatch)
    s4_off             = -18, // x20 (s4 / esp)
    s3_off             = -19, // x19 (s3)
    s2_off             = -20, // x18 (s2)
    s1_off             = -21, // x9  (s1)

    // Callee-saved float registers fs0-fs11:
    fs11_off           = -22, // f27 (fs11)
    fs10_off           = -23, // f26 (fs10)
    fs9_off            = -24, // f25 (fs9)
    fs8_off            = -25, // f24 (fs8)
    fs7_off            = -26, // f23 (fs7)
    fs6_off            = -27, // f22 (fs6)
    fs5_off            = -28, // f21 (fs5)
    fs4_off            = -29, // f20 (fs4)
    fs3_off            = -30, // f19 (fs3)
    fs2_off            = -31, // f18 (fs2)
    fs1_off            = -32, // f9  (fs1)
    fs0_off            = -33, // f8  (fs0)

    sp_after_call_off  = -34
  };

  // -------------------------------------------------------------
  // Call Stub: Bridge C++ to Java
  // -------------------------------------------------------------
  address generate_call_stub(address& return_address) {
    assert((int)frame::entry_frame_after_call_words == -(int)sp_after_call_off + 1 &&
           (int)frame::entry_frame_call_wrapper_offset == (int)call_wrapper_off,
           "adjust this code");

    StubCodeMark mark(this, "StubRoutines", "call_stub");
    address start = __ pc();

    // Set up frame and move sp to end of save area
    __ enter();
    __ addi(sp, fp, sp_after_call_off * wordSize);

    // Save C argument registers to stack
    __ sd(c_rarg7, Address(fp, thread_off * wordSize));
    __ sd(c_rarg6, Address(fp, parameter_size_off * wordSize));
    __ sd(c_rarg5, Address(fp, parameters_off * wordSize));
    __ sd(c_rarg4, Address(fp, entry_point_off * wordSize));
    __ sd(c_rarg3, Address(fp, method_off * wordSize));
    __ sd(c_rarg2, Address(fp, result_type_off * wordSize));
    __ sd(c_rarg1, Address(fp, result_off * wordSize));
    __ sd(c_rarg0, Address(fp, call_wrapper_off * wordSize));

    // Save callee-saved integer registers
    __ sd(x27, Address(fp, s11_off * wordSize));
    __ sd(x26, Address(fp, s10_off * wordSize));
    __ sd(x25, Address(fp, s9_off * wordSize));
    __ sd(x24, Address(fp, s8_off * wordSize));
    __ sd(x23, Address(fp, s7_off * wordSize));
    __ sd(x22, Address(fp, s6_off * wordSize));
    __ sd(x21, Address(fp, s5_off * wordSize));
    __ sd(x20, Address(fp, s4_off * wordSize));
    __ sd(x19, Address(fp, s3_off * wordSize));
    __ sd(x18, Address(fp, s2_off * wordSize));
    __ sd(x9,  Address(fp, s1_off * wordSize));

    // Save callee-saved float registers
    __ fsd(f27, Address(fp, fs11_off * wordSize));
    __ fsd(f26, Address(fp, fs10_off * wordSize));
    __ fsd(f25, Address(fp, fs9_off * wordSize));
    __ fsd(f24, Address(fp, fs8_off * wordSize));
    __ fsd(f23, Address(fp, fs7_off * wordSize));
    __ fsd(f22, Address(fp, fs6_off * wordSize));
    __ fsd(f21, Address(fp, fs5_off * wordSize));
    __ fsd(f20, Address(fp, fs4_off * wordSize));
    __ fsd(f19, Address(fp, fs3_off * wordSize));
    __ fsd(f18, Address(fp, fs2_off * wordSize));
    __ fsd(f9,  Address(fp, fs1_off * wordSize));
    __ fsd(f8,  Address(fp, fs0_off * wordSize));

    // Install JavaThread in dedicated register
    __ mv(xthread, c_rarg7);
    // Install Method in dedicated register
    __ mv(xmethod, c_rarg3);

    // Set up compressed oop base
    __ reinit_heapbase();

#ifdef ASSERT
    // Check for pending exceptions before entering Java
    {
      Label L;
      __ ld(t0, Address(xthread, in_bytes(Thread::pending_exception_offset())));
      __ beqz(t0, L);
      __ stop("StubRoutines::call_stub: entered with pending exception");
      __ bind(L);
    }
#endif

    // Pass parameters if any
    __ mv(esp, sp);
    __ slli(t0, c_rarg6, LogBytesPerWord);
    __ sub(t0, sp, t0); // Move SP out of the way
    __ andi(sp, t0, -16);

    Label parameters_done;
    __ beqz(c_rarg6, parameters_done);

    Label loop;
    __ bind(loop);
    __ ld(t0, Address(c_rarg5, 0));
    __ addi(c_rarg5, c_rarg5, wordSize);
    __ subi(c_rarg6, c_rarg6, 1);
    __ push_reg(t0);
    __ bgtz(c_rarg6, loop);

    __ bind(parameters_done);

    // Call Java entry point:
    //   xmethod: Method*
    //   x19_sender_sp: sender sp
    __ mv(x19_sender_sp, sp);
    __ jalr(ra, c_rarg4, 0);

    // Exception handling code uses return_address to identify entry frames
    return_address = __ pc();

    // Store result depending on result type
    __ ld(a1, Address(fp, result_off * wordSize));
    __ ld(a2, Address(fp, result_type_off * wordSize));

    Label is_long, is_float, is_double, exit;
    __ li(t0, T_OBJECT); __ beq(a2, t0, is_long);
    __ li(t0, T_LONG);   __ beq(a2, t0, is_long);
    __ li(t0, T_FLOAT);  __ beq(a2, t0, is_float);
    __ li(t0, T_DOUBLE); __ beq(a2, t0, is_double);

    // Default: T_INT (and smaller types)
    __ sw(a0, Address(a1, 0));
    __ j(exit);

    __ bind(is_long);
    __ sd(a0, Address(a1, 0));
    __ j(exit);

    __ bind(is_float);
    __ fsw(fa0, Address(a1, 0));
    __ j(exit);

    __ bind(is_double);
    __ fsd(fa0, Address(a1, 0));
    __ j(exit);

    __ bind(exit);

    // Restore sp to end of save area
    __ addi(sp, fp, sp_after_call_off * wordSize);

#ifdef ASSERT
    // Verify thread register has not been corrupted
    {
      Label L;
      __ ld(t0, Address(fp, thread_off * wordSize));
      __ beq(xthread, t0, L);
      __ stop("StubRoutines::call_stub: threads must correspond");
      __ bind(L);
    }
#endif

    // Restore callee-saved float registers
    __ fld(f8,  Address(fp, fs0_off * wordSize));
    __ fld(f9,  Address(fp, fs1_off * wordSize));
    __ fld(f18, Address(fp, fs2_off * wordSize));
    __ fld(f19, Address(fp, fs3_off * wordSize));
    __ fld(f20, Address(fp, fs4_off * wordSize));
    __ fld(f21, Address(fp, fs5_off * wordSize));
    __ fld(f22, Address(fp, fs6_off * wordSize));
    __ fld(f23, Address(fp, fs7_off * wordSize));
    __ fld(f24, Address(fp, fs8_off * wordSize));
    __ fld(f25, Address(fp, fs9_off * wordSize));
    __ fld(f26, Address(fp, fs10_off * wordSize));
    __ fld(f27, Address(fp, fs11_off * wordSize));

    // Restore callee-saved integer registers
    __ ld(x9,  Address(fp, s1_off * wordSize));
    __ ld(x18, Address(fp, s2_off * wordSize));
    __ ld(x19, Address(fp, s3_off * wordSize));
    __ ld(x20, Address(fp, s4_off * wordSize));
    __ ld(x21, Address(fp, s5_off * wordSize));
    __ ld(x22, Address(fp, s6_off * wordSize));
    __ ld(x23, Address(fp, s7_off * wordSize));
    __ ld(x24, Address(fp, s8_off * wordSize));
    __ ld(x25, Address(fp, s9_off * wordSize));
    __ ld(x26, Address(fp, s10_off * wordSize));
    __ ld(x27, Address(fp, s11_off * wordSize));

    // Leave frame and return to C++ caller
    __ leave();
    __ ret();

    return start;
  }

  // -------------------------------------------------------------
  // Catch Exception Stub
  // -------------------------------------------------------------
  // a0: exception oop
  address generate_catch_exception() {
    StubCodeMark mark(this, "StubRoutines", "catch_exception");
    address start = __ pc();

#ifdef ASSERT
    {
      Label L;
      __ ld(t0, Address(fp, thread_off * wordSize));
      __ beq(xthread, t0, L);
      __ stop("StubRoutines::catch_exception: threads must correspond");
      __ bind(L);
    }
#endif

    // Set pending exception in JavaThread
    __ sd(a0, Address(xthread, in_bytes(Thread::pending_exception_offset())));
    __ movptr(t0, (intptr_t)__FILE__);
    __ sd(t0, Address(xthread, in_bytes(Thread::exception_file_offset())));
    __ li(t0, __LINE__);
    __ sw(t0, Address(xthread, in_bytes(Thread::exception_line_offset())));

    // Complete return to VM
    assert(StubRoutines::_call_stub_return_address != NULL,
           "_call_stub_return_address must have been generated before");
    __ jmp(StubRoutines::_call_stub_return_address);

    return start;
  }

  // -------------------------------------------------------------
  // Forward Exception Stub
  // -------------------------------------------------------------
  // Entry: ra contains the return PC into Java (throwing PC)
  address generate_forward_exception() {
    StubCodeMark mark(this, "StubRoutines", "forward_exception");
    address start = __ pc();

#ifdef ASSERT
    {
      Label L;
      __ ld(t0, Address(xthread, in_bytes(Thread::pending_exception_offset())));
      __ bnez(t0, L);
      __ stop("StubRoutines::forward_exception: no pending exception");
      __ bind(L);
    }
#endif

    // Save throwing PC across VM call on stack (must NOT clobber callee-saved x9!)
    __ push_reg(RegSet::of(ra), sp);

    // Call runtime to find handler address
    __ call_VM_leaf(CAST_FROM_FN_PTR(address,
                         SharedRuntime::exception_handler_for_return_address),
                    xthread, ra);

    // Handler returned in a0; move to t1
    __ mv(t1, a0);
    // Restore throwing PC
    __ pop_reg(RegSet::of(ra), sp);
    __ mv(a3, ra);

    // Load exception and clear pending exception
    __ ld(a0, Address(xthread, in_bytes(Thread::pending_exception_offset())));
    __ sd(zr, Address(xthread, in_bytes(Thread::pending_exception_offset())));

    // Jump to exception handler:
    //   a0: exception oop
    //   a3: throwing pc
    //   ra: throwing pc
    //   t1: handler pc
    __ jalr(zr, t1, 0);

    return start;
  }

  // -------------------------------------------------------------
  // Throw Exception Helper
  // -------------------------------------------------------------
#undef __
#define __ masm->

  address generate_throw_exception(const char* name,
                                   address runtime_entry,
                                   Register arg1 = noreg,
                                   Register arg2 = noreg) {
    enum layout {
      fp_off = 0,
      fp_off2,
      return_off,
      return_off2,
      framesize // inclusive of return address, in 4-byte compiler stack slots
    };

    int insts_size = 512;
    int locs_size  = 64;

    CodeBuffer code(name, insts_size, locs_size);
    OopMapSet* oop_maps  = new OopMapSet();
    MacroAssembler* masm = new MacroAssembler(&code);

    address start = __ pc();

    __ enter();
    int frame_complete = __ pc() - start;

    Label retaddr;
    __ set_last_Java_frame(sp, fp, retaddr, t0);

    // Set arguments
    if (arg1 != noreg) {
      assert(arg2 != c_rarg1, "clobbered");
      __ mv(c_rarg1, arg1);
    }
    if (arg2 != noreg) {
      __ mv(c_rarg2, arg2);
    }
    __ mv(c_rarg0, xthread);
    __ call(runtime_entry);
    __ bind(retaddr);

    // Generate oop map (framesize in 4-byte compiler stack slots)
    OopMap* map = new OopMap(framesize, 0);
    oop_maps->add_gc_map(__ pc() - start, map);

    __ reset_last_Java_frame(true);
    __ leave();

#ifdef ASSERT
    Label L;
    __ ld(t0, Address(xthread, in_bytes(Thread::pending_exception_offset())));
    __ bnez(t0, L);
    __ should_not_reach_here();
    __ bind(L);
#endif

    __ far_jump(RuntimeAddress(StubRoutines::forward_exception_entry()));

    masm->flush();

    RuntimeStub* stub =
      RuntimeStub::new_runtime_stub(name,
                                    &code,
                                    frame_complete,
                                    (framesize >> (LogBytesPerWord - LogBytesPerInt)),
                                    oop_maps, false);
    return stub->entry_point();
  }

#undef __
#define __ _masm->

  // -------------------------------------------------------------
  // Verify OOP Stub
  // -------------------------------------------------------------
  address generate_verify_oop() {
    StubCodeMark mark(this, "StubRoutines", "verify_oop");
    address start = __ pc();

    Label exit, error;

    // Save registers on C stack (sp) with 16-byte alignment
    __ addi(sp, sp, -16);
    __ sd(a1, Address(sp, 8));
    __ sd(a2, Address(sp, 0));

    // Object is in a0. If obj == NULL, it is OK.
    __ beqz(a0, exit);

    // Check if oop is in valid heap memory range
    __ li(a1, (intptr_t)Universe::verify_oop_mask());
    __ andr(a2, a0, a1);
    __ li(a1, (intptr_t)Universe::verify_oop_bits());
    __ bne(a2, a1, error);

    // Load klass from mark / klass word
    __ ld(a1, Address(a0, oopDesc::klass_offset_in_bytes()));
    __ beqz(a1, error);

    __ bind(exit);
    __ ld(a2, Address(sp, 0));
    __ ld(a1, Address(sp, 8));
    __ addi(sp, sp, 16);
    __ ret();

    __ bind(error);
    __ stop("broken oop");
    return start;
  }

  // -------------------------------------------------------------
  // SafeFetch Stubs
  // -------------------------------------------------------------
  void generate_safefetch(const char* name, int size, address* entry,
                          address* fault_pc, address* continuation_pc) {
    StubCodeMark mark(this, "StubRoutines", name);
    *entry = __ pc();
    *fault_pc = __ pc();
    switch (size) {
      case 4:
        __ lw(c_rarg1, Address(c_rarg0, 0));
        break;
      case 8:
        __ ld(c_rarg1, Address(c_rarg0, 0));
        break;
      default:
        ShouldNotReachHere();
    }
    *continuation_pc = __ pc();
    __ mv(a0, c_rarg1);
    __ ret();
  }

  // -------------------------------------------------------------
  // Zero Longs & Zero Blocks Stubs
  // -------------------------------------------------------------
  // Inputs: c_rarg0 = to (HeapWord*), c_rarg1 = count (in words)
  address generate_zero_longs() {
    StubCodeMark mark(this, "StubRoutines", "zero_longs");
    address start = __ pc();

    Label done, loop;
    __ beqz(c_rarg1, done);

    __ bind(loop);
    __ sd(zr, Address(c_rarg0, 0));
    __ addi(c_rarg0, c_rarg0, wordSize);
    __ addi(c_rarg1, c_rarg1, -1);
    __ bgtz(c_rarg1, loop);

    __ bind(done);
    __ ret();
    return start;
  }

  // The inner part of zero_words().
  //
  // Inputs:
  // x28: the HeapWord-aligned base address of an array to zero.
  // x29: the count in HeapWords, x29 > 0.
  //
  // Returns x28 and x29, adjusted for the caller to clear.
  // x28: the base address of the tail of words left to clear.
  // x29: the number of words in the tail.
  //      x29 < MacroAssembler::zero_words_block_size.
  address generate_zero_blocks() {
    Label done;

    const Register base = x28, cnt = x29;

    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "zero_blocks");
    address start = __ pc();

    if (UseZicboz) {
      Label align_loop, aligned_check, cbo_loop, sd_fallback;
      int block_bytes = (int)CacheLineSize;
      int block_words = block_bytes / wordSize;

      __ andi(t0, base, block_bytes - 1);
      __ beqz(t0, aligned_check);

      // t1 = words needed to reach next CacheLineSize boundary (1 <= t1 < block_words)
      __ li(t1, block_bytes);
      __ sub(t1, t1, t0);
      __ srli(t1, t1, LogBytesPerWord);

      // Fallback to sd loop unless at least one full cache block remains after alignment
      __ addi(t0, t1, block_words);
      __ bltu(cnt, t0, sd_fallback);

      __ sub(cnt, cnt, t1);
      __ bind(align_loop);
      __ sd(zr, Address(base, 0));
      __ addi(base, base, wordSize);
      __ addi(t1, t1, -1);
      __ bnez(t1, align_loop);

      __ bind(aligned_check);
      __ li(t0, block_words);
      __ bltu(cnt, t0, sd_fallback);

      __ sub(cnt, cnt, t0);
      __ bind(cbo_loop);
      __ cbo_zero(base);
      if (block_bytes <= 1024) {
        __ addi(base, base, block_bytes);
      } else {
        __ addi(base, base, block_bytes / 2);
        __ addi(base, base, block_bytes / 2);
      }
      __ sub(cnt, cnt, t0);
      __ bgez(cnt, cbo_loop);
      __ add(cnt, cnt, t0);

      __ bind(sd_fallback);
    }

    {
      // Clear the remaining blocks.
      Label loop;
      __ sub(cnt, cnt, MacroAssembler::zero_words_block_size);
      __ bltz(cnt, done);
      __ bind(loop);
      for (int i = 0; i < MacroAssembler::zero_words_block_size; i++) {
        __ sd(zr, Address(base, 0));
        __ add(base, base, 8);
      }
      __ sub(cnt, cnt, MacroAssembler::zero_words_block_size);
      __ bgez(cnt, loop);
      __ bind(done);
      __ add(cnt, cnt, MacroAssembler::zero_words_block_size);
    }

    __ ret();

    return start;
  }

  // -------------------------------------------------------------
  // Array Write Pre/Post Barriers for OOP Array Copy
  // [JDK8u RISC-V Port Backport Note]
  // Combines JDK 8u AArch64 BarrierSet dispatch (G1 SATB + CardTable + CMS StoreStore)
  // with JDK 19 GA RISC-V register-set preservation and card-marking loop.
  // -------------------------------------------------------------
  void gen_write_ref_array_pre_barrier(Register addr, Register count, bool dest_uninitialized, RegSet saved_regs) {
    BarrierSet* bs = Universe::heap()->barrier_set();
    switch (bs->kind()) {
#if INCLUDE_ALL_GCS
      case BarrierSet::G1SATBCT:
      case BarrierSet::G1SATBCTLogging:
        if (!dest_uninitialized) {
          Label done;
          Address in_progress(xthread, in_bytes(JavaThread::satb_mark_queue_offset() +
                                               PtrQueue::byte_offset_of_active()));
          if (in_bytes(PtrQueue::byte_width_of_active()) == 4) {
            __ lwu(t0, in_progress);
          } else {
            assert(in_bytes(PtrQueue::byte_width_of_active()) == 1, "Assumption");
            __ lbu(t0, in_progress);
          }
          __ beqz(t0, done);

          __ push_reg(saved_regs, sp);
          if (count == c_rarg0) {
            if (addr == c_rarg1) {
              __ mv(t0, c_rarg0);
              __ mv(c_rarg0, c_rarg1);
              __ mv(c_rarg1, t0);
            } else {
              __ mv(c_rarg1, count);
              __ mv(c_rarg0, addr);
            }
          } else {
            __ mv(c_rarg0, addr);
            __ mv(c_rarg1, count);
          }
          __ call_VM_leaf(CAST_FROM_FN_PTR(address, BarrierSet::static_write_ref_array_pre), 2);
          __ pop_reg(saved_regs, sp);
          __ bind(done);
        }
        break;
#endif // INCLUDE_ALL_GCS
      case BarrierSet::CardTableModRef:
      case BarrierSet::CardTableExtension:
      case BarrierSet::ModRef:
        break;
      default:
        ShouldNotReachHere();
    }
  }

  void gen_write_ref_array_post_barrier(Register start, Register count, Register scratch, RegSet saved_regs) {
    assert_different_registers(start, count, scratch, t1);
    Label L_done;

    __ beqz(count, L_done);

    BarrierSet* bs = Universe::heap()->barrier_set();
    switch (bs->kind()) {
#if INCLUDE_ALL_GCS
      case BarrierSet::G1SATBCT:
      case BarrierSet::G1SATBCTLogging:
        {
          __ push_reg(saved_regs, sp);
          if (count == c_rarg0) {
            if (start == c_rarg1) {
              __ mv(t0, c_rarg0);
              __ mv(c_rarg0, c_rarg1);
              __ mv(c_rarg1, t0);
            } else {
              __ mv(c_rarg1, count);
              __ mv(c_rarg0, start);
            }
          } else {
            __ mv(c_rarg0, start);
            __ mv(c_rarg1, count);
          }
          __ call_VM_leaf(CAST_FROM_FN_PTR(address, BarrierSet::static_write_ref_array_post), 2);
          __ pop_reg(saved_regs, sp);
        }
        break;
#endif // INCLUDE_ALL_GCS
      case BarrierSet::CardTableModRef:
      case BarrierSet::CardTableExtension:
        {
          Label L_loop;
          const Register end = t1;

          // end = start + (count << LogBytesPerHeapOop) - BytesPerHeapOop
          __ slli(end, count, LogBytesPerHeapOop);
          __ add(end, start, end);
          __ subi(end, end, BytesPerHeapOop);

          __ srli(start, start, CardTableModRefBS::card_shift);
          __ srli(end, end, CardTableModRefBS::card_shift);
          __ sub(count, end, start); // number of cards - 1

          __ load_byte_map_base(scratch);
          __ add(start, start, scratch);
          if (UseConcMarkSweepGC) {
            __ membar(MacroAssembler::StoreStore);
          }
          __ bind(L_loop);
          __ add(scratch, start, count);
          __ sb(zr, Address(scratch, 0));
          __ subi(count, count, 1);
          __ bgez(count, L_loop);
        }
        break;
      case BarrierSet::ModRef:
        break;
      default:
        ShouldNotReachHere();
    }
    __ bind(L_done);
  }

  // -------------------------------------------------------------
  // Bulk 32B/8B Memory Copy
  // -------------------------------------------------------------
  typedef void (MacroAssembler::*copy_insn)(Register Rd, Address adr, Register temp);

  void copy_memory_v(Register s, Register d, Register count, int step) {
    bool is_backward = step < 0;
    int granularity = uabs(step);

    const Register src = x30, dst = x31, vl = x14, cnt = x15, tmp1 = x16, tmp2 = x17;
    assert_different_registers(s, d, cnt, vl, tmp1, tmp2);
    Assembler::SEW sew = Assembler::elembytes_to_sew(granularity);
    const Assembler::LMUL lmul = Assembler::m4;
    Label loop_forward, loop_backward, done;

    __ beqz(count, done);
    __ mv(dst, d);
    __ mv(src, s);
    __ mv(cnt, count);

    __ bind(loop_forward);
    __ vsetvli(vl, cnt, sew, lmul);
    if (is_backward) {
      __ bne(vl, cnt, loop_backward);
    }

    __ vlex_v(v0, src, sew);
    __ sub(cnt, cnt, vl);
    if (sew != Assembler::e8) {
      // when sew == e8 (e.g., elem size is 1 byte), slli R, R, 0 is a nop and unnecessary
      __ slli(vl, vl, sew);
    }
    __ add(src, src, vl);

    __ vsex_v(v0, dst, sew);
    __ add(dst, dst, vl);
    __ bnez(cnt, loop_forward);

    if (is_backward) {
      __ j(done);

      __ bind(loop_backward);
      __ sub(t0, cnt, vl);
      if (sew != Assembler::e8) {
        // when sew == e8 (e.g., elem size is 1 byte), slli R, R, 0 is a nop and unnecessary
        __ slli(t0, t0, sew);
      }
      __ add(tmp1, s, t0);
      __ vlex_v(v0, tmp1, sew);
      __ add(tmp2, d, t0);
      __ vsex_v(v0, tmp2, sew);
      __ sub(cnt, cnt, vl);
      __ bnez(cnt, loop_forward);
    }
    __ bind(done);
  }

  void copy_memory(bool is_aligned, Register s, Register d,
                   Register count, Register tmp, int step) {
    if (UseRVV) {
      copy_memory_v(s, d, count, step);
      return;
    }

    bool is_backwards = step < 0;
    int granularity = uabs(step);

    const Register src = x30, dst = x31, cnt = x15, tmp3 = x16, tmp4 = x17, tmp5 = x14, tmp6 = x13;

    Label same_aligned;
    Label copy_big, copy32_loop, copy8_loop, copy_small, done;

    copy_insn ld_arr = NULL, st_arr = NULL;
    switch (granularity) {
      case 1:
        ld_arr = (copy_insn)&MacroAssembler::lbu;
        st_arr = (copy_insn)&MacroAssembler::sb;
        break;
      case 2:
        ld_arr = (copy_insn)&MacroAssembler::lhu;
        st_arr = (copy_insn)&MacroAssembler::sh;
        break;
      case 4:
        ld_arr = (copy_insn)&MacroAssembler::lwu;
        st_arr = (copy_insn)&MacroAssembler::sw;
        break;
      case 8:
        ld_arr = (copy_insn)&MacroAssembler::ld;
        st_arr = (copy_insn)&MacroAssembler::sd;
        break;
      default:
        ShouldNotReachHere();
    }

    __ beqz(count, done);
    __ slli(cnt, count, exact_log2(granularity));
    if (is_backwards) {
      __ add(src, s, cnt);
      __ add(dst, d, cnt);
    } else {
      __ mv(src, s);
      __ mv(dst, d);
    }

    if (is_aligned) {
      __ subi(t0, cnt, 32);
      __ bgez(t0, copy32_loop);
      __ subi(t0, cnt, 8);
      __ bgez(t0, copy8_loop);
      __ j(copy_small);
    } else {
      __ mv(t0, 16);
      __ blt(cnt, t0, copy_small);

      __ xorr(t0, src, dst);
      __ andi(t0, t0, 0b111);
      __ bnez(t0, copy_small);

      __ bind(same_aligned);
      __ andi(t0, src, 0b111);
      __ beqz(t0, copy_big);
      if (is_backwards) {
        __ addi(src, src, step);
        __ addi(dst, dst, step);
      }
      (_masm->*ld_arr)(tmp3, Address(src), t0);
      (_masm->*st_arr)(tmp3, Address(dst), t0);
      if (!is_backwards) {
        __ addi(src, src, step);
        __ addi(dst, dst, step);
      }
      __ subi(cnt, cnt, granularity);
      __ beqz(cnt, done);
      __ j(same_aligned);

      __ bind(copy_big);
      __ mv(t0, 32);
      __ blt(cnt, t0, copy8_loop);
    }

    __ bind(copy32_loop);
    if (is_backwards) {
      __ subi(src, src, wordSize * 4);
      __ subi(dst, dst, wordSize * 4);
    }
    // we first load 32 bytes, then write it, so the direction here doesn't matter
    __ ld(tmp3, Address(src, 0));
    __ ld(tmp4, Address(src, 8));
    __ ld(tmp5, Address(src, 16));
    __ ld(tmp6, Address(src, 24));

    __ sd(tmp3, Address(dst, 0));
    __ sd(tmp4, Address(dst, 8));
    __ sd(tmp5, Address(dst, 16));
    __ sd(tmp6, Address(dst, 24));

    if (!is_backwards) {
      __ addi(src, src, wordSize * 4);
      __ addi(dst, dst, wordSize * 4);
    }
    __ subi(t0, cnt, 32 + wordSize * 4);
    __ subi(cnt, cnt, wordSize * 4);
    __ bgez(t0, copy32_loop); // cnt >= 32, do next loop

    __ beqz(cnt, done); // if that's all - done

    __ subi(t0, cnt, 8); // if not - copy the remainder
    __ bltz(t0, copy_small); // cnt < 8, go to copy_small, else fall through to copy8_loop

    __ bind(copy8_loop);
    if (is_backwards) {
      __ subi(src, src, wordSize);
      __ subi(dst, dst, wordSize);
    }
    __ ld(tmp3, Address(src, 0));
    __ sd(tmp3, Address(dst, 0));

    if (!is_backwards) {
      __ addi(src, src, wordSize);
      __ addi(dst, dst, wordSize);
    }
    __ subi(t0, cnt, 8 + wordSize);
    __ subi(cnt, cnt, wordSize);
    __ bgez(t0, copy8_loop); // cnt >= 8, do next loop

    __ beqz(cnt, done); // if that's all - done

    __ bind(copy_small);
    if (is_backwards) {
      __ addi(src, src, step);
      __ addi(dst, dst, step);
    }

    (_masm->*ld_arr)(tmp3, Address(src), t0);
    (_masm->*st_arr)(tmp3, Address(dst), t0);

    if (!is_backwards) {
      __ addi(src, src, step);
      __ addi(dst, dst, step);
    }
    __ subi(cnt, cnt, granularity);
    __ bgtz(cnt, copy_small);

    __ bind(done);
  }

  // -------------------------------------------------------------
  // Disjoint Array Copy
  // -------------------------------------------------------------
  address generate_disjoint_copy(size_t elem_size, bool aligned, bool is_oop, address* entry,
                                 const char* name, bool dest_uninitialized = false) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();
    if (entry != NULL) {
      *entry = __ pc();
      BLOCK_COMMENT("Entry:");
    }

    Register s   = c_rarg0;
    Register d   = c_rarg1;
    Register cnt = c_rarg2;

    if (is_oop) {
      gen_write_ref_array_pre_barrier(d, cnt, dest_uninitialized, RegSet::of(s, d, cnt));
      __ push_reg(RegSet::of(d, cnt), sp);
    }

    copy_memory(aligned, s, d, cnt, t0, elem_size);

    if (is_oop) {
      __ pop_reg(RegSet::of(d, cnt), sp);
      gen_write_ref_array_post_barrier(d, cnt, t0, RegSet());
    }

    __ mv(a0, zr);
    __ leave();
    __ ret();
    return start;
  }

  // -------------------------------------------------------------
  // Conjoint Array Copy
  // -------------------------------------------------------------
  address generate_conjoint_copy(size_t elem_size, bool aligned, bool is_oop, address nooverlap_target,
                                 address* entry, const char* name,
                                 bool dest_uninitialized = false) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();
    if (entry != NULL) {
      *entry = __ pc();
      BLOCK_COMMENT("Entry:");
    }

    Register s   = c_rarg0;
    Register d   = c_rarg1;
    Register cnt = c_rarg2;

    // use fwd copy when (d-s) above_equal (count*size)
    __ sub(t0, d, s);
    __ slli(t1, cnt, exact_log2(elem_size));
    __ bgeu(t0, t1, nooverlap_target);

    if (is_oop) {
      gen_write_ref_array_pre_barrier(d, cnt, dest_uninitialized, RegSet::of(s, d, cnt));
      __ push_reg(RegSet::of(d, cnt), sp);
    }

    copy_memory(aligned, s, d, cnt, t0, -elem_size);

    if (is_oop) {
      __ pop_reg(RegSet::of(d, cnt), sp);
      gen_write_ref_array_post_barrier(d, cnt, t0, RegSet());
    }

    __ mv(a0, zr);
    __ leave();
    __ ret();
    return start;
  }

  // Helper for generating a dynamic type check in arraycopy stubs.
  // Smashes t0, t1.
  void generate_type_check(Register sub_klass,
                           Register super_check_offset,
                           Register super_klass,
                           Label& L_success) {
    assert_different_registers(sub_klass, super_check_offset, super_klass);
    BLOCK_COMMENT("type_check:");
    Label L_miss;
    __ check_klass_subtype_fast_path(sub_klass, super_klass, noreg, &L_success, &L_miss, NULL, super_check_offset);
    __ check_klass_subtype_slow_path(sub_klass, super_klass, noreg, noreg, &L_success, NULL);
    // Fall through on failure
    __ bind(L_miss);
  }

  // Generate checkcasting array copy stub:
  //   c_rarg0   - source array element address (from)
  //   c_rarg1   - destination array element address (to)
  //   c_rarg2   - element count (ssize_t, can be zero)
  //   c_rarg3   - size_t ckoff (super_check_offset)
  //   c_rarg4   - Klass* ckval (super_klass)
  // Output:
  //   x10 ==  0    - success
  //   x10 == -1^K  - failure, where K is partial transfer count
  address generate_checkcast_copy(const char* name, address* entry,
                                  bool dest_uninitialized = false) {
    Label L_load_element, L_store_element, L_do_card_marks, L_done, L_done_pop;

    const Register from        = c_rarg0;
    const Register to          = c_rarg1;
    const Register count       = c_rarg2;
    const Register ckoff       = c_rarg3;
    const Register ckval       = c_rarg4;

    const Register count_save  = x19;
    const Register start_to    = x18;
    const Register copied_oop  = x7;
    const Register r9_klass    = x9;

    assert_different_registers(from, to, count, ckoff, ckval, start_to,
                               copied_oop, r9_klass, count_save);

    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();

    __ enter();

    if (entry != NULL) {
      *entry = __ pc();
      BLOCK_COMMENT("Entry:");
    }

    __ beqz(count, L_done);

    __ push_reg(RegSet::of(x7, x9, x18, x19), sp);

#ifdef ASSERT
    BLOCK_COMMENT("assert consistent ckoff/ckval");
    { Label L;
      int sco_offset = in_bytes(Klass::super_check_offset_offset());
      __ lwu(start_to, Address(ckval, sco_offset));
      __ beq(ckoff, start_to, L);
      __ stop("super_check_offset inconsistent");
      __ bind(L);
    }
#endif // ASSERT

    gen_write_ref_array_pre_barrier(to, count, dest_uninitialized, RegSet::range(c_rarg0, c_rarg4));

    __ mv(count_save, count);
    __ mv(start_to, to);
    __ j(L_load_element);

    __ align(OptoLoopAlignment);

    __ bind(L_store_element);
    __ store_heap_oop(Address(to, 0), copied_oop);
    __ addi(to, to, UseCompressedOops ? 4 : 8);
    __ subi(count, count, 1);
    __ beqz(count, L_do_card_marks);

    __ bind(L_load_element);
    __ load_heap_oop(copied_oop, Address(from, 0));
    __ addi(from, from, UseCompressedOops ? 4 : 8);
    __ beqz(copied_oop, L_store_element);

    __ load_klass(r9_klass, copied_oop);
    generate_type_check(r9_klass, ckoff, ckval, L_store_element);

    // Type check failed after copying K = (count_save - count) elements.
    __ sub(count_save, count_save, count);     // K = partially copied oop count
    __ xori(count, count_save, -1);            // report (-1^K) to caller
    __ beqz(count_save, L_done_pop);

    __ bind(L_do_card_marks);
    gen_write_ref_array_post_barrier(start_to, count_save, t0, RegSet::of(count));

    __ bind(L_done_pop);
    __ pop_reg(RegSet::of(x7, x9, x18, x19), sp);

    __ bind(L_done);
    __ mv(x10, count);
    __ leave();
    __ ret();

    return start;
  }

  void arraycopy_range_checks(Register src,
                              Register src_pos,
                              Register dst,
                              Register dst_pos,
                              Register length,
                              Register temp,
                              Label& L_failed) {
    BLOCK_COMMENT("arraycopy_range_checks:");
    assert_different_registers(t0, temp);

    // if [src_pos + length > arrayOop(src)->length()] then FAIL
    __ lwu(t0, Address(src, arrayOopDesc::length_offset_in_bytes()));
    __ addw(temp, length, src_pos);
    __ bgtu(temp, t0, L_failed);

    // if [dst_pos + length > arrayOop(dst)->length()] then FAIL
    __ lwu(t0, Address(dst, arrayOopDesc::length_offset_in_bytes()));
    __ addw(temp, length, dst_pos);
    __ bgtu(temp, t0, L_failed);

    // Clean up high 32 bits of 'src_pos', 'dst_pos', and 'length'.
    __ zext_w(src_pos, src_pos);
    __ zext_w(dst_pos, dst_pos);
    __ zext_w(length, length);

    BLOCK_COMMENT("arraycopy_range_checks done");
  }

  address generate_unsafe_copy(const char* name,
                               address byte_copy_entry,
                               address short_copy_entry,
                               address int_copy_entry,
                               address long_copy_entry) {
    assert(byte_copy_entry != NULL && short_copy_entry != NULL &&
           int_copy_entry != NULL && long_copy_entry != NULL, "must be generated");
    Label L_long_aligned, L_int_aligned, L_short_aligned;
    const Register s = c_rarg0, d = c_rarg1, count = c_rarg2;

    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();

    __ orr(t0, s, d);
    __ orr(t0, t0, count);

    __ andi(t0, t0, BytesPerLong - 1);
    __ beqz(t0, L_long_aligned);
    __ andi(t0, t0, BytesPerInt - 1);
    __ beqz(t0, L_int_aligned);
    __ andi(t0, t0, 1);
    __ beqz(t0, L_short_aligned);
    __ j(RuntimeAddress(byte_copy_entry));

    __ bind(L_short_aligned);
    __ srli(count, count, LogBytesPerShort);
    __ j(RuntimeAddress(short_copy_entry));
    __ bind(L_int_aligned);
    __ srli(count, count, LogBytesPerInt);
    __ j(RuntimeAddress(int_copy_entry));
    __ bind(L_long_aligned);
    __ srli(count, count, LogBytesPerLong);
    __ j(RuntimeAddress(long_copy_entry));

    return start;
  }

  address generate_generic_copy(const char* name,
                                address byte_copy_entry, address short_copy_entry,
                                address int_copy_entry, address oop_copy_entry,
                                address long_copy_entry, address checkcast_copy_entry) {
    assert(byte_copy_entry != NULL && short_copy_entry != NULL &&
           int_copy_entry != NULL && oop_copy_entry != NULL &&
           long_copy_entry != NULL && checkcast_copy_entry != NULL, "must be generated");
    Label L_failed, L_objArray;
    Label L_copy_bytes, L_copy_shorts, L_copy_ints, L_copy_longs;

    const Register src        = c_rarg0;
    const Register src_pos    = c_rarg1;
    const Register dst        = c_rarg2;
    const Register dst_pos    = c_rarg3;
    const Register length     = c_rarg4;
    const Register dst_klass  = c_rarg5;

    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();

    // (1) src and dst must not be null.
    __ beqz(src, L_failed);
    // (2) src_pos must not be negative.
    __ sext_w(t0, src_pos);
    __ bltz(t0, L_failed);
    // (3) dst must not be null.
    __ beqz(dst, L_failed);
    // (4) dst_pos must not be negative.
    __ sext_w(t0, dst_pos);
    __ bltz(t0, L_failed);

    const Register scratch_length    = x28;
    const Register scratch_src_klass = x29;
    const Register lh                = x30;

    // (5) length must not be negative.
    __ sext_w(scratch_length, length);
    __ bltz(scratch_length, L_failed);

    __ load_klass(scratch_src_klass, src);

    const int lh_offset = in_bytes(Klass::layout_helper_offset());
    const jint objArray_lh = Klass::array_layout_helper(T_OBJECT);
    __ lw(lh, Address(scratch_src_klass, lh_offset));
    __ mv(t0, objArray_lh);
    __ beq(lh, t0, L_objArray);

    // if [src->klass() != dst->klass()] then return -1
    __ load_klass(t1, dst);
    __ bne(t1, scratch_src_klass, L_failed);

    // if [!src->is_Array()] (i.e. lh >= 0) then return -1
    __ bgez(lh, L_failed);

    arraycopy_range_checks(src, src_pos, dst, dst_pos, scratch_length,
                           t1, L_failed);

    // TypeArrayKlass
    const Register t0_offset = t0;
    const Register x30_elsize = lh;

    int lh_header_size_width = exact_log2(Klass::_lh_header_size_mask + 1);
    int lh_header_size_msb = Klass::_lh_header_size_shift + lh_header_size_width;
    __ slli(t0_offset, lh, 64 - lh_header_size_msb);
    __ srli(t0_offset, t0_offset, 64 - lh_header_size_width);

    __ add(src, src, t0_offset);
    __ add(dst, dst, t0_offset);

    const Register from  = c_rarg0;
    const Register to    = c_rarg1;
    const Register count = c_rarg2;

    __ bind(L_copy_bytes);
    __ andi(t0, x30_elsize, 2);
    __ bnez(t0, L_copy_ints);
    __ andi(t0, x30_elsize, 1);
    __ bnez(t0, L_copy_shorts);
    __ add(from, src, src_pos);
    __ add(to, dst, dst_pos);
    __ zext_w(count, scratch_length);
    __ j(RuntimeAddress(byte_copy_entry));

    __ bind(L_copy_shorts);
    __ shadd(from, src_pos, src, t0, 1);
    __ shadd(to, dst_pos, dst, t0, 1);
    __ zext_w(count, scratch_length);
    __ j(RuntimeAddress(short_copy_entry));

    __ bind(L_copy_ints);
    __ andi(t0, x30_elsize, 1);
    __ bnez(t0, L_copy_longs);
    __ shadd(from, src_pos, src, t0, 2);
    __ shadd(to, dst_pos, dst, t0, 2);
    __ zext_w(count, scratch_length);
    __ j(RuntimeAddress(int_copy_entry));

    __ bind(L_copy_longs);
    __ shadd(from, src_pos, src, t0, 3);
    __ shadd(to, dst_pos, dst, t0, 3);
    __ zext_w(count, scratch_length);
    __ j(RuntimeAddress(long_copy_entry));

    // ObjArrayKlass
    __ bind(L_objArray);
    Label L_plain_copy, L_checkcast_copy;
    __ load_klass(t2, dst);
    __ bne(scratch_src_klass, t2, L_checkcast_copy);

    arraycopy_range_checks(src, src_pos, dst, dst_pos, scratch_length,
                           t1, L_failed);

    __ shadd(from, src_pos, src, t0, LogBytesPerHeapOop);
    __ addi(from, from, arrayOopDesc::base_offset_in_bytes(T_OBJECT));
    __ shadd(to, dst_pos, dst, t0, LogBytesPerHeapOop);
    __ addi(to, to, arrayOopDesc::base_offset_in_bytes(T_OBJECT));
    __ zext_w(count, scratch_length);
    __ bind(L_plain_copy);
    __ j(RuntimeAddress(oop_copy_entry));

    __ bind(L_checkcast_copy);
    {
      __ lw(t0, Address(t2, lh_offset));
      __ mv(t1, objArray_lh);
      __ bne(t0, t1, L_failed);

      arraycopy_range_checks(src, src_pos, dst, dst_pos, scratch_length,
                             t2, L_failed);

      __ load_klass(dst_klass, dst);

      __ shadd(from, src_pos, src, t0, LogBytesPerHeapOop);
      __ addi(from, from, arrayOopDesc::base_offset_in_bytes(T_OBJECT));
      __ shadd(to, dst_pos, dst, t0, LogBytesPerHeapOop);
      __ addi(to, to, arrayOopDesc::base_offset_in_bytes(T_OBJECT));
      __ zext_w(count, length);
      const Register sco_temp = c_rarg3;

      const int sco_offset = in_bytes(Klass::super_check_offset_offset());
      __ lwu(sco_temp, Address(dst_klass, sco_offset));

      generate_type_check(scratch_src_klass, sco_temp, dst_klass, L_plain_copy);

      int ek_offset = in_bytes(ObjArrayKlass::element_klass_offset());
      __ ld(dst_klass, Address(dst_klass, ek_offset));
      __ lwu(sco_temp, Address(dst_klass, sco_offset));

      __ mv(c_rarg4, dst_klass);
      __ j(RuntimeAddress(checkcast_copy_entry));
    }

    __ bind(L_failed);
    __ li(x10, -1);
    __ leave();
    __ ret();

    return start;
  }

  address generate_fill(BasicType t, bool aligned, const char* name) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();

    const Register to        = c_rarg0;
    const Register value     = c_rarg1;
    const Register count     = c_rarg2;
    const Register cnt_words = x29;
    const Register tmp_reg   = t1;

    __ enter();

    Label L_fill_elements, L_exit1, L_exit2;

    __ sext_w(count, count);
    __ blez(count, L_exit2);

    int shift = -1;
    switch (t) {
      case T_BYTE:
        shift = 0;
        __ andi(value, value, 0xff);
        __ slli(tmp_reg, value, 8);
        __ orr(value, value, tmp_reg);
        __ slli(tmp_reg, value, 16);
        __ orr(value, value, tmp_reg);
        __ mv(tmp_reg, 8 >> shift);
        __ bltu(count, tmp_reg, L_fill_elements);
        break;
      case T_SHORT:
        shift = 1;
        __ zext(value, value, 16);
        __ slli(tmp_reg, value, 16);
        __ orr(value, value, tmp_reg);
        __ mv(tmp_reg, 8 >> shift);
        __ bltu(count, tmp_reg, L_fill_elements);
        break;
      case T_INT:
        shift = 2;
        __ mv(tmp_reg, 8 >> shift);
        __ bltu(count, tmp_reg, L_fill_elements);
        break;
      default:
        ShouldNotReachHere();
    }

    Label L_skip_align1, L_skip_align2, L_skip_align4;
    if (!aligned) {
      switch (t) {
        case T_BYTE:
          __ andi(t0, to, 1);
          __ beqz(t0, L_skip_align1);
          __ sb(value, Address(to, 0));
          __ addi(to, to, 1);
          __ addiw(count, count, -1);
          __ bind(L_skip_align1);
          // Fallthrough
        case T_SHORT:
          __ andi(t0, to, 2);
          __ beqz(t0, L_skip_align2);
          __ sh(value, Address(to, 0));
          __ addi(to, to, 2);
          __ addiw(count, count, -(2 >> shift));
          __ bind(L_skip_align2);
          // Fallthrough
        case T_INT:
          __ andi(t0, to, 4);
          __ beqz(t0, L_skip_align4);
          __ sw(value, Address(to, 0));
          __ addi(to, to, 4);
          __ addiw(count, count, -(4 >> shift));
          __ bind(L_skip_align4);
          break;
        default:
          ShouldNotReachHere();
      }
    }

    __ srliw(cnt_words, count, 3 - shift);
    __ zext_w(value, value);
    __ slli(tmp_reg, value, 32);
    __ orr(value, value, tmp_reg);

    __ slli(tmp_reg, cnt_words, 3 - shift);
    __ subw(count, count, tmp_reg);
    __ fill_words(to, cnt_words, value);

    if (t == T_BYTE || t == T_SHORT) {
      __ beqz(count, L_exit1);
      __ shadd(to, count, to, tmp_reg, shift);
      __ sd(value, Address(to, -8));
      __ bind(L_exit1);
      __ leave();
      __ ret();
    }

    Label L_fill_2, L_fill_4;
    __ bind(L_fill_elements);
    switch (t) {
      case T_BYTE:
        __ andi(t0, count, 1);
        __ beqz(t0, L_fill_2);
        __ sb(value, Address(to, 0));
        __ addi(to, to, 1);
        __ bind(L_fill_2);
        __ andi(t0, count, 2);
        __ beqz(t0, L_fill_4);
        __ sh(value, Address(to, 0));
        __ addi(to, to, 2);
        __ bind(L_fill_4);
        __ andi(t0, count, 4);
        __ beqz(t0, L_exit2);
        __ sw(value, Address(to, 0));
        break;
      case T_SHORT:
        __ andi(t0, count, 1);
        __ beqz(t0, L_fill_4);
        __ sh(value, Address(to, 0));
        __ addi(to, to, 2);
        __ bind(L_fill_4);
        __ andi(t0, count, 2);
        __ beqz(t0, L_exit2);
        __ sw(value, Address(to, 0));
        break;
      case T_INT:
        __ beqz(count, L_exit2);
        __ sw(value, Address(to, 0));
        break;
      default:
        ShouldNotReachHere();
    }
    __ bind(L_exit2);
    __ leave();
    __ ret();
    return start;
  }

  // -------------------------------------------------------------
  // Generate All Arraycopy Stubs
  // -------------------------------------------------------------
  void generate_arraycopy_stubs() {
    address entry;
    address entry_jbyte_arraycopy;
    address entry_jshort_arraycopy;
    address entry_jint_arraycopy;
    address entry_oop_arraycopy;
    address entry_jlong_arraycopy;
    address entry_checkcast_arraycopy;

    StubRoutines::riscv::_zero_longs  = generate_zero_longs();
    StubRoutines::riscv::_zero_blocks = generate_zero_blocks();

    // jbyte
    StubRoutines::_jbyte_disjoint_arraycopy         = generate_disjoint_copy(sizeof(jbyte), false, false, &entry, "jbyte_disjoint_arraycopy");
    StubRoutines::_jbyte_arraycopy                  = generate_conjoint_copy(sizeof(jbyte), false, false, entry, &entry_jbyte_arraycopy, "jbyte_arraycopy");
    StubRoutines::_arrayof_jbyte_disjoint_arraycopy = generate_disjoint_copy(sizeof(jbyte), true,  false, &entry, "arrayof_jbyte_disjoint_arraycopy");
    StubRoutines::_arrayof_jbyte_arraycopy          = generate_conjoint_copy(sizeof(jbyte), true,  false, entry, NULL, "arrayof_jbyte_arraycopy");

    // jshort
    StubRoutines::_jshort_disjoint_arraycopy         = generate_disjoint_copy(sizeof(jshort), false, false, &entry, "jshort_disjoint_arraycopy");
    StubRoutines::_jshort_arraycopy                  = generate_conjoint_copy(sizeof(jshort), false, false, entry, &entry_jshort_arraycopy, "jshort_arraycopy");
    StubRoutines::_arrayof_jshort_disjoint_arraycopy = generate_disjoint_copy(sizeof(jshort), true,  false, &entry, "arrayof_jshort_disjoint_arraycopy");
    StubRoutines::_arrayof_jshort_arraycopy          = generate_conjoint_copy(sizeof(jshort), true,  false, entry, NULL, "arrayof_jshort_arraycopy");

    // jint
    StubRoutines::_arrayof_jint_disjoint_arraycopy = generate_disjoint_copy(sizeof(jint), true,  false, &entry, "arrayof_jint_disjoint_arraycopy");
    StubRoutines::_arrayof_jint_arraycopy          = generate_conjoint_copy(sizeof(jint), true,  false, entry, &entry_jint_arraycopy, "arrayof_jint_arraycopy");
    StubRoutines::_jint_disjoint_arraycopy         = generate_disjoint_copy(sizeof(jint), false, false, &entry, "jint_disjoint_arraycopy");
    StubRoutines::_jint_arraycopy                  = generate_conjoint_copy(sizeof(jint), false, false, entry, &entry_jint_arraycopy, "jint_arraycopy");

    // jlong (always 8-byte aligned)
    StubRoutines::_arrayof_jlong_disjoint_arraycopy = generate_disjoint_copy(sizeof(jlong), true, false, &entry, "arrayof_jlong_disjoint_arraycopy");
    StubRoutines::_arrayof_jlong_arraycopy          = generate_conjoint_copy(sizeof(jlong), true, false, entry, &entry_jlong_arraycopy, "arrayof_jlong_arraycopy");
    StubRoutines::_jlong_disjoint_arraycopy         = StubRoutines::_arrayof_jlong_disjoint_arraycopy;
    StubRoutines::_jlong_arraycopy                  = StubRoutines::_arrayof_jlong_arraycopy;

    // oop
    size_t oop_size = UseCompressedOops ? sizeof(narrowOop) : sizeof(oop);
    bool aligned = !UseCompressedOops;
    StubRoutines::_arrayof_oop_disjoint_arraycopy = generate_disjoint_copy(oop_size, aligned, true, &entry, "arrayof_oop_disjoint_arraycopy", /*dest_uninitialized*/false);
    StubRoutines::_arrayof_oop_arraycopy          = generate_conjoint_copy(oop_size, aligned, true, entry, &entry_oop_arraycopy, "arrayof_oop_arraycopy", /*dest_uninitialized*/false);
    StubRoutines::_oop_disjoint_arraycopy         = StubRoutines::_arrayof_oop_disjoint_arraycopy;
    StubRoutines::_oop_arraycopy                  = StubRoutines::_arrayof_oop_arraycopy;

    StubRoutines::_arrayof_oop_disjoint_arraycopy_uninit = generate_disjoint_copy(oop_size, aligned, true, &entry, "arrayof_oop_disjoint_arraycopy_uninit", /*dest_uninitialized*/true);
    StubRoutines::_arrayof_oop_arraycopy_uninit          = generate_conjoint_copy(oop_size, aligned, true, entry, NULL, "arrayof_oop_arraycopy_uninit", /*dest_uninitialized*/true);
    StubRoutines::_oop_disjoint_arraycopy_uninit         = StubRoutines::_arrayof_oop_disjoint_arraycopy_uninit;
    StubRoutines::_oop_arraycopy_uninit                  = StubRoutines::_arrayof_oop_arraycopy_uninit;

    StubRoutines::_checkcast_arraycopy        = generate_checkcast_copy("checkcast_arraycopy", &entry_checkcast_arraycopy, /*dest_uninitialized*/false);
    StubRoutines::_checkcast_arraycopy_uninit = generate_checkcast_copy("checkcast_arraycopy_uninit", NULL, /*dest_uninitialized*/true);

    StubRoutines::_unsafe_arraycopy    = generate_unsafe_copy("unsafe_arraycopy",
                                                              entry_jbyte_arraycopy,
                                                              entry_jshort_arraycopy,
                                                              entry_jint_arraycopy,
                                                              entry_jlong_arraycopy);

    StubRoutines::_generic_arraycopy   = generate_generic_copy("generic_arraycopy",
                                                               entry_jbyte_arraycopy,
                                                               entry_jshort_arraycopy,
                                                               entry_jint_arraycopy,
                                                               entry_oop_arraycopy,
                                                               entry_jlong_arraycopy,
                                                               entry_checkcast_arraycopy);

    StubRoutines::_jbyte_fill          = generate_fill(T_BYTE,  false, "jbyte_fill");
    StubRoutines::_jshort_fill         = generate_fill(T_SHORT, false, "jshort_fill");
    StubRoutines::_jint_fill           = generate_fill(T_INT,   false, "jint_fill");
    StubRoutines::_arrayof_jbyte_fill  = generate_fill(T_BYTE,  true,  "arrayof_jbyte_fill");
    StubRoutines::_arrayof_jshort_fill = generate_fill(T_SHORT, true,  "arrayof_jshort_fill");
    StubRoutines::_arrayof_jint_fill   = generate_fill(T_INT,   true,  "arrayof_jint_fill");
  }

  // -------------------------------------------------------------
  // String Compare & IndexOf Stubs
  // -------------------------------------------------------------
  // code for comparing 16 bytes of strings with same encoding
  void compare_string_16_bytes_same(Label &DIFF1, Label &DIFF2) {
    const Register result = x10, str1 = x11, cnt1 = x12, str2 = x13, tmp1 = x28, tmp2 = x29, tmp4 = x7, tmp5 = x31;
    __ ld(tmp5, Address(str1));
    __ addi(str1, str1, 8);
    __ xorr(tmp4, tmp1, tmp2);
    __ ld(cnt1, Address(str2));
    __ addi(str2, str2, 8);
    __ bnez(tmp4, DIFF1);
    __ ld(tmp1, Address(str1));
    __ addi(str1, str1, 8);
    __ xorr(tmp4, tmp5, cnt1);
    __ ld(tmp2, Address(str2));
    __ addi(str2, str2, 8);
    __ bnez(tmp4, DIFF2);
  }

  // code for comparing 8 characters of strings with Latin1 and Utf16 encoding
  void compare_string_8_x_LU(Register tmpL, Register tmpU, Label &DIFF1,
                             Label &DIFF2) {
    const Register strU = x12, curU = x7, strL = x29, tmp = x30;
    __ ld(tmpL, Address(strL));
    __ addi(strL, strL, 8);
    __ ld(tmpU, Address(strU));
    __ addi(strU, strU, 8);
    __ inflate_lo32(tmp, tmpL);
    __ mv(t0, tmp);
    __ xorr(tmp, curU, t0);
    __ bnez(tmp, DIFF2);

    __ ld(curU, Address(strU));
    __ addi(strU, strU, 8);
    __ inflate_hi32(tmp, tmpL);
    __ mv(t0, tmp);
    __ xorr(tmp, tmpU, t0);
    __ bnez(tmp, DIFF1);
  }

  // x10  = result
  // x11  = str1
  // x12  = cnt1
  // x13  = str2
  // x14  = cnt2
  // x28  = tmp1
  // x29  = tmp2
  // x30  = tmp3
  address generate_compare_long_string_different_encoding(bool isLU) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", isLU ? "compare_long_string_different_encoding LU" : "compare_long_string_different_encoding UL");
    address entry = __ pc();
    Label SMALL_LOOP, TAIL, TAIL_LOAD_16, LOAD_LAST, DIFF1, DIFF2,
          DONE, CALCULATE_DIFFERENCE;
    const Register result = x10, str1 = x11, cnt1 = x12, str2 = x13, cnt2 = x14,
                   tmp1 = x28, tmp2 = x29, tmp3 = x30, tmp4 = x7, tmp5 = x31;
    RegSet spilled_regs = RegSet::of(tmp4, tmp5);

    // cnt2 == amount of characters left to compare
    // Check already loaded first 4 symbols
    __ inflate_lo32(tmp3, isLU ? tmp1 : tmp2);
    __ mv(isLU ? tmp1 : tmp2, tmp3);
    __ addi(str1, str1, isLU ? wordSize / 2 : wordSize);
    __ addi(str2, str2, isLU ? wordSize : wordSize / 2);
    __ sub(cnt2, cnt2, 8); // Already loaded 4 symbols. Last 4 is special case.
    __ push_reg(spilled_regs, sp);

    if (isLU) {
      __ add(str1, str1, cnt2);
      __ shadd(str2, cnt2, str2, t0, 1);
    } else {
      __ shadd(str1, cnt2, str1, t0, 1);
      __ add(str2, str2, cnt2);
    }
    __ xorr(tmp3, tmp1, tmp2);
    __ mv(tmp5, tmp2);
    __ bnez(tmp3, CALCULATE_DIFFERENCE);

    Register strU = isLU ? str2 : str1,
             strL = isLU ? str1 : str2,
             tmpU = isLU ? tmp5 : tmp1, // where to keep U for comparison
             tmpL = isLU ? tmp1 : tmp5; // where to keep L for comparison

    __ sub(tmp2, strL, cnt2); // strL pointer to load from
    __ slli(t0, cnt2, 1);
    __ sub(cnt1, strU, t0); // strU pointer to load from

    __ ld(tmp4, Address(cnt1));
    __ addi(cnt1, cnt1, 8);
    __ beqz(cnt2, LOAD_LAST); // no characters left except last load
    __ sub(cnt2, cnt2, 16);
    __ bltz(cnt2, TAIL);
    __ bind(SMALL_LOOP); // smaller loop
      __ sub(cnt2, cnt2, 16);
      compare_string_8_x_LU(tmpL, tmpU, DIFF1, DIFF2);
      compare_string_8_x_LU(tmpL, tmpU, DIFF1, DIFF2);
      __ bgez(cnt2, SMALL_LOOP);
      __ addi(t0, cnt2, 16);
      __ beqz(t0, LOAD_LAST);
    __ bind(TAIL); // 1..15 characters left until last load (last 4 characters)
      // Address of 8 bytes before last 4 characters in UTF-16 string
      __ shadd(cnt1, cnt2, cnt1, t0, 1);
      // Address of 16 bytes before last 4 characters in Latin1 string
      __ add(tmp2, tmp2, cnt2);
      __ ld(tmp4, Address(cnt1, -8));
      // last 16 characters before last load
      compare_string_8_x_LU(tmpL, tmpU, DIFF1, DIFF2);
      compare_string_8_x_LU(tmpL, tmpU, DIFF1, DIFF2);
      __ j(LOAD_LAST);
    __ bind(DIFF2);
      __ mv(tmpU, tmp4);
    __ bind(DIFF1);
      __ mv(tmpL, t0);
      __ j(CALCULATE_DIFFERENCE);
    __ bind(LOAD_LAST);
      // Last 4 UTF-16 characters are already pre-loaded into tmp4 by compare_string_8_x_LU.
      // No need to load it again
      __ mv(tmpU, tmp4);
      __ ld(tmpL, Address(strL));
      __ inflate_lo32(tmp3, tmpL);
      __ mv(tmpL, tmp3);
      __ xorr(tmp3, tmpU, tmpL);
      __ beqz(tmp3, DONE);

      // Find the first different characters in the longwords and
      // compute their difference.
    __ bind(CALCULATE_DIFFERENCE);
      __ ctzc_bit(tmp4, tmp3);
      __ srl(tmp1, tmp1, tmp4);
      __ srl(tmp5, tmp5, tmp4);
      __ andi(tmp1, tmp1, 0xFFFF);
      __ andi(tmp5, tmp5, 0xFFFF);
      __ sub(result, tmp1, tmp5);
    __ bind(DONE);
      __ pop_reg(spilled_regs, sp);
      __ ret();
    return entry;
  }

  // x10  = result
  // x11  = str1
  // x12  = cnt1
  // x13  = str2
  // x14  = cnt2
  // x28  = tmp1
  // x29  = tmp2
  // x30  = tmp3
  // x31  = tmp4
  address generate_compare_long_string_same_encoding(bool isLL) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", isLL ?
                      "compare_long_string_same_encoding LL" : "compare_long_string_same_encoding UU");
    address entry = __ pc();
    Label SMALL_LOOP, CHECK_LAST, DIFF2, TAIL,
          LENGTH_DIFF, DIFF, LAST_CHECK_AND_LENGTH_DIFF;
    const Register result = x10, str1 = x11, cnt1 = x12, str2 = x13, cnt2 = x14,
                   tmp1 = x28, tmp2 = x29, tmp3 = x30, tmp4 = x7, tmp5 = x31;
    RegSet spilled_regs = RegSet::of(tmp4, tmp5);

    // cnt1/cnt2 contains amount of characters to compare. cnt1 can be re-used
    // update cnt2 counter with already loaded 8 bytes
    __ sub(cnt2, cnt2, wordSize / (isLL ? 1 : 2));
    // update pointers, because of previous read
    __ add(str1, str1, wordSize);
    __ add(str2, str2, wordSize);
    // less than 16 bytes left?
    __ sub(cnt2, cnt2, isLL ? 16 : 8);
    __ push_reg(spilled_regs, sp);
    __ bltz(cnt2, TAIL);
    __ bind(SMALL_LOOP);
      compare_string_16_bytes_same(DIFF, DIFF2);
      __ sub(cnt2, cnt2, isLL ? 16 : 8);
      __ bgez(cnt2, SMALL_LOOP);
    __ bind(TAIL);
      __ addi(cnt2, cnt2, isLL ? 16 : 8);
      __ beqz(cnt2, LAST_CHECK_AND_LENGTH_DIFF);
      __ sub(cnt2, cnt2, isLL ? 8 : 4);
      __ blez(cnt2, CHECK_LAST);
      __ xorr(tmp4, tmp1, tmp2);
      __ bnez(tmp4, DIFF);
      __ ld(tmp1, Address(str1));
      __ addi(str1, str1, 8);
      __ ld(tmp2, Address(str2));
      __ addi(str2, str2, 8);
      __ sub(cnt2, cnt2, isLL ? 8 : 4);
    __ bind(CHECK_LAST);
      if (!isLL) {
        __ add(cnt2, cnt2, cnt2); // now in bytes
      }
      __ xorr(tmp4, tmp1, tmp2);
      __ bnez(tmp4, DIFF);
      __ add(str1, str1, cnt2);
      __ ld(tmp5, Address(str1));
      __ add(str2, str2, cnt2);
      __ ld(cnt1, Address(str2));
      __ xorr(tmp4, tmp5, cnt1);
      __ beqz(tmp4, LENGTH_DIFF);
      // Find the first different characters in the longwords and
      // compute their difference.
    __ bind(DIFF2);
      __ ctzc_bit(tmp3, tmp4, isLL); // count zero from lsb to msb
      __ srl(tmp5, tmp5, tmp3);
      __ srl(cnt1, cnt1, tmp3);
      if (isLL) {
        __ andi(tmp5, tmp5, 0xFF);
        __ andi(cnt1, cnt1, 0xFF);
      } else {
        __ andi(tmp5, tmp5, 0xFFFF);
        __ andi(cnt1, cnt1, 0xFFFF);
      }
      __ sub(result, tmp5, cnt1);
      __ j(LENGTH_DIFF);
    __ bind(DIFF);
      __ ctzc_bit(tmp3, tmp4, isLL); // count zero from lsb to msb
      __ srl(tmp1, tmp1, tmp3);
      __ srl(tmp2, tmp2, tmp3);
      if (isLL) {
        __ andi(tmp1, tmp1, 0xFF);
        __ andi(tmp2, tmp2, 0xFF);
      } else {
        __ andi(tmp1, tmp1, 0xFFFF);
        __ andi(tmp2, tmp2, 0xFFFF);
      }
      __ sub(result, tmp1, tmp2);
      __ j(LENGTH_DIFF);
    __ bind(LAST_CHECK_AND_LENGTH_DIFF);
      __ xorr(tmp4, tmp1, tmp2);
      __ bnez(tmp4, DIFF);
    __ bind(LENGTH_DIFF);
      __ pop_reg(spilled_regs, sp);
      __ ret();
    return entry;
  }

  void generate_compare_long_strings() {
    StubRoutines::riscv::_compare_long_string_LL = generate_compare_long_string_same_encoding(true);
    StubRoutines::riscv::_compare_long_string_UU = generate_compare_long_string_same_encoding(false);
    StubRoutines::riscv::_compare_long_string_LU = generate_compare_long_string_different_encoding(true);
    StubRoutines::riscv::_compare_long_string_UL = generate_compare_long_string_different_encoding(false);
  }

  // x10 result
  // x11 src
  // x12 src count
  // x13 pattern
  // x14 pattern count
  address generate_string_indexof_linear(bool needle_isL, bool haystack_isL) {
    const char* stubName = needle_isL
           ? (haystack_isL ? "indexof_linear_ll" : "indexof_linear_ul")
           : "indexof_linear_uu";
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", stubName);
    address entry = __ pc();

    int needle_chr_size = needle_isL ? 1 : 2;
    int haystack_chr_size = haystack_isL ? 1 : 2;
    int needle_chr_shift = needle_isL ? 0 : 1;
    int haystack_chr_shift = haystack_isL ? 0 : 1;
    // parameters
    Register result = x10, haystack = x11, haystack_len = x12, needle = x13, needle_len = x14;
    // temporary registers
    Register mask1 = x20, match_mask = x21, first = x22, trailing_zeros = x23, mask2 = x24, tmp = x25;
    // redefinitions
    Register ch1 = x28, ch2 = x29;
    RegSet spilled_regs = RegSet::range(x20, x25) + RegSet::range(x28, x29);

    __ push_reg(spilled_regs, sp);

    Label L_LOOP, L_LOOP_PROCEED, L_SMALL, L_HAS_ZERO,
          L_HAS_ZERO_LOOP, L_CMP_LOOP, L_CMP_LOOP_NOMATCH, L_SMALL_PROCEED,
          L_SMALL_HAS_ZERO_LOOP, L_SMALL_CMP_LOOP_NOMATCH, L_SMALL_CMP_LOOP,
          L_POST_LOOP, L_CMP_LOOP_LAST_CMP, L_HAS_ZERO_LOOP_NOMATCH,
          L_SMALL_CMP_LOOP_LAST_CMP, L_SMALL_CMP_LOOP_LAST_CMP2,
          L_CMP_LOOP_LAST_CMP2, DONE, NOMATCH;

    __ ld(ch1, Address(needle));
    __ ld(ch2, Address(haystack));
    // src.length - pattern.length
    __ sub(haystack_len, haystack_len, needle_len);

    // first is needle[0]
    __ zext(first, ch1, needle_isL ? 8 : 16);
    uint64_t mask0101 = UCONST64(0x0101010101010101);
    uint64_t mask0001 = UCONST64(0x0001000100010001);
    __ mv(mask1, haystack_isL ? mask0101 : mask0001);
    __ mul(first, first, mask1);
    uint64_t mask7f7f = UCONST64(0x7f7f7f7f7f7f7f7f);
    uint64_t mask7fff = UCONST64(0x7fff7fff7fff7fff);
    __ mv(mask2, haystack_isL ? mask7f7f : mask7fff);
    if (needle_isL != haystack_isL) {
      __ mv(tmp, ch1);
    }
    __ sub(haystack_len, haystack_len, wordSize / haystack_chr_size - 1);
    __ blez(haystack_len, L_SMALL);

    if (needle_isL != haystack_isL) {
      __ inflate_lo32(ch1, tmp, match_mask, trailing_zeros);
    }
    // xorr, sub, orr, notr, andr
    // compare and set match_mask[i] with 0x80/0x8000 (Latin1/UTF16) if ch2[i] == first[i]
    __ compute_match_mask(ch2, first, match_mask, mask1, mask2);

    // search first char of needle, if success, goto L_HAS_ZERO;
    __ bnez(match_mask, L_HAS_ZERO);
    __ sub(haystack_len, haystack_len, wordSize / haystack_chr_size);
    __ add(result, result, wordSize / haystack_chr_size);
    __ add(haystack, haystack, wordSize);
    __ bltz(haystack_len, L_POST_LOOP);

    __ bind(L_LOOP);
    __ ld(ch2, Address(haystack));
    __ compute_match_mask(ch2, first, match_mask, mask1, mask2);
    __ bnez(match_mask, L_HAS_ZERO);

    __ bind(L_LOOP_PROCEED);
    __ sub(haystack_len, haystack_len, wordSize / haystack_chr_size);
    __ add(haystack, haystack, wordSize);
    __ add(result, result, wordSize / haystack_chr_size);
    __ bgez(haystack_len, L_LOOP);

    __ bind(L_POST_LOOP);
    __ mv(ch2, -wordSize / haystack_chr_size);
    __ ble(haystack_len, ch2, NOMATCH); // no extra characters to check
    __ ld(ch2, Address(haystack));
    __ slli(haystack_len, haystack_len, LogBitsPerByte + haystack_chr_shift);
    __ neg(haystack_len, haystack_len);
    __ xorr(ch2, first, ch2);
    __ sub(match_mask, ch2, mask1);
    __ orr(ch2, ch2, mask2);
    __ mv(trailing_zeros, -1); // all bits set
    __ j(L_SMALL_PROCEED);

    __ align(OptoLoopAlignment);
    __ bind(L_SMALL);
    __ slli(haystack_len, haystack_len, LogBitsPerByte + haystack_chr_shift);
    __ neg(haystack_len, haystack_len);
    if (needle_isL != haystack_isL) {
      __ inflate_lo32(ch1, tmp, match_mask, trailing_zeros);
    }
    __ xorr(ch2, first, ch2);
    __ sub(match_mask, ch2, mask1);
    __ orr(ch2, ch2, mask2);
    __ mv(trailing_zeros, -1); // all bits set

    __ bind(L_SMALL_PROCEED);
    __ srl(trailing_zeros, trailing_zeros, haystack_len); // mask. zeroes on useless bits.
    __ notr(ch2, ch2);
    __ andr(match_mask, match_mask, ch2);
    __ andr(match_mask, match_mask, trailing_zeros); // clear useless bits and check
    __ beqz(match_mask, NOMATCH);

    __ bind(L_SMALL_HAS_ZERO_LOOP);
    __ ctzc_bit(trailing_zeros, match_mask, haystack_isL, ch2, tmp); // count trailing zeros
    __ addi(trailing_zeros, trailing_zeros, haystack_isL ? 7 : 15);
    __ mv(ch2, wordSize / haystack_chr_size);
    __ ble(needle_len, ch2, L_SMALL_CMP_LOOP_LAST_CMP2);
    __ compute_index(haystack, trailing_zeros, match_mask, result, ch2, tmp, haystack_isL);
    __ mv(trailing_zeros, wordSize / haystack_chr_size);
    __ bne(ch1, ch2, L_SMALL_CMP_LOOP_NOMATCH);

    __ bind(L_SMALL_CMP_LOOP);
    __ shadd(first, trailing_zeros, needle, first, needle_chr_shift);
    __ shadd(ch2, trailing_zeros, haystack, ch2, haystack_chr_shift);
    needle_isL ? __ lbu(first, Address(first)) : __ lhu(first, Address(first));
    haystack_isL ? __ lbu(ch2, Address(ch2)) : __ lhu(ch2, Address(ch2));
    __ add(trailing_zeros, trailing_zeros, 1);
    __ bge(trailing_zeros, needle_len, L_SMALL_CMP_LOOP_LAST_CMP);
    __ beq(first, ch2, L_SMALL_CMP_LOOP);

    __ bind(L_SMALL_CMP_LOOP_NOMATCH);
    __ beqz(match_mask, NOMATCH);
    __ ctzc_bit(trailing_zeros, match_mask, haystack_isL, tmp, ch2);
    __ addi(trailing_zeros, trailing_zeros, haystack_isL ? 7 : 15);
    __ add(result, result, 1);
    __ add(haystack, haystack, haystack_chr_size);
    __ j(L_SMALL_HAS_ZERO_LOOP);

    __ align(OptoLoopAlignment);
    __ bind(L_SMALL_CMP_LOOP_LAST_CMP);
    __ bne(first, ch2, L_SMALL_CMP_LOOP_NOMATCH);
    __ j(DONE);

    __ align(OptoLoopAlignment);
    __ bind(L_SMALL_CMP_LOOP_LAST_CMP2);
    __ compute_index(haystack, trailing_zeros, match_mask, result, ch2, tmp, haystack_isL);
    __ bne(ch1, ch2, L_SMALL_CMP_LOOP_NOMATCH);
    __ j(DONE);

    __ align(OptoLoopAlignment);
    __ bind(L_HAS_ZERO);
    __ ctzc_bit(trailing_zeros, match_mask, haystack_isL, tmp, ch2);
    __ addi(trailing_zeros, trailing_zeros, haystack_isL ? 7 : 15);
    __ slli(needle_len, needle_len, BitsPerByte * wordSize / 2);
    __ orr(haystack_len, haystack_len, needle_len); // restore needle_len(32bits)
    __ sub(result, result, 1); // array index from 0, so result -= 1

    __ bind(L_HAS_ZERO_LOOP);
    __ mv(needle_len, wordSize / haystack_chr_size);
    __ srli(ch2, haystack_len, BitsPerByte * wordSize / 2);
    __ bge(needle_len, ch2, L_CMP_LOOP_LAST_CMP2);
    // load next 8 bytes from haystack, and increase result index
    __ compute_index(haystack, trailing_zeros, match_mask, result, ch2, tmp, haystack_isL);
    __ add(result, result, 1);
    __ mv(trailing_zeros, wordSize / haystack_chr_size);
    __ bne(ch1, ch2, L_CMP_LOOP_NOMATCH);

    // compare one char
    __ bind(L_CMP_LOOP);
    __ shadd(needle_len, trailing_zeros, needle, needle_len, needle_chr_shift);
    needle_isL ? __ lbu(needle_len, Address(needle_len)) : __ lhu(needle_len, Address(needle_len));
    __ shadd(ch2, trailing_zeros, haystack, ch2, haystack_chr_shift);
    haystack_isL ? __ lbu(ch2, Address(ch2)) : __ lhu(ch2, Address(ch2));
    __ add(trailing_zeros, trailing_zeros, 1); // next char index
    __ srli(tmp, haystack_len, BitsPerByte * wordSize / 2);
    __ bge(trailing_zeros, tmp, L_CMP_LOOP_LAST_CMP);
    __ beq(needle_len, ch2, L_CMP_LOOP);

    __ bind(L_CMP_LOOP_NOMATCH);
    __ beqz(match_mask, L_HAS_ZERO_LOOP_NOMATCH);
    __ ctzc_bit(trailing_zeros, match_mask, haystack_isL, needle_len, ch2); // find next "first" char index
    __ addi(trailing_zeros, trailing_zeros, haystack_isL ? 7 : 15);
    __ add(haystack, haystack, haystack_chr_size);
    __ j(L_HAS_ZERO_LOOP);

    __ align(OptoLoopAlignment);
    __ bind(L_CMP_LOOP_LAST_CMP);
    __ bne(needle_len, ch2, L_CMP_LOOP_NOMATCH);
    __ j(DONE);

    __ align(OptoLoopAlignment);
    __ bind(L_CMP_LOOP_LAST_CMP2);
    __ compute_index(haystack, trailing_zeros, match_mask, result, ch2, tmp, haystack_isL);
    __ add(result, result, 1);
    __ bne(ch1, ch2, L_CMP_LOOP_NOMATCH);
    __ j(DONE);

    __ align(OptoLoopAlignment);
    __ bind(L_HAS_ZERO_LOOP_NOMATCH);
    __ andi(match_mask, result, wordSize / haystack_chr_size - 1);
    __ srli(needle_len, haystack_len, BitsPerByte * wordSize / 2);
    __ andi(result, result, haystack_isL ? -8 : -4);
    __ slli(tmp, match_mask, haystack_chr_shift);
    __ sub(haystack, haystack, tmp);
    __ addw(haystack_len, haystack_len, zr);
    __ j(L_LOOP_PROCEED);

    __ align(OptoLoopAlignment);
    __ bind(NOMATCH);
    __ mv(result, -1);

    __ bind(DONE);
    __ pop_reg(spilled_regs, sp);
    __ ret();
    return entry;
  }

  void generate_string_indexof_stubs() {
    StubRoutines::riscv::_string_indexof_linear_ll = generate_string_indexof_linear(true, true);
    StubRoutines::riscv::_string_indexof_linear_uu = generate_string_indexof_linear(false, false);
    StubRoutines::riscv::_string_indexof_linear_ul = generate_string_indexof_linear(true, false);
  }

  // -------------------------------------------------------------
  // BigInteger Intrinsics
  // -------------------------------------------------------------
#ifdef COMPILER2
  address generate_mulAdd() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "mulAdd");

    address entry = __ pc();

    const Register out     = x10;
    const Register in      = x11;
    const Register offset  = x12;
    const Register len     = x13;
    const Register k       = x14;
    const Register tmp     = x28;

    BLOCK_COMMENT("Entry:");
    __ enter();
    __ mul_add(out, in, offset, len, k, tmp);
    __ leave();
    __ ret();

    return entry;
  }

  address generate_multiplyToLen() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "multiplyToLen");
    address entry = __ pc();

    const Register x     = x10;
    const Register xlen  = x11;
    const Register y     = x12;
    const Register ylen  = x13;
    const Register z     = x14;
    const Register zlen  = x15;

    const Register tmp1  = x16;
    const Register tmp2  = x17;
    const Register tmp3  = x7;
    const Register tmp4  = x28;
    const Register tmp5  = x29;
    const Register tmp6  = x30;
    const Register tmp7  = x31;

    BLOCK_COMMENT("Entry:");
    __ enter(); // required for proper stackwalking of RuntimeStub frame
    __ multiply_to_len(x, xlen, y, ylen, z, zlen, tmp1, tmp2, tmp3, tmp4, tmp5, tmp6, tmp7);
    __ leave(); // required for proper stackwalking of RuntimeStub frame
    __ ret();

    return entry;
  }

  address generate_squareToLen() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "squareToLen");
    address entry = __ pc();

    const Register x     = x10;
    const Register xlen  = x11;
    const Register z     = x12;
    const Register zlen  = x13;
    const Register y     = x14; // == x
    const Register ylen  = x15; // == xlen

    const Register tmp1  = x16;
    const Register tmp2  = x17;
    const Register tmp3  = x7;
    const Register tmp4  = x28;
    const Register tmp5  = x29;
    const Register tmp6  = x30;
    const Register tmp7  = x31;

    BLOCK_COMMENT("Entry:");
    __ enter();
    __ mv(y, x);
    __ mv(ylen, xlen);
    __ multiply_to_len(x, xlen, y, ylen, z, zlen, tmp1, tmp2, tmp3, tmp4, tmp5, tmp6, tmp7);
    __ leave();
    __ ret();

    return entry;
  }

  class MontgomeryMultiplyGenerator : public MacroAssembler {

    Register Pa_base, Pb_base, Pn_base, Pm_base, inv, Rlen, Ra, Rb, Rm, Rn,
      Pa, Pb, Pn, Pm, Rhi_ab, Rlo_ab, Rhi_mn, Rlo_mn, tmp0, tmp1, tmp2, Ri, Rj;

    RegSet _toSave;
    bool _squaring;

  public:
    MontgomeryMultiplyGenerator(Assembler *as, bool squaring)
      : MacroAssembler(as->code()), _squaring(squaring) {

      // Register allocation
      Register reg = c_rarg0;
      Pa_base = reg;       // Argument registers
      if (squaring) {
        Pb_base = Pa_base;
      } else {
        reg = reg->successor();
        Pb_base = reg;
      }
      reg = reg->successor(); Pn_base = reg;
      reg = reg->successor(); Rlen    = reg;
      reg = reg->successor(); inv     = reg;
      reg = reg->successor(); Pm_base = reg;

      // Working registers:
      reg = reg->successor(); Ra = reg; // The current digit of a, b, n, and m.
      reg = reg->successor(); Rb = reg;
      reg = reg->successor(); Rm = reg;
      reg = reg->successor(); Rn = reg;

      reg = reg->successor(); Pa = reg; // Pointers to the current/next digit of a, b, n, and m.
      reg = reg->successor(); Pb = reg;
      reg = reg->successor(); Pm = reg;
      reg = reg->successor(); Pn = reg;

      reg = reg->successor(); tmp0 = reg; // Three registers which form a
      reg = reg->successor(); tmp1 = reg; // triple-precision accumulator.
      reg = reg->successor(); tmp2 = reg;

      Ri = x6;         // Inner and outer loop indexes.
      Rj = x7;

      Rhi_ab = x28;    // Product registers: low and high parts
      Rlo_ab = x29;    // of a*b and m*n.
      Rhi_mn = x30;
      Rlo_mn = x31;

      // x18 and up are callee-saved.
      _toSave = RegSet::range(x18, reg) + Pm_base;
    }

  private:
    void save_regs() {
      push_reg(_toSave, sp);
    }

    void restore_regs() {
      pop_reg(_toSave, sp);
    }

    template <typename T>
    void unroll_2(Register count, T block) {
      Label loop, end, odd;
      beqz(count, end);
      andi(t0, count, 0x1);
      bnez(t0, odd);
      align(16);
      bind(loop);
      (this->*block)();
      bind(odd);
      (this->*block)();
      addi(count, count, -2);
      bgtz(count, loop);
      bind(end);
    }

    template <typename T>
    void unroll_2(Register count, T block, Register d, Register s, Register tmp) {
      Label loop, end, odd;
      beqz(count, end);
      andi(tmp, count, 0x1);
      bnez(tmp, odd);
      align(16);
      bind(loop);
      (this->*block)(d, s, tmp);
      bind(odd);
      (this->*block)(d, s, tmp);
      addi(count, count, -2);
      bgtz(count, loop);
      bind(end);
    }

    void pre1(RegisterOrConstant i) {
      block_comment("pre1");
      if (i.is_register()) {
        slli(t0, i.as_register(), LogBytesPerWord);
      } else {
        mv(t0, i.as_constant());
        slli(t0, t0, LogBytesPerWord);
      }

      mv(Pa, Pa_base);
      add(Pb, Pb_base, t0);
      mv(Pm, Pm_base);
      add(Pn, Pn_base, t0);

      ld(Ra, Address(Pa));
      ld(Rb, Address(Pb));
      ld(Rm, Address(Pm));
      ld(Rn, Address(Pn));

      // Zero the m*n result.
      mv(Rhi_mn, zr);
      mv(Rlo_mn, zr);
    }

    void step() {
      block_comment("step");
      mulhu(Rhi_ab, Ra, Rb);
      mul(Rlo_ab, Ra, Rb);
      addi(Pa, Pa, wordSize);
      ld(Ra, Address(Pa));
      addi(Pb, Pb, -wordSize);
      ld(Rb, Address(Pb));
      acc(Rhi_mn, Rlo_mn, tmp0, tmp1, tmp2); // The pending m*n from the previous iteration.

      mulhu(Rhi_mn, Rm, Rn);
      mul(Rlo_mn, Rm, Rn);
      addi(Pm, Pm, wordSize);
      ld(Rm, Address(Pm));
      addi(Pn, Pn, -wordSize);
      ld(Rn, Address(Pn));
      acc(Rhi_ab, Rlo_ab, tmp0, tmp1, tmp2);
    }

    void post1() {
      block_comment("post1");

      mulhu(Rhi_ab, Ra, Rb);
      mul(Rlo_ab, Ra, Rb);
      acc(Rhi_mn, Rlo_mn, tmp0, tmp1, tmp2);  // The pending m*n
      acc(Rhi_ab, Rlo_ab, tmp0, tmp1, tmp2);

      // *Pm = Rm = tmp0 * inv;
      mul(Rm, tmp0, inv);
      sd(Rm, Address(Pm));

      // MACC(Rm, Rn, tmp0, tmp1, tmp2);
      // tmp0 = tmp1; tmp1 = tmp2; tmp2 = 0;
      mulhu(Rhi_mn, Rm, Rn);

#ifndef PRODUCT
      // assert(m[i] * n[0] + tmp0 == 0, "broken Montgomery multiply");
      {
        mul(Rlo_mn, Rm, Rn);
        add(Rlo_mn, tmp0, Rlo_mn);
        Label ok;
        beqz(Rlo_mn, ok);
        stop("broken Montgomery multiply");
        bind(ok);
      }
#endif
      addi(t0, tmp0, -1);
      sltu(t0, t0, tmp0); // Set carry iff tmp0 is nonzero
      cadc(tmp0, tmp1, Rhi_mn, t0);
      adc(tmp1, tmp2, zr, t0);
      mv(tmp2, zr);
    }

    void pre2(Register i, Register len) {
      block_comment("pre2");
      sub(Rj, i, len);

      slli(Ra, Rj, LogBytesPerWord);
      add(Pa, Pa_base, Ra);
      add(Pm, Pm_base, Ra);
      slli(Ra, len, LogBytesPerWord);
      add(Pb, Pb_base, Ra);
      add(Pn, Pn_base, Ra);

      add(Pa, Pa, wordSize);
      ld(Ra, Address(Pa));
      add(Pb, Pb, -wordSize);
      ld(Rb, Address(Pb));
      add(Pm, Pm, wordSize);
      ld(Rm, Address(Pm));
      add(Pn, Pn, -wordSize);
      ld(Rn, Address(Pn));

      mv(Rhi_mn, zr);
      mv(Rlo_mn, zr);
    }

    void post2(Register i, Register len) {
      block_comment("post2");
      sub(Rj, i, len);

      cad(tmp0, tmp0, Rlo_mn, t0); // The pending m*n, low part

      slli(Rj, Rj, LogBytesPerWord);
      add(Rj, Pm_base, Rj);
      sd(tmp0, Address(Rj));

      // tmp0 = tmp1; tmp1 = tmp2; tmp2 = 0;
      cadc(tmp0, tmp1, Rhi_mn, t0); // The pending m*n, high part
      adc(tmp1, tmp2, zr, t0);
      mv(tmp2, zr);
    }

    void normalize(Register len) {
      block_comment("normalize");
      Label loop, post, again;
      Register cnt = tmp1, i = tmp2; // Re-use registers; we're done with them now
      beqz(tmp0, post); {
        bind(again); {
          mv(i, zr);
          mv(cnt, len);
          slli(Rn, i, LogBytesPerWord);
          add(Rm, Pm_base, Rn);
          ld(Rm, Address(Rm));
          add(Rn, Pn_base, Rn);
          ld(Rn, Address(Rn));
          li(t0, 1); // set carry flag, i.e. no borrow
          align(16);
          bind(loop); {
            notr(Rn, Rn);
            add(Rm, Rm, t0);
            add(Rm, Rm, Rn);
            sltu(t0, Rm, Rn);
            slli(Rn, i, LogBytesPerWord); // Rn as temp register
            add(Rn, Pm_base, Rn);
            sd(Rm, Address(Rn));
            add(i, i, 1);
            slli(Rn, i, LogBytesPerWord);
            add(Rm, Pm_base, Rn);
            ld(Rm, Address(Rm));
            add(Rn, Pn_base, Rn);
            ld(Rn, Address(Rn));
            sub(cnt, cnt, 1);
          } bnez(cnt, loop);
          addi(tmp0, tmp0, -1);
          add(tmp0, tmp0, t0);
        } bnez(tmp0, again);
      } bind(post);
    }

    void reverse(Register d, Register s, Register len, Register tmp1, Register tmp2) {
      assert(tmp1->encoding() < x28->encoding() && tmp2->encoding() < x28->encoding(), "register corruption");

      slli(tmp1, len, LogBytesPerWord);
      add(s, s, tmp1);
      mv(tmp1, len);
      unroll_2(tmp1, &MontgomeryMultiplyGenerator::reverse1, d, s, tmp2);
      slli(tmp1, len, LogBytesPerWord);
      sub(s, d, tmp1);
    }

    // [63...0] -> [31...0][63...32]
    void reverse1(Register d, Register s, Register tmp) {
      addi(s, s, -wordSize);
      ld(tmp, Address(s));
      ror_imm(tmp, tmp, 32, t0);
      sd(tmp, Address(d));
      addi(d, d, wordSize);
    }

    void step_squaring() {
      step();
      acc(Rhi_ab, Rlo_ab, tmp0, tmp1, tmp2);
    }

    void last_squaring(Register i) {
      Label dont;
      andi(t0, i, 0x1);
      bnez(t0, dont); {
        mulhu(Rhi_ab, Ra, Rb);
        mul(Rlo_ab, Ra, Rb);
        acc(Rhi_ab, Rlo_ab, tmp0, tmp1, tmp2);
      } bind(dont);
    }

    void extra_step_squaring() {
      acc(Rhi_mn, Rlo_mn, tmp0, tmp1, tmp2);  // The pending m*n

      mulhu(Rhi_mn, Rm, Rn);
      mul(Rlo_mn, Rm, Rn);
      addi(Pm, Pm, wordSize);
      ld(Rm, Address(Pm));
      addi(Pn, Pn, -wordSize);
      ld(Rn, Address(Pn));
    }

    void post1_squaring() {
      acc(Rhi_mn, Rlo_mn, tmp0, tmp1, tmp2);  // The pending m*n

      // *Pm = Rm = tmp0 * inv;
      mul(Rm, tmp0, inv);
      sd(Rm, Address(Pm));

      // MACC(Rm, Rn, tmp0, tmp1, tmp2);
      // tmp0 = tmp1; tmp1 = tmp2; tmp2 = 0;
      mulhu(Rhi_mn, Rm, Rn);

#ifndef PRODUCT
      // assert(m[i] * n[0] + tmp0 == 0, "broken Montgomery multiply");
      {
        mul(Rlo_mn, Rm, Rn);
        add(Rlo_mn, tmp0, Rlo_mn);
        Label ok;
        beqz(Rlo_mn, ok); {
          stop("broken Montgomery multiply");
        } bind(ok);
      }
#endif
      addi(t0, tmp0, -1);
      sltu(t0, t0, tmp0); // Set carry iff tmp0 is nonzero
      cadc(tmp0, tmp1, Rhi_mn, t0);
      adc(tmp1, tmp2, zr, t0);
      mv(tmp2, zr);
    }

    // use t0 as carry
    void acc(Register Rhi, Register Rlo,
             Register tmp0, Register tmp1, Register tmp2) {
      cad(tmp0, tmp0, Rlo, t0);
      cadc(tmp1, tmp1, Rhi, t0);
      adc(tmp2, tmp2, zr, t0);
    }

  public:
    address generate_multiply() {
      Label argh, nothing;
      bind(argh);
      stop("MontgomeryMultiply total_allocation must be <= 8192");

      align(CodeEntryAlignment);
      address entry = pc();

      beqz(Rlen, nothing);

      enter();

      // Make room.
      li(Ra, 512);
      bgt(Rlen, Ra, argh);
      slli(Ra, Rlen, exact_log2(4 * sizeof(jint)));
      sub(Ra, sp, Ra);
      andi(sp, Ra, -2 * wordSize);

      srliw(Rlen, Rlen, 1);  // length in longwords = len/2

      {
        // Copy input args, reversing as we go. We use Ra as a temporary variable.
        reverse(Ra, Pa_base, Rlen, Ri, Rj);
        if (!_squaring)
          reverse(Ra, Pb_base, Rlen, Ri, Rj);
        reverse(Ra, Pn_base, Rlen, Ri, Rj);
      }

      // Push all call-saved registers and also Pm_base which we'll need at the end.
      save_regs();

#ifndef PRODUCT
      // assert(inv * n[0] == -1UL, "broken inverse in Montgomery multiply");
      {
        ld(Rn, Address(Pn_base));
        mul(Rlo_mn, Rn, inv);
        li(t0, -1);
        Label ok;
        beq(Rlo_mn, t0, ok);
        stop("broken inverse in Montgomery multiply");
        bind(ok);
      }
#endif

      mv(Pm_base, Ra);

      mv(tmp0, zr);
      mv(tmp1, zr);
      mv(tmp2, zr);

      block_comment("for (int i = 0; i < len; i++) {");
      mv(Ri, zr); {
        Label loop, end;
        bge(Ri, Rlen, end);

        bind(loop);
        pre1(Ri);

        block_comment("  for (j = i; j; j--) {"); {
          mv(Rj, Ri);
          unroll_2(Rj, &MontgomeryMultiplyGenerator::step);
        } block_comment("  } // j");

        post1();
        addw(Ri, Ri, 1);
        blt(Ri, Rlen, loop);
        bind(end);
        block_comment("} // i");
      }

      block_comment("for (int i = len; i < 2*len; i++) {");
      mv(Ri, Rlen); {
        Label loop, end;
        slli(t0, Rlen, 1);
        bge(Ri, t0, end);

        bind(loop);
        pre2(Ri, Rlen);

        block_comment("  for (j = len*2-i-1; j; j--) {"); {
          slliw(Rj, Rlen, 1);
          subw(Rj, Rj, Ri);
          subw(Rj, Rj, 1);
          unroll_2(Rj, &MontgomeryMultiplyGenerator::step);
        } block_comment("  } // j");

        post2(Ri, Rlen);
        addw(Ri, Ri, 1);
        slli(t0, Rlen, 1);
        blt(Ri, t0, loop);
        bind(end);
      }
      block_comment("} // i");

      normalize(Rlen);

      mv(Ra, Pm_base);  // Save Pm_base in Ra
      restore_regs();   // Restore caller's Pm_base

      // Copy our result into caller's Pm_base
      reverse(Pm_base, Ra, Rlen, Ri, Rj);

      leave();
      bind(nothing);
      ret();

      return entry;
    }

    address generate_square() {
      Label argh;
      bind(argh);
      stop("MontgomeryMultiply total_allocation must be <= 8192");

      align(CodeEntryAlignment);
      address entry = pc();

      enter();

      // Make room.
      li(Ra, 512);
      bgt(Rlen, Ra, argh);
      slli(Ra, Rlen, exact_log2(4 * sizeof(jint)));
      sub(Ra, sp, Ra);
      andi(sp, Ra, -2 * wordSize);

      srliw(Rlen, Rlen, 1);  // length in longwords = len/2

      {
        // Copy input args, reversing as we go. We use Ra as a temporary variable.
        reverse(Ra, Pa_base, Rlen, Ri, Rj);
        reverse(Ra, Pn_base, Rlen, Ri, Rj);
      }

      // Push all call-saved registers and also Pm_base which we'll need at the end.
      save_regs();

      mv(Pm_base, Ra);

      mv(tmp0, zr);
      mv(tmp1, zr);
      mv(tmp2, zr);

      block_comment("for (int i = 0; i < len; i++) {");
      mv(Ri, zr); {
        Label loop, end;
        bind(loop);
        bge(Ri, Rlen, end);

        pre1(Ri);

        block_comment("for (j = (i+1)/2; j; j--) {"); {
          addi(Rj, Ri, 1);
          srliw(Rj, Rj, 1);
          unroll_2(Rj, &MontgomeryMultiplyGenerator::step_squaring);
        } block_comment("  } // j");

        last_squaring(Ri);

        block_comment("  for (j = i/2; j; j--) {"); {
          srliw(Rj, Ri, 1);
          unroll_2(Rj, &MontgomeryMultiplyGenerator::extra_step_squaring);
        } block_comment("  } // j");

        post1_squaring();
        addi(Ri, Ri, 1);
        blt(Ri, Rlen, loop);

        bind(end);
        block_comment("} // i");
      }

      block_comment("for (int i = len; i < 2*len; i++) {");
      mv(Ri, Rlen); {
        Label loop, end;
        bind(loop);
        slli(t0, Rlen, 1);
        bge(Ri, t0, end);

        pre2(Ri, Rlen);

        block_comment("  for (j = (2*len-i-1)/2; j; j--) {"); {
          slli(Rj, Rlen, 1);
          sub(Rj, Rj, Ri);
          sub(Rj, Rj, 1);
          srliw(Rj, Rj, 1);
          unroll_2(Rj, &MontgomeryMultiplyGenerator::step_squaring);
        } block_comment("  } // j");

        last_squaring(Ri);

        block_comment("  for (j = (2*len-i)/2; j; j--) {"); {
          slli(Rj, Rlen, 1);
          sub(Rj, Rj, Ri);
          srliw(Rj, Rj, 1);
          unroll_2(Rj, &MontgomeryMultiplyGenerator::extra_step_squaring);
        } block_comment("  } // j");

        post2(Ri, Rlen);
        addi(Ri, Ri, 1);
        slli(t0, Rlen, 1);
        blt(Ri, t0, loop);

        bind(end);
        block_comment("} // i");
      }

      normalize(Rlen);

      mv(Ra, Pm_base);  // Save Pm_base in Ra
      restore_regs();   // Restore caller's Pm_base

      // Copy our result into caller's Pm_base
      reverse(Pm_base, Ra, Rlen, Ri, Rj);

      leave();
      ret();

      return entry;
    }
  };
#endif // COMPILER2

  // -------------------------------------------------------------
  // CRC32 Stub
  // -------------------------------------------------------------
  /**
   *  Arguments:
   *
   * Inputs:
   *   c_rarg0   - int crc
   *   c_rarg1   - byte* buf
   *   c_rarg2   - int length
   *
   * Output:
   *   c_rarg0   - int crc result
   */
  address generate_updateBytesCRC32() {
    assert(UseCRC32Intrinsics, "what are we doing here?");

    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "updateBytesCRC32");

    address start = __ pc();

    // input parameters
    const Register crc = c_rarg0;  // crc
    const Register buf = c_rarg1;  // source java byte array address
    const Register len = c_rarg2;  // length

    BLOCK_COMMENT("Entry:");
    __ enter(); // required for proper stackwalking of RuntimeStub frame

    __ kernel_crc32(crc, buf, len,
                    c_rarg3, c_rarg4, c_rarg5, c_rarg6, // tmp's for tables
                    c_rarg7, t2, t3, t4, t5, t6);       // misc tmps

    __ leave(); // required for proper stackwalking of RuntimeStub frame
    __ ret();

    return start;
  }

  // -------------------------------------------------------------
  // SHA-1 / SHA-256 / SHA-512 Intrinsics (Wave 2.3)
  // -------------------------------------------------------------
  void sha1_prepare_k(Register cur_k, int round) {
    static const int64_t ks[] = {0x5a827999L, 0x6ed9eba1L, 0x8f1bbcdcL, 0xca62c1d6L};
    if ((round % 20) == 0) {
      __ mv(cur_k, ks[round / 20]);
    }
  }

  void sha1_prepare_w(Register cur_w, Register ws[], Register buf, int round) {
    if (round < 16) {
      if ((round % 2) == 0) {
        __ ld(ws[round / 2], Address(buf, (round / 2) * 8));
        __ revb(ws[round / 2], ws[round / 2], t0, t1);
        __ srli(cur_w, ws[round / 2], 32);
      } else {
        __ mv(cur_w, ws[round / 2]);
      }
      return;
    }

    if ((round % 2) == 0) {
      int idx = 16;
      __ srli(t1, ws[(idx - 8) / 2], 32);
      __ xorr(t0, ws[(idx - 3) / 2], t1);
      __ srli(t1, ws[(idx - 14) / 2], 32);
      __ srli(cur_w, ws[(idx - 16) / 2], 32);
      __ xorr(cur_w, cur_w, t1);
      __ xorr(cur_w, cur_w, t0);
      __ rolw_imm(cur_w, cur_w, 1, t0);
      __ slli(ws[idx / 2], cur_w, 32);
      return;
    }

    int idx = 17;
    __ srli(t1, ws[(idx - 3) / 2], 32);
    __ xorr(t0, t1, ws[(idx - 8) / 2]);
    __ xorr(cur_w, ws[(idx - 16) / 2], ws[(idx - 14) / 2]);
    __ xorr(cur_w, cur_w, t0);
    __ rolw_imm(cur_w, cur_w, 1, t0);
    __ zext(cur_w, cur_w, 32);
    __ orr(ws[idx / 2], ws[idx / 2], cur_w);

    Register ws_0 = ws[0];
    for (int i = 0; i < 16 / 2; i++) {
      ws[i] = ws[i + 1];
    }
    ws[8] = ws_0;
  }

  void sha1_f(Register dst, Register x, Register y, Register z, int round) {
    if (round < 20) {
      __ andr(t0, x, y);
      __ andn(dst, z, x, t1);
      __ xorr(dst, dst, t0);
    } else if (round >= 40 && round < 60) {
      __ andr(t0, x, y);
      __ andr(t1, x, z);
      __ andr(dst, y, z);
      __ xorr(dst, dst, t0);
      __ xorr(dst, dst, t1);
    } else {
      __ xorr(dst, x, y);
      __ xorr(dst, dst, z);
    }
  }

  void sha1_process_round(Register a, Register b, Register c, Register d, Register e,
                          Register cur_k, Register cur_w, Register tmp, int round) {
    Register tmp2 = cur_w;
    Register tmp3 = e;
    __ add(tmp2, cur_k, tmp2);
    __ add(tmp3, tmp3, tmp2);
    __ rolw_imm(tmp2, a, 5, t0);
    sha1_f(tmp, b, c, d, round);
    __ add(tmp2, tmp2, tmp);
    __ add(tmp2, tmp2, tmp3);
    __ mv(e, d);
    __ mv(d, c);
    __ rolw_imm(c, b, 30, t0);
    __ mv(b, a);
    __ mv(a, tmp2);
  }

  address generate_sha1_implCompress(bool multi_block, const char* name) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();

    RegSet saved_regs = RegSet::range(x18, x27);
    if (multi_block) {
      saved_regs += RegSet::of(x9);
    }
    __ push_reg(saved_regs, sp);

    Register buf    = c_rarg0;
    Register state  = c_rarg1;
    Register offset = c_rarg2;
    Register limit  = c_rarg3;
    Register src    = x9;

    Label L_done;
    if (multi_block) {
      __ sext(offset, offset, 32);
      __ sext(limit, limit, 32);
      __ sub(src, buf, offset);
      __ bgt(offset, limit, L_done, /* is_far */ true);
      __ add(limit, src, limit);
    }

    const Register a = x14, b = x15, c = x16, d = x17, e = x28;
    Register ws[9] = {x29, x30, x31, x18, x19, x20, x21, x22, x23};
    const Register cur_k = x24;
    const Register cur_w = x25;
    const Register prev_ab = x26, prev_cd = x27;
    const Register prev_e = offset;

    __ ld(a, Address(state, 0));
    __ srli(b, a, 32);
    __ ld(c, Address(state, 8));
    __ srli(d, c, 32);
    __ lw(e, Address(state, 16));

    Label L_sha1_loop;
    __ bind(L_sha1_loop);

    __ slli(t0, b, 32);
    __ zext(prev_ab, a, 32);
    __ orr(prev_ab, prev_ab, t0);
    __ slli(t0, d, 32);
    __ zext(prev_cd, c, 32);
    __ orr(prev_cd, prev_cd, t0);
    __ mv(prev_e, e);

    for (int round = 0; round < 80; round++) {
      sha1_prepare_k(cur_k, round);
      sha1_prepare_w(cur_w, ws, buf, round);
      sha1_process_round(a, b, c, d, e, cur_k, cur_w, t2, round);
    }

    __ add(a, a, prev_ab);
    __ srli(prev_ab, prev_ab, 32);
    __ add(b, b, prev_ab);
    __ add(c, c, prev_cd);
    __ srli(prev_cd, prev_cd, 32);
    __ add(d, d, prev_cd);
    __ add(e, e, prev_e);

    if (multi_block) {
      __ addi(buf, buf, 64);
      __ bge(limit, buf, L_sha1_loop, /* is_far */ true);
    }

    __ zext(a, a, 32);
    __ slli(b, b, 32);
    __ orr(a, a, b);
    __ sd(a, Address(state, 0));
    __ zext(c, c, 32);
    __ slli(d, d, 32);
    __ orr(c, c, d);
    __ sd(c, Address(state, 8));
    __ sw(e, Address(state, 16));

    __ bind(L_done);
    if (multi_block) {
      __ sub(c_rarg0, buf, src);
      __ sext(c_rarg0, c_rarg0, 32);
    }
    __ pop_reg(saved_regs, sp);
    __ leave();
    __ ret();
    return start;
  }

  void sha256_round(Register a, Register b, Register c, Register d,
                    Register e, Register f, Register g, Register h,
                    Register w_ptr, Register k_ptr, int step) {
    __ lw(x14, Address(w_ptr, step * 4));
    __ lw(x15, Address(k_ptr, step * 4));
    __ addw(x14, x14, x15);
    __ addw(x14, x14, h);
    // Sigma1(e) = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25)
    __ rorw_imm(x15, e, 6, t0);
    __ rorw_imm(x16, e, 11, t0);
    __ rorw_imm(x17, e, 25, t0);
    __ xorr(x15, x15, x16);
    __ xorr(x15, x15, x17);
    __ addw(x14, x14, x15);
    // Ch(e, f, g) = (e & f) ^ (~e & g)
    __ andr(x15, e, f);
    __ andn(x16, g, e, t0);
    __ xorr(x15, x15, x16);
    __ addw(x14, x14, x15); // x14 = T1
    __ addw(d, d, x14);     // d += T1
    // Sigma0(a) = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22)
    __ rorw_imm(x15, a, 2, t0);
    __ rorw_imm(x16, a, 13, t0);
    __ rorw_imm(x17, a, 22, t0);
    __ xorr(x15, x15, x16);
    __ xorr(x15, x15, x17);
    // Maj(a, b, c) = (a & b) ^ (c & (a ^ b))
    __ xorr(x16, a, b);
    __ andr(x16, x16, c);
    __ andr(x17, a, b);
    __ xorr(x16, x16, x17);
    __ addw(x15, x15, x16); // x15 = T2
    __ addw(h, x14, x15);   // h = T1 + T2
  }

  address generate_sha256_implCompress(bool multi_block, const char* name) {
    static const uint32_t K256[64] = {
      0x428a2f98UL, 0x71374491UL, 0xb5c0fbcfUL, 0xe9b5dba5UL,
      0x3956c25bUL, 0x59f111f1UL, 0x923f82a4UL, 0xab1c5ed5UL,
      0xd807aa98UL, 0x12835b01UL, 0x243185beUL, 0x550c7dc3UL,
      0x72be5d74UL, 0x80deb1feUL, 0x9bdc06a7UL, 0xc19bf174UL,
      0xe49b69c1UL, 0xefbe4786UL, 0x0fc19dc6UL, 0x240ca1ccUL,
      0x2de92c6fUL, 0x4a7484aaUL, 0x5cb0a9dcUL, 0x76f988daUL,
      0x983e5152UL, 0xa831c66dUL, 0xb00327c8UL, 0xbf597fc7UL,
      0xc6e00bf3UL, 0xd5a79147UL, 0x06ca6351UL, 0x14292967UL,
      0x27b70a85UL, 0x2e1b2138UL, 0x4d2c6dfcUL, 0x53380d13UL,
      0x650a7354UL, 0x766a0abbUL, 0x81c2c92eUL, 0x92722c85UL,
      0xa2bfe8a1UL, 0xa81a664bUL, 0xc24b8b70UL, 0xc76c51a3UL,
      0xd192e819UL, 0xd6990624UL, 0xf40e3585UL, 0x106aa070UL,
      0x19a4c116UL, 0x1e376c08UL, 0x2748774cUL, 0x34b0bcb5UL,
      0x391c0cb3UL, 0x4ed8aa4aUL, 0x5b9cca4fUL, 0x682e6ff3UL,
      0x748f82eeUL, 0x78a5636fUL, 0x84c87814UL, 0x8cc70208UL,
      0x90befffaUL, 0xa4506cebUL, 0xbef9a3f7UL, 0xc67178f2UL
    };

    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();

    RegSet saved_regs = RegSet::range(x18, x27);
    __ push_reg(saved_regs, sp);
    __ addi(sp, sp, -256); // 64 * 4 bytes for W[0..63]

    Register buf   = c_rarg0;
    Register state = c_rarg1;
    Register ofs   = c_rarg2;
    Register limit = c_rarg3;

    Label L_done, L_sha256_loop, L_w_loop, L_round_loop;
    if (multi_block) {
      __ sext(ofs, ofs, 32);
      __ sext(limit, limit, 32);
      __ bgt(ofs, limit, L_done, /* is_far */ true);
    }

    const Register a = x18, b = x19, c = x20, d = x21;
    const Register e = x22, f = x23, g = x24, h = x25;
    const Register k_ptr = x26, w_ptr = x27;

    __ bind(L_sha256_loop);

    // 1. Load W[0..15] from buf (big-endian 32-bit words)
    for (int i = 0; i < 16; i++) {
      __ lwu(x14, Address(buf, i * 4));
      __ revbw(x14, x14, t0, t1);
      __ sw(x14, Address(sp, i * 4));
    }

    // 2. Expand W[16..63]
    __ addi(w_ptr, sp, 16 * 4);
    __ addi(x28, sp, 64 * 4);
    __ bind(L_w_loop);
    __ lw(x14, Address(w_ptr, -15 * 4));
    __ rorw_imm(x15, x14, 7, t0);
    __ rorw_imm(x16, x14, 18, t0);
    __ srliw(x14, x14, 3);
    __ xorr(x15, x15, x16);
    __ xorr(x14, x15, x14); // sigma0

    __ lw(x15, Address(w_ptr, -2 * 4));
    __ rorw_imm(x16, x15, 17, t0);
    __ rorw_imm(x17, x15, 19, t0);
    __ srliw(x15, x15, 10);
    __ xorr(x16, x16, x17);
    __ xorr(x15, x16, x15); // sigma1

    __ lw(x16, Address(w_ptr, -16 * 4));
    __ lw(x17, Address(w_ptr, -7 * 4));
    __ addw(x14, x14, x15);
    __ addw(x16, x16, x17);
    __ addw(x14, x14, x16);
    __ sw(x14, Address(w_ptr, 0));
    __ addi(w_ptr, w_ptr, 4);
    __ blt(w_ptr, x28, L_w_loop);

    // 3. Load state[0..7] into a..h
    __ lw(a, Address(state, 0));
    __ lw(b, Address(state, 4));
    __ lw(c, Address(state, 8));
    __ lw(d, Address(state, 12));
    __ lw(e, Address(state, 16));
    __ lw(f, Address(state, 20));
    __ lw(g, Address(state, 24));
    __ lw(h, Address(state, 28));

    // 4. 64 rounds (8 iterations of 8-way unrolled rounds)
    __ mv(w_ptr, sp);
    __ li(k_ptr, (intptr_t)K256);
    __ addi(x28, sp, 64 * 4);
    __ bind(L_round_loop);
    sha256_round(a, b, c, d, e, f, g, h, w_ptr, k_ptr, 0);
    sha256_round(h, a, b, c, d, e, f, g, w_ptr, k_ptr, 1);
    sha256_round(g, h, a, b, c, d, e, f, w_ptr, k_ptr, 2);
    sha256_round(f, g, h, a, b, c, d, e, w_ptr, k_ptr, 3);
    sha256_round(e, f, g, h, a, b, c, d, w_ptr, k_ptr, 4);
    sha256_round(d, e, f, g, h, a, b, c, w_ptr, k_ptr, 5);
    sha256_round(c, d, e, f, g, h, a, b, w_ptr, k_ptr, 6);
    sha256_round(b, c, d, e, f, g, h, a, w_ptr, k_ptr, 7);
    __ addi(w_ptr, w_ptr, 32);
    __ addi(k_ptr, k_ptr, 32);
    __ blt(w_ptr, x28, L_round_loop);

    // 5. Add working vars back to state[0..7]
    Register state_regs[8] = {a, b, c, d, e, f, g, h};
    for (int i = 0; i < 8; i++) {
      __ lw(t0, Address(state, i * 4));
      __ addw(state_regs[i], state_regs[i], t0);
      __ sw(state_regs[i], Address(state, i * 4));
    }

    if (multi_block) {
      __ addi(buf, buf, 64);
      __ addiw(ofs, ofs, 64);
      __ ble(ofs, limit, L_sha256_loop, /* is_far */ true);
    }

    __ bind(L_done);
    if (multi_block) {
      __ mv(c_rarg0, ofs);
    }
    __ addi(sp, sp, 256);
    __ pop_reg(saved_regs, sp);
    __ leave();
    __ ret();
    return start;
  }

  void sha512_round(Register a, Register b, Register c, Register d,
                    Register e, Register f, Register g, Register h,
                    Register w_ptr, Register k_ptr, int step) {
    __ ld(x14, Address(w_ptr, step * 8));
    __ ld(x15, Address(k_ptr, step * 8));
    __ add(x14, x14, x15);
    __ add(x14, x14, h);
    // Sigma1(e) = ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41)
    __ ror_imm(x15, e, 14, t0);
    __ ror_imm(x16, e, 18, t0);
    __ ror_imm(x17, e, 41, t0);
    __ xorr(x15, x15, x16);
    __ xorr(x15, x15, x17);
    __ add(x14, x14, x15);
    // Ch(e, f, g) = (e & f) ^ (~e & g)
    __ andr(x15, e, f);
    __ andn(x16, g, e, t0);
    __ xorr(x15, x15, x16);
    __ add(x14, x14, x15); // x14 = T1
    __ add(d, d, x14);     // d += T1
    // Sigma0(a) = ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39)
    __ ror_imm(x15, a, 28, t0);
    __ ror_imm(x16, a, 34, t0);
    __ ror_imm(x17, a, 39, t0);
    __ xorr(x15, x15, x16);
    __ xorr(x15, x15, x17);
    // Maj(a, b, c) = (a & b) ^ (c & (a ^ b))
    __ xorr(x16, a, b);
    __ andr(x16, x16, c);
    __ andr(x17, a, b);
    __ xorr(x16, x16, x17);
    __ add(x15, x15, x16); // x15 = T2
    __ add(h, x14, x15);   // h = T1 + T2
  }

  address generate_sha512_implCompress(bool multi_block, const char* name) {
    static const uint64_t K512[80] = {
      0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
      0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
      0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
      0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
      0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
      0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
      0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
      0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
      0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
      0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
      0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
      0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
      0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
      0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
      0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
      0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
      0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
      0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
      0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
      0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
    };

    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();

    RegSet saved_regs = RegSet::range(x18, x27);
    __ push_reg(saved_regs, sp);
    __ addi(sp, sp, -640); // 80 * 8 bytes for W[0..79]

    Register buf   = c_rarg0;
    Register state = c_rarg1;
    Register ofs   = c_rarg2;
    Register limit = c_rarg3;

    Label L_done, L_sha512_loop, L_w_loop, L_round_loop;
    if (multi_block) {
      __ sext(ofs, ofs, 32);
      __ sext(limit, limit, 32);
      __ bgt(ofs, limit, L_done, /* is_far */ true);
    }

    const Register a = x18, b = x19, c = x20, d = x21;
    const Register e = x22, f = x23, g = x24, h = x25;
    const Register k_ptr = x26, w_ptr = x27;

    __ bind(L_sha512_loop);

    // 1. Load W[0..15] from buf (big-endian 64-bit words)
    for (int i = 0; i < 16; i++) {
      __ ld(x14, Address(buf, i * 8));
      __ revb(x14, x14, t0, t1);
      __ sd(x14, Address(sp, i * 8));
    }

    // 2. Expand W[16..79]
    __ addi(w_ptr, sp, 16 * 8);
    __ addi(x28, sp, 80 * 8);
    __ bind(L_w_loop);
    __ ld(x14, Address(w_ptr, -15 * 8));
    __ ror_imm(x15, x14, 1, t0);
    __ ror_imm(x16, x14, 8, t0);
    __ srli(x14, x14, 7);
    __ xorr(x15, x15, x16);
    __ xorr(x14, x15, x14); // sigma0

    __ ld(x15, Address(w_ptr, -2 * 8));
    __ ror_imm(x16, x15, 19, t0);
    __ ror_imm(x17, x15, 61, t0);
    __ srli(x15, x15, 6);
    __ xorr(x16, x16, x17);
    __ xorr(x15, x16, x15); // sigma1

    __ ld(x16, Address(w_ptr, -16 * 8));
    __ ld(x17, Address(w_ptr, -7 * 8));
    __ add(x14, x14, x15);
    __ add(x16, x16, x17);
    __ add(x14, x14, x16);
    __ sd(x14, Address(w_ptr, 0));
    __ addi(w_ptr, w_ptr, 8);
    __ blt(w_ptr, x28, L_w_loop);

    // 3. Load state[0..7] into a..h
    __ ld(a, Address(state, 0));
    __ ld(b, Address(state, 8));
    __ ld(c, Address(state, 16));
    __ ld(d, Address(state, 24));
    __ ld(e, Address(state, 32));
    __ ld(f, Address(state, 40));
    __ ld(g, Address(state, 48));
    __ ld(h, Address(state, 56));

    // 4. 80 rounds (10 iterations of 8-way unrolled rounds)
    __ mv(w_ptr, sp);
    __ li(k_ptr, (intptr_t)K512);
    __ addi(x28, sp, 80 * 8);
    __ bind(L_round_loop);
    sha512_round(a, b, c, d, e, f, g, h, w_ptr, k_ptr, 0);
    sha512_round(h, a, b, c, d, e, f, g, w_ptr, k_ptr, 1);
    sha512_round(g, h, a, b, c, d, e, f, w_ptr, k_ptr, 2);
    sha512_round(f, g, h, a, b, c, d, e, w_ptr, k_ptr, 3);
    sha512_round(e, f, g, h, a, b, c, d, w_ptr, k_ptr, 4);
    sha512_round(d, e, f, g, h, a, b, c, w_ptr, k_ptr, 5);
    sha512_round(c, d, e, f, g, h, a, b, w_ptr, k_ptr, 6);
    sha512_round(b, c, d, e, f, g, h, a, w_ptr, k_ptr, 7);
    __ addi(w_ptr, w_ptr, 64);
    __ addi(k_ptr, k_ptr, 64);
    __ blt(w_ptr, x28, L_round_loop);

    // 5. Add working vars back to state[0..7]
    Register state_regs[8] = {a, b, c, d, e, f, g, h};
    for (int i = 0; i < 8; i++) {
      __ ld(t0, Address(state, i * 8));
      __ add(state_regs[i], state_regs[i], t0);
      __ sd(state_regs[i], Address(state, i * 8));
    }

    if (multi_block) {
      __ addi(buf, buf, 128);
      __ addiw(ofs, ofs, 128);
      __ ble(ofs, limit, L_sha512_loop, /* is_far */ true);
    }

    __ bind(L_done);
    if (multi_block) {
      __ mv(c_rarg0, ofs);
    }
    __ addi(sp, sp, 640);
    __ pop_reg(saved_regs, sp);
    __ leave();
    __ ret();
    return start;
  }

  void aes_load_keys(const Register &key, VectorRegister *working_vregs, int rounds) {
    const int step = 16;
    for (int i = 0; i < rounds; i++) {
      __ vle32_v(working_vregs[i], key);
      // The keys are stored in little-endian array, while we need
      // to operate in big-endian.
      // So performing an endian-swap here with vrev8.v instruction
      __ vrev8_v(working_vregs[i], working_vregs[i]);
      __ addi(key, key, step);
    }
  }

  void aes_encrypt(const VectorRegister &res, VectorRegister *working_vregs, int rounds) {
    assert(rounds <= 15, "rounds should be less than or equal to working_vregs size");

    __ vxor_vv(res, res, working_vregs[0]);
    for (int i = 1; i < rounds - 1; i++) {
      __ vaesem_vv(res, working_vregs[i]);
    }
    __ vaesef_vv(res, working_vregs[rounds - 1]);
  }

  // Arguments:
  //
  // Inputs:
  //   c_rarg0   - source byte array address
  //   c_rarg1   - destination byte array address
  //   c_rarg2   - sessionKe (key) in little endian int array
  //
  address generate_aescrypt_encryptBlock() {
    assert(UseAESIntrinsics, "need AES instructions (Zvkned extension) support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "aescrypt_encryptBlock");

    Label L_aes128, L_aes192;

    const Register from        = c_rarg0;  // source array address
    const Register to          = c_rarg1;  // destination array address
    const Register key         = c_rarg2;  // key array address
    const Register keylen      = c_rarg3;

    VectorRegister working_vregs[] = {
      v4, v5, v6, v7, v8, v9, v10, v11,
      v12, v13, v14, v15, v16, v17, v18
    };
    const VectorRegister res   = v19;

    address start = __ pc();
    __ enter();

    __ lwu(keylen, Address(key, arrayOopDesc::length_offset_in_bytes() - arrayOopDesc::base_offset_in_bytes(T_INT)));

    __ vsetivli(x0, 4, Assembler::e32, Assembler::m1);
    __ vle32_v(res, from);

    __ mv(t2, 52); // key length could be only {11, 13, 15} * 4 = {44, 52, 60}
    __ bltu(keylen, t2, L_aes128);
    __ beq(keylen, t2, L_aes192);
    // Else we fallthrough to the biggest case (256-bit key size)

    // Note: the following function performs key += 15*16
    aes_load_keys(key, working_vregs, 15);
    aes_encrypt(res, working_vregs, 15);
    __ vse32_v(res, to);
    __ mv(c_rarg0, zr);
    __ leave();
    __ ret();

    __ bind(L_aes192);
    // Note: the following function performs key += 13*16
    aes_load_keys(key, working_vregs, 13);
    aes_encrypt(res, working_vregs, 13);
    __ vse32_v(res, to);
    __ mv(c_rarg0, zr);
    __ leave();
    __ ret();

    __ bind(L_aes128);
    // Note: the following function performs key += 11*16
    aes_load_keys(key, working_vregs, 11);
    aes_encrypt(res, working_vregs, 11);
    __ vse32_v(res, to);
    __ mv(c_rarg0, zr);
    __ leave();
    __ ret();

    return start;
  }

  void aes_decrypt(const VectorRegister &res, VectorRegister *working_vregs, int rounds) {
    assert(rounds <= 15, "rounds should be less than or equal to working_vregs size");

    __ vxor_vv(res, res, working_vregs[rounds - 1]);
    for (int i = rounds - 2; i > 0; i--) {
      __ vaesdm_vv(res, working_vregs[i]);
    }
    __ vaesdf_vv(res, working_vregs[0]);
  }

  // Arguments:
  //
  // Inputs:
  //   c_rarg0   - source byte array address
  //   c_rarg1   - destination byte array address
  //   c_rarg2   - sessionKe (key) in little endian int array
  //
  address generate_aescrypt_decryptBlock() {
    assert(UseAESIntrinsics, "need AES instructions (Zvkned extension) support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "aescrypt_decryptBlock");

    Label L_aes128, L_aes192;

    const Register from        = c_rarg0;  // source array address
    const Register to          = c_rarg1;  // destination array address
    const Register key         = c_rarg2;  // key array address
    const Register keylen      = c_rarg3;

    VectorRegister working_vregs[] = {
      v4, v5, v6, v7, v8, v9, v10, v11,
      v12, v13, v14, v15, v16, v17, v18
    };
    const VectorRegister res   = v19;

    address start = __ pc();
    __ enter(); // required for proper stackwalking of RuntimeStub frame

    __ lwu(keylen, Address(key, arrayOopDesc::length_offset_in_bytes() - arrayOopDesc::base_offset_in_bytes(T_INT)));

    __ vsetivli(x0, 4, Assembler::e32, Assembler::m1);
    __ vle32_v(res, from);

    __ mv(t2, 52); // key length could be only {11, 13, 15} * 4 = {44, 52, 60}
    __ bltu(keylen, t2, L_aes128);
    __ beq(keylen, t2, L_aes192);
    // Else we fallthrough to the biggest case (256-bit key size)

    // Note: the following function performs key += 15*16
    aes_load_keys(key, working_vregs, 15);
    aes_decrypt(res, working_vregs, 15);
    __ vse32_v(res, to);
    __ mv(c_rarg0, zr);
    __ leave();
    __ ret();

    __ bind(L_aes192);
    // Note: the following function performs key += 13*16
    aes_load_keys(key, working_vregs, 13);
    aes_decrypt(res, working_vregs, 13);
    __ vse32_v(res, to);
    __ mv(c_rarg0, zr);
    __ leave();
    __ ret();

    __ bind(L_aes128);
    // Note: the following function performs key += 11*16
    aes_load_keys(key, working_vregs, 11);
    aes_decrypt(res, working_vregs, 11);
    __ vse32_v(res, to);
    __ mv(c_rarg0, zr);
    __ leave();
    __ ret();

    return start;
  }

  void cipherBlockChaining_encryptAESCrypt(int round, Register from, Register to, Register key,
                                           Register rvec, Register input_len) {
    const Register len = x29;

    VectorRegister working_vregs[] = {
      v1, v2, v3, v4, v5, v6, v7, v8,
      v9, v10, v11, v12, v13, v14, v15
    };

    const unsigned int BLOCK_SIZE = 16;

    __ mv(len, input_len);
    // load init rvec
    __ vsetivli(x0, 4, Assembler::e32, Assembler::m1);
    __ vle32_v(v16, rvec);

    aes_load_keys(key, working_vregs, round);
    Label L_enc_loop;
    __ bind(L_enc_loop);
      // Encrypt from source by block size
      __ vle32_v(v17, from);
      __ addi(from, from, BLOCK_SIZE);
      __ vxor_vv(v16, v16, v17);
      aes_encrypt(v16, working_vregs, round);
      __ vse32_v(v16, to);
      __ addi(to, to, BLOCK_SIZE);
      __ subi(len, len, BLOCK_SIZE);
      __ bnez(len, L_enc_loop);

    // save current rvec and return
    __ vse32_v(v16, rvec);
    __ mv(x10, input_len);
    __ leave();
    __ ret();
  }

  // Arguments:
  //
  // Inputs:
  //   c_rarg0   - source byte array address
  //   c_rarg1   - destination byte array address
  //   c_rarg2   - K (key) in little endian int array
  //   c_rarg3   - r vector byte array address
  //   c_rarg4   - input length
  //
  // Output:
  //   x10       - input length
  //
  address generate_cipherBlockChaining_encryptAESCrypt() {
    assert(UseAESIntrinsics, "need AES instructions (Zvkned extension) support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "cipherBlockChaining_encryptAESCrypt");

    const Register from       = c_rarg0;
    const Register to         = c_rarg1;
    const Register key        = c_rarg2;
    const Register rvec       = c_rarg3;
    const Register input_len  = c_rarg4;

    const Register keylen     = x28;

    address start = __ pc();
    __ enter();

    Label L_aes128, L_aes192;
    // Compute #rounds for AES based on the length of the key array
    __ lwu(keylen, Address(key, arrayOopDesc::length_offset_in_bytes() - arrayOopDesc::base_offset_in_bytes(T_INT)));
    __ mv(t0, 52);
    __ bltu(keylen, t0, L_aes128);
    __ beq(keylen, t0, L_aes192);
    // Else we fallthrough to the biggest case (256-bit key size)

    // Note: the following function performs key += 15*16
    cipherBlockChaining_encryptAESCrypt(15, from, to, key, rvec, input_len);

    // Note: the following function performs key += 11*16
    __ bind(L_aes128);
    cipherBlockChaining_encryptAESCrypt(11, from, to, key, rvec, input_len);

    // Note: the following function performs key += 13*16
    __ bind(L_aes192);
    cipherBlockChaining_encryptAESCrypt(13, from, to, key, rvec, input_len);

    return start;
  }

  void cipherBlockChaining_decryptAESCrypt(int round, Register from, Register to, Register key,
                                           Register rvec, Register input_len) {
    const Register len = x29;

    VectorRegister working_vregs[] = {
      v1, v2, v3, v4, v5, v6, v7, v8,
      v9, v10, v11, v12, v13, v14, v15
    };

    const unsigned int BLOCK_SIZE = 16;

    __ mv(len, input_len);
    // load init rvec
    __ vsetivli(x0, 4, Assembler::e32, Assembler::m1);
    __ vle32_v(v16, rvec);

    aes_load_keys(key, working_vregs, round);
    Label L_dec_loop;
    // Decrypt from source by block size
    __ bind(L_dec_loop);
      __ vle32_v(v17, from);
      __ addi(from, from, BLOCK_SIZE);
      __ vmv_v_v(v18, v17);
      aes_decrypt(v17, working_vregs, round);
      __ vxor_vv(v17, v17, v16);
      __ vse32_v(v17, to);
      __ vmv_v_v(v16, v18);
      __ addi(to, to, BLOCK_SIZE);
      __ subi(len, len, BLOCK_SIZE);
      __ bnez(len, L_dec_loop);

    // save current rvec and return
    __ vse32_v(v16, rvec);
    __ mv(x10, input_len);
    __ leave();
    __ ret();
  }

  // Arguments:
  //
  // Inputs:
  //   c_rarg0   - source byte array address
  //   c_rarg1   - destination byte array address
  //   c_rarg2   - K (key) in little endian int array
  //   c_rarg3   - r vector byte array address
  //   c_rarg4   - input length
  //
  // Output:
  //   x10       - input length
  //
  address generate_cipherBlockChaining_decryptAESCrypt() {
    assert(UseAESIntrinsics, "need AES instructions (Zvkned extension) support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "cipherBlockChaining_decryptAESCrypt");

    const Register from        = c_rarg0;
    const Register to          = c_rarg1;
    const Register key         = c_rarg2;
    const Register rvec        = c_rarg3;
    const Register input_len   = c_rarg4;

    const Register keylen      = x28;

    address start = __ pc();
    __ enter();

    Label L_aes128, L_aes192;
    // Compute #rounds for AES based on the length of the key array
    __ lwu(keylen, Address(key, arrayOopDesc::length_offset_in_bytes() - arrayOopDesc::base_offset_in_bytes(T_INT)));
    __ mv(t0, 52);
    __ bltu(keylen, t0, L_aes128);
    __ beq(keylen, t0, L_aes192);
    // Else we fallthrough to the biggest case (256-bit key size)

    // Note: the following function performs key += 15*16
    cipherBlockChaining_decryptAESCrypt(15, from, to, key, rvec, input_len);

    // Note: the following function performs key += 11*16
    __ bind(L_aes128);
    cipherBlockChaining_decryptAESCrypt(11, from, to, key, rvec, input_len);

    // Note: the following function performs key += 13*16
    __ bind(L_aes192);
    cipherBlockChaining_decryptAESCrypt(13, from, to, key, rvec, input_len);

    return start;
  }

  void ghash_loop(Register state, Register subkeyH, Register data, Register blocks,
                  VectorRegister vtmp1, VectorRegister vtmp2, VectorRegister vtmp3) {
    VectorRegister partial_hash = vtmp1;
    VectorRegister hash_subkey  = vtmp2;
    VectorRegister cipher_text  = vtmp3;

    const unsigned int BLOCK_SIZE = 16;

    __ vsetivli(x0, 2, Assembler::e64, Assembler::m1);
    __ vle64_v(hash_subkey, subkeyH);
    __ vrev8_v(hash_subkey, hash_subkey);
    __ vle64_v(partial_hash, state);
    __ vrev8_v(partial_hash, partial_hash);

    __ vsetivli(x0, 4, Assembler::e32, Assembler::m1);
    Label L_ghash_loop;
    __ bind(L_ghash_loop);
      __ vle32_v(cipher_text, data);
      __ addi(data, data, BLOCK_SIZE);
      __ vghsh_vv(partial_hash, hash_subkey, cipher_text);
      __ subi(blocks, blocks, 1);
      __ bnez(blocks, L_ghash_loop);

    __ vsetivli(x0, 2, Assembler::e64, Assembler::m1);
    __ vrev8_v(partial_hash, partial_hash);
    __ vse64_v(partial_hash, state);
  }

  /**
   *  Arguments:
   *
   *  Input:
   *  c_rarg0   - current state address
   *  c_rarg1   - H key address
   *  c_rarg2   - data address
   *  c_rarg3   - number of blocks
   *
   *  Output:
   *  Updated state at c_rarg0
   */
  address generate_ghash_processBlocks() {
    assert(UseGHASHIntrinsics, "need GHASH instructions (Zvkg extension) and Zvbb support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "ghash_processBlocks");

    address start = __ pc();
    __ enter();

    Register state   = c_rarg0;
    Register subkeyH = c_rarg1;
    Register data    = c_rarg2;
    Register blocks  = c_rarg3;

    VectorRegister vtmp1 = v1;
    VectorRegister vtmp2 = v2;
    VectorRegister vtmp3 = v3;

    ghash_loop(state, subkeyH, data, blocks, vtmp1, vtmp2, vtmp3);

    __ leave();
    __ ret();

    return start;
  }

  // -------------------------------------------------------------
  // Transcendental Math Stubs (dsin, dcos, dlog, dexp, dpow)
  // LP64D C ABI: args in fa0[, fa1], return in fa0; only caller-saved regs used.
  // -------------------------------------------------------------
  enum MathConstIndex {
    MC_ONE = 0,
    MC_TWO = 1,
    MC_HALF = 2,
    MC_NEG_HALF = 3,
    MC_TWO54 = 4,
    MC_64 = 5,
    MC_INV64 = 6,
    MC_LN2_HI = 7,
    MC_LN2_LO = 8,
    MC_LN2_64_HI = 9,
    MC_LN2_64_LO = 10,
    MC_INVLN2_64 = 11,
    MC_INVLN2_HI = 12,
    MC_INVLN2_LO = 13,
    MC_PIO2_1 = 14,
    MC_PIO2_2 = 15,
    MC_PIO2_3 = 16,
    MC_PIO2_4 = 17,
    MC_INV_PIO2 = 18,
    MC_L1 = 19,
    MC_E2 = 26,
    MC_P2_1 = 32,
    MC_PLN_3 = 38,
    MC_S1 = 46,
    MC_C1 = 52,
    MC_1024 = 58,
    MC_NEG1075 = 59
  };

  void emit_two_sum(FloatRegister s, FloatRegister err,
                    FloatRegister a, FloatRegister b,
                    FloatRegister tmp1, FloatRegister tmp2) {
    assert_different_registers(s, err, a, b, tmp1, tmp2);
    __ fadd_d(s, a, b);
    __ fsub_d(tmp1, s, a);
    __ fsub_d(tmp2, s, tmp1);
    __ fsub_d(tmp2, a, tmp2);
    __ fsub_d(err, b, tmp1);
    __ fadd_d(err, err, tmp2);
  }

  void emit_scale_pow2(FloatRegister val, Register k_reg) {
    assert_different_registers(k_reg, t0, t1);
    Label two_step, pos_k, done;
    __ addi(t0, k_reg, 1021);
    __ li(t1, 2043);
    __ bgtu(t0, t1, two_step);

    __ addi(t0, k_reg, 1023);
    __ slli(t0, t0, 52);
    __ fmv_d_x(ft0, t0);
    __ fmul_d(val, val, ft0);
    __ j(done);

    __ bind(two_step);
    __ li(t0, 512);
    __ bgez(k_reg, pos_k);
    __ li(t0, -512);
    __ bind(pos_k);
    __ sub(t1, k_reg, t0);
    __ addi(t0, t0, 1023);
    __ slli(t0, t0, 52);
    __ fmv_d_x(ft0, t0);
    __ addi(t1, t1, 1023);
    __ slli(t1, t1, 52);
    __ fmv_d_x(ft1, t1);
    __ fmul_d(val, val, ft0);
    __ fmul_d(val, val, ft1);

    __ bind(done);
  }

  void emit_kernel_sin(FloatRegister x, FloatRegister y, FloatRegister res, Register consts) {
    __ fmul_d(ft0, x, x);                               // z = x * x
    __ fmul_d(ft1, ft0, x);                             // v = z * x
    __ fld(ft2, Address(consts, (MC_S1 + 5) * 8));      // S6
    for (int i = 4; i >= 1; i--) {
      __ fld(ft3, Address(consts, (MC_S1 + i) * 8));
      __ fmadd_d(ft2, ft0, ft2, ft3);
    }
    __ fld(ft3, Address(consts, MC_HALF * 8));
    __ fmul_d(ft3, ft3, y);                             // 0.5 * y
    __ fnmsub_d(ft3, ft1, ft2, ft3);                    // 0.5 * y - v * r
    __ fmul_d(ft3, ft0, ft3);                           // z * (0.5 * y - v * r)
    __ fsub_d(ft3, ft3, y);                             // - y
    __ fld(ft4, Address(consts, MC_S1 * 8));
    __ fnmsub_d(ft3, ft1, ft4, ft3);                    // - v * S1
    __ fsub_d(res, x, ft3);
  }

  void emit_kernel_cos(FloatRegister x, FloatRegister y, FloatRegister res, Register consts) {
    __ fmul_d(ft0, x, x);                               // z = x * x
    __ fld(ft1, Address(consts, (MC_C1 + 5) * 8));      // C6
    for (int i = 4; i >= 0; i--) {
      __ fld(ft2, Address(consts, (MC_C1 + i) * 8));
      __ fmadd_d(ft1, ft0, ft1, ft2);
    }
    __ fmul_d(ft2, ft0, ft0);                           // z * z
    __ fmul_d(ft1, ft2, ft1);                           // r
    __ fld(ft2, Address(consts, MC_HALF * 8));
    __ fmul_d(ft2, ft2, ft0);                           // hz = 0.5 * z
    __ fld(ft3, Address(consts, MC_ONE * 8));           // 1.0
    __ fsub_d(ft4, ft3, ft2);                           // w = 1.0 - hz
    __ fsub_d(ft3, ft3, ft4);                           // 1.0 - w
    __ fsub_d(ft3, ft3, ft2);                           // (1.0 - w) - hz
    __ fnmsub_d(ft5, x, y, ft1);                        // r - x * y
    __ fadd_d(ft3, ft3, ft5);
    __ fadd_d(res, ft4, ft3);
  }

  address generate_dlog() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "dlog");
    address start = __ pc();

    Label ret_neg_inf, ret_nan, ret_inf_or_nan, ret_zero, normal, in_range, compute;

    __ fmv_x_d(t0, fa0);
    __ slli(t1, t0, 1);
    __ beqz(t1, ret_neg_inf);
    __ bltz(t0, ret_nan);
    __ li(t2, (int64_t)0x7ff0000000000000ULL);
    __ bgeu(t0, t2, ret_inf_or_nan);

    __ movptr(t3, (intptr_t)StubRoutines::riscv::math_consts_addr());
    __ mv(t4, zr); // k = 0
    __ li(t1, (int64_t)0x0010000000000000ULL);
    __ bgeu(t0, t1, normal);

    __ fld(ft0, Address(t3, MC_TWO54 * 8));
    __ fmul_d(fa0, fa0, ft0);
    __ fmv_x_d(t0, fa0);
    __ addi(t4, t4, -54);

    __ bind(normal);
    __ srli(t1, t0, 52);
    __ addi(t1, t1, -1023);
    __ add(t4, t4, t1);
    __ slli(t1, t0, 12);
    __ srli(t1, t1, 12);
    __ li(t2, (int64_t)0x3ff0000000000000ULL);
    __ orr(t0, t1, t2);
    __ li(t2, (int64_t)0x0006a09e667f3bcdULL);
    __ bleu(t1, t2, in_range);
    __ li(t2, (int64_t)0x0010000000000000ULL);
    __ sub(t0, t0, t2);
    __ addi(t4, t4, 1);

    __ bind(in_range);
    __ fmv_d_x(ft0, t0);
    __ fld(ft1, Address(t3, MC_ONE * 8));
    __ fsub_d(fa1, ft0, ft1); // f = m - 1.0
    __ bnez(t4, compute);
    __ fmv_x_d(t1, fa1);
    __ beqz(t1, ret_zero);

    __ bind(compute);
    __ fld(ft2, Address(t3, MC_TWO * 8));
    __ fadd_d(ft0, ft2, fa1);
    __ fdiv_d(fa2, fa1, ft0); // s = f / (2.0 + f)
    __ fmul_d(fa3, fa2, fa2); // z = s * s

    __ fld(fa4, Address(t3, (MC_L1 + 6) * 8));
    for (int i = 5; i >= 0; i--) {
      __ fld(ft0, Address(t3, (MC_L1 + i) * 8));
      __ fmadd_d(fa4, fa3, fa4, ft0);
    }
    __ fmul_d(fa4, fa3, fa4); // R(z)

    __ fmul_d(ft0, fa1, fa1); // f2_hi
    __ fmsub_d(ft1, fa1, fa1, ft0); // f2_lo
    __ fld(ft2, Address(t3, MC_HALF * 8));
    __ fmul_d(ft0, ft0, ft2); // hfsq_hi
    __ fmul_d(ft1, ft1, ft2); // hfsq_lo

    __ fcvt_d_l(ft3, t4); // fk
    __ fld(ft4, Address(t3, MC_LN2_HI * 8));
    __ fld(ft5, Address(t3, MC_LN2_LO * 8));
    __ fmul_d(ft6, ft3, ft4);                       // fk_ln2_hi = RN(fk * ln2_hi)
    __ fmsub_d(ft4, ft3, ft4, ft6);                 // fk_ln2_err = fk * ln2_hi - fk_ln2_hi (exact)
    __ fmadd_d(ft7, ft3, ft5, ft4);                 // fk_ln2_lo = fk * ln2_lo + fk_ln2_err

    __ fneg_d(ft2, ft0);                            // -hfsq_hi (preserve ft0 = hfsq_hi)
    emit_two_sum(fa5, fa6, fa1, ft2, ft3, ft4);     // f_hi + f_lo = f - hfsq_hi
    emit_two_sum(ft8, ft9, ft6, fa5, ft3, ft4);     // ft8 + ft9 = fk_ln2_hi + f_hi

    __ fadd_d(ft3, ft0, ft1);                       // hfsq_hi + hfsq_lo
    __ fadd_d(ft3, ft3, fa4);                       // hfsq_hi + hfsq_lo + R
    __ fmadd_d(ft3, fa2, ft3, ft7);                 // s*(hfsq_hi + hfsq_lo + R) + fk_ln2_lo
    __ fsub_d(ft4, fa6, ft1);                       // f_lo - hfsq_lo
    __ fadd_d(ft3, ft3, ft4);                       // f_lo - hfsq_lo + s*(hfsq_hi + hfsq_lo + R) + fk_ln2_lo
    __ fadd_d(ft9, ft9, ft3);
    __ fadd_d(fa0, ft8, ft9);
    __ ret();

    __ bind(ret_neg_inf);
    __ li(t0, (int64_t)0xfff0000000000000ULL);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_nan);
    __ li(t0, (int64_t)0x7ff8000000000000ULL);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_inf_or_nan);
    __ fadd_d(fa0, fa0, fa0);
    __ ret();

    __ bind(ret_zero);
    __ fmv_d_x(fa0, zr);
    __ ret();

    return start;
  }

  address generate_dexp() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "dexp");
    address start = __ pc();

    Label check_bounds, ret_inf, ret_zero, ret_tiny, ret_nan_self, check_neg_bound, check_tiny;

    __ fmv_x_d(t0, fa0);
    __ slli(t1, t0, 1);
    __ srli(t1, t1, 1); // abs_u
    __ li(t2, (int64_t)0x7ff0000000000000ULL);
    __ bltu(t1, t2, check_bounds);
    __ bne(t1, t2, ret_nan_self);
    __ bltz(t0, ret_zero); // -Inf -> +0.0
    __ ret();              // +Inf -> +Inf

    __ bind(ret_nan_self);
    __ fadd_d(fa0, fa0, fa0);
    __ ret();

    __ bind(check_bounds);
    __ bltz(t0, check_neg_bound);
    __ li(t2, (int64_t)0x40862e42fefa39efULL);
    __ bgtu(t0, t2, ret_inf);
    __ j(check_tiny);

    __ bind(check_neg_bound);
    __ li(t2, (int64_t)0x40874910d52d3052ULL);
    __ bgeu(t1, t2, ret_zero);

    __ bind(check_tiny);
    __ movptr(t3, (intptr_t)StubRoutines::riscv::math_consts_addr());
    __ li(t2, (int64_t)0x3c90000000000000ULL);
    __ bltu(t1, t2, ret_tiny);

    __ fld(ft0, Address(t3, MC_INVLN2_64 * 8));
    __ fmul_d(ft1, fa0, ft0);
    __ fcvt_l_d(t4, ft1, Assembler::rne);
    __ fcvt_d_l(ft0, t4);

    __ fld(ft1, Address(t3, MC_LN2_64_HI * 8));
    __ fld(ft2, Address(t3, MC_LN2_64_LO * 8));
    __ fnmsub_d(ft3, ft0, ft1, fa0); // r_hi = x - fn * ln2_64_hi
    __ fmul_d(ft4, ft0, ft2);        // r_lo = fn * ln2_64_lo
    __ fsub_d(fa1, ft3, ft4);        // r

    __ andi(t0, t4, 63);             // j
    __ srai(t5, t4, 6);              // k
    __ movptr(t1, (intptr_t)StubRoutines::riscv::math_exp2_table_addr());
    __ slli(t0, t0, 4);
    __ add(t1, t1, t0);
    __ fld(fa2, Address(t1, 0));     // T_hi
    __ fld(fa3, Address(t1, 8));     // T_lo

    __ fld(ft0, Address(t3, (MC_E2 + 5) * 8)); // E7
    for (int i = 4; i >= 0; i--) {
      __ fld(ft1, Address(t3, (MC_E2 + i) * 8));
      __ fmadd_d(ft0, fa1, ft0, ft1);
    }
    __ fld(ft1, Address(t3, MC_ONE * 8));
    __ fmadd_d(ft0, fa1, ft0, ft1);
    __ fmul_d(ft0, fa1, ft0);        // p(r)

    __ fmadd_d(ft1, fa2, ft0, fa3);  // T_lo + T_hi * p(r)
    __ fadd_d(fa0, fa2, ft1);
    emit_scale_pow2(fa0, t5);
    __ ret();

    __ bind(ret_inf);
    __ li(t0, (int64_t)0x7ff0000000000000ULL);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_zero);
    __ fmv_d_x(fa0, zr);
    __ ret();

    __ bind(ret_tiny);
    __ fld(ft0, Address(t3, MC_ONE * 8));
    __ fadd_d(fa0, ft0, fa0);
    __ ret();

    return start;
  }

  address generate_dpow() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "dpow");
    address start = __ pc();

    Label ret_one, ret_nan_add, ret_qnan, ret_inf_or_zero, ret_signed_res;
    Label not_y_inf, not_y_one, yisint_done, check_x_inf, check_x_one, check_x_neg;
    Label strip_x_sign, check_extreme_y, check_y_half, normal_x, compute_pow;
    Label ret_inf_s, ret_zero_s;

    __ fmv_x_d(t0, fa0); // ux
    __ fmv_x_d(t1, fa1); // uy

    // 1. y == +-0.0 -> 1.0
    __ slli(t2, t1, 1);
    __ beqz(t2, ret_one);

    // 2. NaN(x) || NaN(y) -> fa0 + fa1
    __ slli(t2, t0, 1);
    __ srli(t2, t2, 1); // abs_x
    __ slli(t3, t1, 1);
    __ srli(t3, t3, 1); // abs_y
    __ li(t4, (int64_t)0x7ff0000000000000ULL);
    __ bgtu(t2, t4, ret_nan_add);
    __ bgtu(t3, t4, ret_nan_add);

    // 3. y == +-Inf
    __ li(t5, (int64_t)0x3ff0000000000000ULL); // 1.0
    __ bne(t3, t4, not_y_inf);
    __ beq(t2, t5, ret_qnan); // pow(+-1.0, +-Inf) == NaN
    __ sltu(a0, t5, t2);      // |x| > 1
    __ srli(a1, t1, 63);      // y < 0
    __ xorr(a0, a0, a1);
    __ mv(a3, zr);            // s_mask = 0
    __ j(ret_inf_or_zero);

    __ bind(not_y_inf);
    // 4. Fast paths for y == 1.0, -1.0, 2.0
    __ bne(t1, t5, not_y_one);
    __ ret();
    __ bind(not_y_one);

    Label not_y_neg_one, not_y_two;
    __ li(a0, (int64_t)0xbff0000000000000ULL);
    __ bne(t1, a0, not_y_neg_one);
    __ fmv_d_x(ft0, t5);
    __ fdiv_d(fa0, ft0, fa0);
    __ ret();
    __ bind(not_y_neg_one);

    __ li(a0, (int64_t)0x4000000000000000ULL);
    __ bne(t1, a0, not_y_two);
    __ fmul_d(fa0, fa0, fa0);
    __ ret();
    __ bind(not_y_two);

    // 5. Compute yisint in a2: 0 = not int, 1 = odd int, 2 = even int
    __ srli(a0, t3, 52);
    __ li(a1, 1023 + 53);
    __ li(a2, 2);
    __ bge(a0, a1, yisint_done);
    __ li(a1, 1023);
    __ mv(a2, zr);
    __ blt(a0, a1, yisint_done);
    __ sub(a0, a0, a1);
    __ li(a1, 52);
    __ sub(a0, a1, a0);       // shift = 52 - (exp_y - 1023)
    __ slli(a1, t3, 12);
    __ srli(a1, a1, 12);
    __ li(a3, (int64_t)0x0010000000000000ULL);
    __ orr(a1, a1, a3);       // mant_y
    __ srl(a3, a1, a0);       // j = mant_y >> shift
    __ sll(a4, a3, a0);
    __ bne(a4, a1, yisint_done);
    __ andi(a3, a3, 1);
    __ li(a2, 2);
    __ sub(a2, a2, a3);
    __ bind(yisint_done);

    // 6. x == +-0.0
    __ bnez(t2, check_x_inf);
    __ srli(a0, t1, 63);      // 1 if y < 0 -> +Inf, else +0.0
    __ mv(a3, zr);
    __ beqz(t0, ret_inf_or_zero); // +0.0
    __ li(a4, 1);
    __ bne(a2, a4, ret_inf_or_zero);
    __ li(a3, 1);
    __ slli(a3, a3, 63);
    __ j(ret_inf_or_zero);

    __ bind(check_x_inf);
    // 7. x == +-Inf
    __ bne(t2, t4, check_x_one);
    __ srli(a0, t1, 63);
    __ xori(a0, a0, 1);       // 1 if y > 0 -> +Inf, else +0.0
    __ mv(a3, zr);
    __ bgez(t0, ret_inf_or_zero);
    __ li(a4, 1);
    __ bne(a2, a4, ret_inf_or_zero);
    __ li(a3, 1);
    __ slli(a3, a3, 63);
    __ j(ret_inf_or_zero);

    __ bind(check_x_one);
    // 8. x == +1.0 / -1.0
    __ beq(t0, t5, ret_one);
    __ li(a0, (int64_t)0xbff0000000000000ULL);
    __ bne(t0, a0, check_x_neg);
    __ beqz(a2, ret_qnan);
    __ li(a4, 1);
    __ bne(a2, a4, ret_one);
    __ fmv_d_x(fa0, a0); // -1.0
    __ ret();

    // 9. Remaining x < 0
    __ bind(check_x_neg);
    __ mv(a3, zr); // s_mask = 0
    __ bgez(t0, check_extreme_y);
    __ beqz(a2, ret_qnan);
    __ li(a4, 1);
    __ bne(a2, a4, strip_x_sign);
    __ li(a3, 1);
    __ slli(a3, a3, 63);
    __ bind(strip_x_sign);
    __ mv(t0, t2);
    __ fmv_d_x(fa0, t0);

    // 10. |y| >= 2^64
    __ bind(check_extreme_y);
    __ li(a0, (int64_t)0x43f0000000000000ULL);
    __ bltu(t3, a0, check_y_half);
    __ sltu(a0, t5, t2);
    __ srli(a1, t1, 63);
    __ xorr(a0, a0, a1);
    __ j(ret_inf_or_zero);

    __ bind(check_y_half);
    // 11. y == 0.5 (x > 0 guaranteed)
    __ li(a0, (int64_t)0x3fe0000000000000ULL);
    __ bne(t1, a0, compute_pow);
    __ fsqrt_d(fa0, fa0);
    __ ret();

    // 12. Normal path (x > 0, 0 < |y| < 2^64, s_mask in a3)
    __ bind(compute_pow);
    __ movptr(t3, (intptr_t)StubRoutines::riscv::math_consts_addr());
    __ mv(t4, zr); // n = 0
    __ li(t1, (int64_t)0x0010000000000000ULL);
    __ bgeu(t0, t1, normal_x);
    __ fld(ft0, Address(t3, MC_TWO54 * 8));
    __ fmul_d(fa0, fa0, ft0);
    __ fmv_x_d(t0, fa0);
    __ addi(t4, t4, -54);

    __ bind(normal_x);
    __ srli(t1, t0, 52);
    __ addi(t1, t1, -1023);
    __ add(t4, t4, t1);       // n
    __ slli(t1, t0, 12);
    __ srli(t1, t1, 12);      // mant
    __ orr(t0, t1, t5);       // m_bits
    __ fmv_d_x(fa0, t0);      // m in [1, 2)

    // idx = (mant + 0x0000200000000000) >> 46
    __ li(t2, (int64_t)0x0000200000000000ULL);
    __ add(t1, t1, t2);
    __ srli(t1, t1, 46);      // idx (0..64)
    __ movptr(t2, (intptr_t)StubRoutines::riscv::math_log2_table_addr());
    __ slli(a0, t1, 3);
    __ slli(t1, t1, 4);
    __ add(t1, t1, a0);       // idx * 24
    __ add(t2, t2, t1);
    __ fld(ft0, Address(t2, 0));  // r_i
    __ fld(ft8, Address(t2, 8));  // L_hi
    __ fld(ft9, Address(t2, 16)); // L_lo

    // m_hi = m_bits & ~0x7ffffff, m_lo = m - m_hi
    __ srli(t1, t0, 27);
    __ slli(t1, t1, 27);
    __ fmv_d_x(fa2, t1);      // m_hi
    __ fsub_d(fa3, fa0, fa2); // m_lo

    __ fld(ft1, Address(t3, MC_ONE * 8));
    __ fmsub_d(ft2, fa2, ft0, ft1); // u_hi = m_hi * r_i - 1.0
    __ fmul_d(ft3, fa3, ft0);       // u_lo = m_lo * r_i
    emit_two_sum(fa2, fa3, ft2, ft3, ft4, ft5); // s_hi = fa2, s_lo = fa3

    // s2_hi, s2_lo
    __ fmul_d(fa4, fa2, fa2);
    __ fmsub_d(ft2, fa2, fa2, fa4);
    __ fadd_d(ft3, fa2, fa2);
    __ fmadd_d(fa5, ft3, fa3, ft2);

    // q = s_hi^3 * (Pln_3 + ...)
    __ fld(fa6, Address(t3, (MC_PLN_3 + 7) * 8));
    for (int i = 6; i >= 0; i--) {
      __ fld(ft2, Address(t3, (MC_PLN_3 + i) * 8));
      __ fmadd_d(fa6, fa2, fa6, ft2);
    }
    __ fmul_d(ft2, fa2, fa4);
    __ fmul_d(fa6, fa6, ft2);

    // t_hi = -0.5 * s2_hi, t_lo = -0.5 * s2_lo + q
    __ fld(ft0, Address(t3, MC_NEG_HALF * 8));
    __ fmul_d(ft2, ft0, fa4);
    __ fmadd_d(ft3, ft0, fa5, fa6);
    emit_two_sum(ft4, ft5, fa2, ft2, ft6, ft7);
    __ fadd_d(ft5, ft5, fa3);
    __ fadd_d(ft5, ft5, ft3);
    emit_two_sum(fa6, fa7, ft4, ft5, ft6, ft7); // ln_hi = fa6, ln_lo = fa7

    // (ln_hi, ln_lo) * (invln2_hi, invln2_lo)
    __ fld(ft0, Address(t3, MC_INVLN2_HI * 8));
    __ fld(ft1, Address(t3, MC_INVLN2_LO * 8));
    __ fmul_d(ft2, fa6, ft0);         // l_hi
    __ fmsub_d(ft3, fa6, ft0, ft2);   // l_err
    __ fmadd_d(ft4, fa7, ft0, ft3);
    __ fmadd_d(ft3, fa6, ft1, ft4);   // l_lo

    // w = n + L_hi + L_lo + l_hi + l_lo
    __ fcvt_d_l(ft0, t4);             // fn
    emit_two_sum(ft4, ft5, ft0, ft8, ft6, ft7);
    emit_two_sum(fa2, ft6, ft4, ft2, ft0, ft1);
    __ fadd_d(ft5, ft5, ft9);
    __ fadd_d(ft5, ft5, ft3);
    __ fadd_d(ft5, ft5, ft6);
    emit_two_sum(fa4, fa5, fa2, ft5, ft0, ft1); // w_hi = fa4, w_lo = fa5

    // z = y * (w_hi + w_lo)
    __ fmul_d(ft2, fa1, fa4);
    __ fmsub_d(ft3, fa1, fa4, ft2);
    __ fmadd_d(ft4, fa1, fa5, ft3);
    emit_two_sum(fa2, fa3, ft2, ft4, ft0, ft1); // z_hi = fa2, z_lo = fa3

    // Overflow / underflow bounds on (z_hi, z_lo)
    Label not_ovf, not_udf;
    __ fld(ft0, Address(t3, MC_1024 * 8));
    __ flt_d(t0, ft0, fa2);
    __ bnez(t0, ret_inf_s);
    __ feq_d(t0, fa2, ft0);
    __ beqz(t0, not_ovf);
    __ fmv_d_x(ft1, zr);
    __ fle_d(t0, ft1, fa3);
    __ bnez(t0, ret_inf_s);
    __ bind(not_ovf);

    __ fld(ft0, Address(t3, MC_NEG1075 * 8));
    __ flt_d(t0, fa2, ft0);
    __ bnez(t0, ret_zero_s);
    __ feq_d(t0, fa2, ft0);
    __ beqz(t0, not_udf);
    __ fmv_d_x(ft1, zr);
    __ fle_d(t0, fa3, ft1);
    __ bnez(t0, ret_zero_s);
    __ bind(not_udf);

    // Final exp2(z_hi + z_lo)
    __ fld(ft0, Address(t3, MC_64 * 8));
    __ fmul_d(ft1, fa2, ft0);
    __ fcvt_l_d(t4, ft1, Assembler::rne);
    __ fcvt_d_l(ft0, t4);
    __ fld(ft1, Address(t3, MC_INV64 * 8));
    __ fnmsub_d(ft2, ft0, ft1, fa2);
    __ fadd_d(fa1, ft2, fa3);        // r

    __ andi(t0, t4, 63);              // j
    __ srai(t5, t4, 6);               // k
    __ movptr(t1, (intptr_t)StubRoutines::riscv::math_exp2_table_addr());
    __ slli(t0, t0, 4);
    __ add(t1, t1, t0);
    __ fld(fa2, Address(t1, 0));      // T_hi
    __ fld(fa3, Address(t1, 8));      // T_lo

    __ fld(ft2, Address(t3, (MC_P2_1 + 5) * 8));
    for (int i = 4; i >= 0; i--) {
      __ fld(ft0, Address(t3, (MC_P2_1 + i) * 8));
      __ fmadd_d(ft2, fa1, ft2, ft0);
    }
    __ fmul_d(ft2, fa1, ft2);         // p2(r)

    __ fmadd_d(ft0, fa2, ft2, fa3);
    __ fadd_d(fa0, fa2, ft0);
    emit_scale_pow2(fa0, t5);
    __ fmv_x_d(t0, fa0);
    __ orr(t0, t0, a3);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_one);
    __ li(t0, (int64_t)0x3ff0000000000000ULL);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_nan_add);
    __ fadd_d(fa0, fa0, fa1);
    __ ret();

    __ bind(ret_qnan);
    __ li(t0, (int64_t)0x7ff8000000000000ULL);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_inf_or_zero);
    __ mv(t0, zr);
    __ beqz(a0, ret_signed_res);
    __ mv(t0, t4); // +Inf
    __ bind(ret_signed_res);
    __ orr(t0, t0, a3);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_inf_s);
    __ li(t0, (int64_t)0x7ff0000000000000ULL);
    __ orr(t0, t0, a3);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_zero_s);
    __ fmv_d_x(fa0, a3);
    __ ret();

    return start;
  }

  address generate_dsin() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "dsin");
    address start = __ pc();

    Label ret_self, ret_nan, fallback, small_x, do_cos, apply_sign, ret_xor_sign;

    __ fmv_x_d(t0, fa0);
    __ srli(a0, t0, 63);
    __ slli(a0, a0, 63); // original sign bit
    __ slli(t1, t0, 1);
    __ srli(t1, t1, 1);  // abs_u

    __ li(t2, (int64_t)0x3e40000000000000ULL); // 2^-27
    __ bltu(t1, t2, ret_self);
    __ li(t2, (int64_t)0x7ff0000000000000ULL);
    __ bgeu(t1, t2, ret_nan);
    __ li(t2, (int64_t)0x413921fb54442d18ULL); // 2^20 * pi/2
    __ bgtu(t1, t2, fallback);

    __ movptr(t3, (intptr_t)StubRoutines::riscv::math_consts_addr());
    __ fabs_d(fa1, fa0); // |x|
    __ li(t2, (int64_t)0x3fe921fb54442d18ULL); // pi/4
    __ bleu(t1, t2, small_x);

    // 3-stage Cody-Waite reduction on |x|
    __ fld(ft0, Address(t3, MC_INV_PIO2 * 8));
    __ fmul_d(ft1, fa1, ft0);
    __ fcvt_l_d(t4, ft1, Assembler::rne);
    __ fcvt_d_l(ft0, t4);

    __ fld(ft1, Address(t3, MC_PIO2_1 * 8));
    __ fld(ft2, Address(t3, MC_PIO2_2 * 8));
    __ fld(ft3, Address(t3, MC_PIO2_3 * 8));
    __ fld(ft4, Address(t3, MC_PIO2_4 * 8));
    __ fnmsub_d(ft5, ft0, ft1, fa1);                // t1 = |x| - fn * pio2_1 (exact)
    __ fmul_d(ft6, ft0, ft2);                       // p2 = fn * pio2_2 (exact for |n| <= 2^20)
    __ fneg_d(ft6, ft6);                            // -p2
    emit_two_sum(ft7, ft8, ft5, ft6, ft9, ft10);    // t2 + e2 = t1 - p2
    __ fmul_d(ft5, ft0, ft3);                       // p3 = RN(fn * pio2_3)
    __ fmsub_d(ft1, ft0, ft3, ft5);                 // p3_err = fn * pio2_3 - p3 (exact)
    __ fneg_d(ft5, ft5);                            // -p3
    emit_two_sum(fa1, ft6, ft7, ft5, ft9, ft10);    // y_hi + e3 = t2 - p3
    __ fadd_d(ft8, ft8, ft6);                       // e2 + e3
    __ fsub_d(ft8, ft8, ft1);                       // e2 + e3 - p3_err
    __ fnmsub_d(fa2, ft0, ft4, ft8);                // y_lo = (e2 + e3 - p3_err) - fn * pio2_4

    __ andi(t5, t4, 3);
    __ andi(t0, t5, 1);
    __ bnez(t0, do_cos);
    emit_kernel_sin(fa1, fa2, fa0, t3);
    __ j(apply_sign);

    __ bind(do_cos);
    emit_kernel_cos(fa1, fa2, fa0, t3);

    __ bind(apply_sign);
    __ andi(t0, t5, 2);
    __ beqz(t0, ret_xor_sign);
    __ fneg_d(fa0, fa0);
    __ bind(ret_xor_sign);
    __ fmv_x_d(t0, fa0);
    __ xorr(t0, t0, a0);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(small_x);
    __ fmv_d_x(fa2, zr);
    emit_kernel_sin(fa1, fa2, fa0, t3);
    __ fmv_x_d(t0, fa0);
    __ xorr(t0, t0, a0);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_self);
    __ ret();

    __ bind(ret_nan);
    __ fsub_d(fa0, fa0, fa0);
    __ ret();

    __ bind(fallback);
    __ movptr(t2, (intptr_t)CAST_FROM_FN_PTR(address, SharedRuntime::dsin));
    __ jr(t2);

    return start;
  }

  address generate_dcos() {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "dcos");
    address start = __ pc();

    Label ret_one, ret_nan, fallback, small_x, do_sin, check_neg, done_cos;

    __ fmv_x_d(t0, fa0);
    __ slli(t1, t0, 1);
    __ srli(t1, t1, 1);  // abs_u

    __ li(t2, (int64_t)0x3e40000000000000ULL);
    __ bltu(t1, t2, ret_one);
    __ li(t2, (int64_t)0x7ff0000000000000ULL);
    __ bgeu(t1, t2, ret_nan);
    __ li(t2, (int64_t)0x413921fb54442d18ULL); // 2^20 * pi/2
    __ bgtu(t1, t2, fallback);

    __ movptr(t3, (intptr_t)StubRoutines::riscv::math_consts_addr());
    __ fabs_d(fa1, fa0);
    __ li(t2, (int64_t)0x3fe921fb54442d18ULL);
    __ bleu(t1, t2, small_x);

    __ fld(ft0, Address(t3, MC_INV_PIO2 * 8));
    __ fmul_d(ft1, fa1, ft0);
    __ fcvt_l_d(t4, ft1, Assembler::rne);
    __ fcvt_d_l(ft0, t4);

    __ fld(ft1, Address(t3, MC_PIO2_1 * 8));
    __ fld(ft2, Address(t3, MC_PIO2_2 * 8));
    __ fld(ft3, Address(t3, MC_PIO2_3 * 8));
    __ fld(ft4, Address(t3, MC_PIO2_4 * 8));
    __ fnmsub_d(ft5, ft0, ft1, fa1);                // t1 = |x| - fn * pio2_1 (exact)
    __ fmul_d(ft6, ft0, ft2);                       // p2 = fn * pio2_2 (exact for |n| <= 2^20)
    __ fneg_d(ft6, ft6);                            // -p2
    emit_two_sum(ft7, ft8, ft5, ft6, ft9, ft10);    // t2 + e2 = t1 - p2
    __ fmul_d(ft5, ft0, ft3);                       // p3 = RN(fn * pio2_3)
    __ fmsub_d(ft1, ft0, ft3, ft5);                 // p3_err = fn * pio2_3 - p3 (exact)
    __ fneg_d(ft5, ft5);                            // -p3
    emit_two_sum(fa1, ft6, ft7, ft5, ft9, ft10);    // y_hi + e3 = t2 - p3
    __ fadd_d(ft8, ft8, ft6);                       // e2 + e3
    __ fsub_d(ft8, ft8, ft1);                       // e2 + e3 - p3_err
    __ fnmsub_d(fa2, ft0, ft4, ft8);                // y_lo = (e2 + e3 - p3_err) - fn * pio2_4

    __ andi(t5, t4, 3);
    __ andi(t0, t5, 1);
    __ bnez(t0, do_sin);
    emit_kernel_cos(fa1, fa2, fa0, t3);
    __ j(check_neg);

    __ bind(do_sin);
    emit_kernel_sin(fa1, fa2, fa0, t3);

    __ bind(check_neg);
    __ addi(t0, t5, 1);
    __ andi(t0, t0, 2);
    __ beqz(t0, done_cos);
    __ fneg_d(fa0, fa0);
    __ bind(done_cos);
    __ ret();

    __ bind(small_x);
    __ fmv_d_x(fa2, zr);
    emit_kernel_cos(fa1, fa2, fa0, t3);
    __ ret();

    __ bind(ret_one);
    __ li(t0, (int64_t)0x3ff0000000000000ULL);
    __ fmv_d_x(fa0, t0);
    __ ret();

    __ bind(ret_nan);
    __ fsub_d(fa0, fa0, fa0);
    __ ret();

    __ bind(fallback);
    __ movptr(t2, (intptr_t)CAST_FROM_FN_PTR(address, SharedRuntime::dcos));
    __ jr(t2);

    return start;
  }

  void generate_math_stubs() {
    StubRoutines::riscv::_dsin = generate_dsin();
    StubRoutines::riscv::_dcos = generate_dcos();
    StubRoutines::riscv::_dlog = generate_dlog();
    StubRoutines::riscv::_dexp = generate_dexp();
    StubRoutines::riscv::_dpow = generate_dpow();

    StubRoutines::_intrinsic_sin   = CAST_TO_FN_PTR(double (*)(double),         StubRoutines::riscv::_dsin);
    StubRoutines::_intrinsic_cos   = CAST_TO_FN_PTR(double (*)(double),         StubRoutines::riscv::_dcos);
    StubRoutines::_intrinsic_log   = CAST_TO_FN_PTR(double (*)(double),         StubRoutines::riscv::_dlog);
    StubRoutines::_intrinsic_exp   = CAST_TO_FN_PTR(double (*)(double),         StubRoutines::riscv::_dexp);
    StubRoutines::_intrinsic_pow   = CAST_TO_FN_PTR(double (*)(double, double), StubRoutines::riscv::_dpow);
    StubRoutines::_intrinsic_tan   = CAST_TO_FN_PTR(double (*)(double),         SharedRuntime::dtan);
    StubRoutines::_intrinsic_log10 = CAST_TO_FN_PTR(double (*)(double),         SharedRuntime::dlog10);
  }

  // -------------------------------------------------------------
  // RVV Adler32 & Base64 Intrinsics
  // -------------------------------------------------------------
  address generate_updateBytesAdler32() {
    assert(UseAdler32Intrinsics, "need Adler32 intrinsics support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "updateBytesAdler32");
    address start = __ pc();

    const Register adler     = c_rarg0;
    const Register buf       = c_rarg1;
    const Register len       = c_rarg2;
    const Register s1        = c_rarg3;
    const Register s2        = c_rarg4;
    const Register vl_max    = c_rarg5;
    const Register nmax_reg  = c_rarg6;
    const Register base_reg  = c_rarg7;
    const Register rem       = t2;
    const Register rem_start = t3;
    const Register tmp1      = t4;
    const Register tmp2      = t5;
    const Register tmp3      = t6;

    Label L_done, L_chunk_loop, L_rem_ok, L_vec_loop;
    Label L_tail_vector, L_tail_scalar, L_tail_scalar_loop, L_pack;

    __ enter();
    __ sext_w(len, len);
    __ blez(len, L_done);
    __ beqz(buf, L_done);

    __ zext(s1, adler, 16);
    __ srli(s2, adler, 16);
    __ zext(s2, s2, 16);

    __ li(base_reg, 65521);
    __ li(nmax_reg, 5552);

    __ li(t0, 16);
    __ blt(len, t0, L_tail_scalar);

    __ vsetvli(vl_max, nmax_reg, Assembler::e8, Assembler::m2);
    __ blt(len, vl_max, L_tail_vector);

    __ bind(L_chunk_loop);
    __ mv(rem, nmax_reg);
    __ bge(len, nmax_reg, L_rem_ok);
    __ mv(rem, len);
    __ bind(L_rem_ok);
    __ mv(rem_start, rem);

    __ vsetvli(zr, vl_max, Assembler::e32, Assembler::m8);
    __ vmv_v_i(v8, 0);
    __ vmv_v_i(v16, 0);

    __ bind(L_vec_loop);
    __ vsetvli(zr, vl_max, Assembler::e8, Assembler::m2);
    __ vle8_v(v4, buf);
    __ add(buf, buf, vl_max);
    __ sub(rem, rem, vl_max);
    __ vsetvli(zr, vl_max, Assembler::e32, Assembler::m8);
    __ vadd_vv(v16, v16, v8);
    __ vzext_vf4(v24, v4);
    __ vadd_vv(v8, v8, v24);
    __ bge(rem, vl_max, L_vec_loop);

    __ sub(tmp1, rem_start, rem);
    __ sub(len, len, tmp1);
    __ mul(t0, tmp1, s1);
    __ add(s2, s2, t0);

    __ vid_v(v24);
    __ vrsub_vx(v24, v24, vl_max);
    __ vmul_vv(v24, v8, v24);

    __ vsetivli(zr, 1, Assembler::e64, Assembler::m1);
    __ vmv_s_x(v0, zr);
    __ vsetvli(zr, vl_max, Assembler::e32, Assembler::m8);
    __ vwredsumu_vs(v1, v24, v0);
    __ vwredsumu_vs(v2, v16, v0);
    __ vwredsumu_vs(v3, v8, v0);

    __ vsetivli(zr, 1, Assembler::e64, Assembler::m1);
    __ vmv_x_s(tmp1, v1);
    __ vmv_x_s(tmp2, v2);
    __ vmv_x_s(tmp3, v3);

    __ mul(tmp2, tmp2, vl_max);
    __ add(s2, s2, tmp1);
    __ add(s2, s2, tmp2);
    __ add(s1, s1, tmp3);
    __ remu(s1, s1, base_reg);
    __ remu(s2, s2, base_reg);
    __ bge(len, vl_max, L_chunk_loop);

    __ beqz(len, L_pack);
    __ li(t0, 16);
    __ blt(len, t0, L_tail_scalar);

    __ bind(L_tail_vector);
    __ vsetvli(tmp1, len, Assembler::e8, Assembler::m2);
    __ vle8_v(v4, buf);
    __ vsetvli(zr, tmp1, Assembler::e32, Assembler::m8);
    __ vzext_vf4(v24, v4);
    __ vid_v(v8);
    __ vrsub_vx(v8, v8, tmp1);
    __ vmul_vv(v8, v24, v8);

    __ vsetivli(zr, 1, Assembler::e64, Assembler::m1);
    __ vmv_s_x(v0, zr);
    __ vsetvli(zr, tmp1, Assembler::e32, Assembler::m8);
    __ vwredsumu_vs(v1, v8, v0);
    __ vwredsumu_vs(v2, v24, v0);

    __ vsetivli(zr, 1, Assembler::e64, Assembler::m1);
    __ vmv_x_s(tmp2, v1);
    __ vmv_x_s(tmp3, v2);

    __ mul(t0, tmp1, s1);
    __ add(s2, s2, t0);
    __ add(s2, s2, tmp2);
    __ add(s1, s1, tmp3);
    __ remu(s1, s1, base_reg);
    __ remu(s2, s2, base_reg);
    __ j(L_pack);

    __ bind(L_tail_scalar);
    __ bind(L_tail_scalar_loop);
    __ lbu(tmp1, Address(buf, 0));
    __ addi(buf, buf, 1);
    __ add(s1, s1, tmp1);
    __ add(s2, s2, s1);
    __ subi(len, len, 1);
    __ bgtz(len, L_tail_scalar_loop);
    __ remu(s1, s1, base_reg);
    __ remu(s2, s2, base_reg);

    __ bind(L_pack);
    __ slli(s2, s2, 16);
    __ orr(c_rarg0, s1, s2);

    __ bind(L_done);
    __ sext_w(c_rarg0, c_rarg0);
    __ leave();
    __ ret();

    return start;
  }

  address generate_base64_encodeBlock() {
    assert(UseBASE64Intrinsics, "need BASE64 intrinsics support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "base64_encodeBlock");
    address start = __ pc();

    const Register src       = c_rarg0;
    const Register len       = c_rarg1;
    const Register dst       = c_rarg2;
    const Register isURL     = c_rarg3;
    const Register vl        = c_rarg4;
    const Register reg_63    = c_rarg5;
    const Register reg_25    = c_rarg6;
    const Register reg_51    = c_rarg7;
    const Register reg_62    = t1;
    const Register reg_65    = t2;
    const Register reg_neg75 = t3;
    const Register reg_d62   = t4;
    const Register reg_d63   = t5;
    const Register triplets  = t6;

    Label L_done, L_url, L_const_done, L_loop;

    __ enter();
    __ sext_w(len, len);
    __ blez(len, L_done);
    __ li(t0, 3);
    __ divu(triplets, len, t0);
    __ beqz(triplets, L_done);

    __ li(reg_63, 63);
    __ li(reg_25, 25);
    __ li(reg_51, 51);
    __ li(reg_62, 62);
    __ li(reg_65, 65);
    __ li(reg_neg75, -75);

    __ andi(isURL, isURL, 0xff);
    __ bnez(isURL, L_url);
    __ li(reg_d62, -15);
    __ li(reg_d63, -12);
    __ j(L_const_done);

    __ bind(L_url);
    __ li(reg_d62, -13);
    __ li(reg_d63, 36);

    __ bind(L_const_done);
    __ bind(L_loop);
    __ vsetvli(vl, triplets, Assembler::e8, Assembler::m2);
    __ vlseg3e8_v(v8, src);

    __ vsrl_vi(v16, v8, 2);

    __ vand_vi(v2, v8, 0x03);
    __ vsll_vi(v2, v2, 4);
    __ vsrl_vi(v4, v10, 4);
    __ vor_vv(v18, v2, v4);

    __ vand_vi(v2, v10, 0x0f);
    __ vsll_vi(v2, v2, 2);
    __ vsrl_vi(v4, v12, 6);
    __ vor_vv(v20, v2, v4);

    __ vand_vx(v22, v12, reg_63);

    __ vsetvli(t0, zr, Assembler::e8, Assembler::m8);
    __ vmv_v_x(v24, reg_65);
    __ vmsgtu_vx(v0, v16, reg_25);
    __ vadd_vi(v24, v24, 6, Assembler::v0_t);
    __ vmsgtu_vx(v0, v16, reg_51);
    __ vadd_vx(v24, v24, reg_neg75, Assembler::v0_t);
    __ vmseq_vx(v0, v16, reg_62);
    __ vadd_vx(v24, v24, reg_d62, Assembler::v0_t);
    __ vmseq_vx(v0, v16, reg_63);
    __ vadd_vx(v24, v24, reg_d63, Assembler::v0_t);
    __ vadd_vv(v16, v16, v24);

    __ vsetvli(zr, vl, Assembler::e8, Assembler::m2);
    __ vsseg4e8_v(v16, dst);

    __ sub(triplets, triplets, vl);
    __ slli(t0, vl, 1);
    __ add(t0, t0, vl);
    __ add(src, src, t0);
    __ slli(t0, vl, 2);
    __ add(dst, dst, t0);
    __ bnez(triplets, L_loop);

    __ bind(L_done);
    __ leave();
    __ ret();

    return start;
  }

  address generate_base64_decodeBlock() {
    assert(UseBASE64Intrinsics, "need BASE64 intrinsics support");
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", "base64_decodeBlock");
    address start = __ pc();

    const Register src       = c_rarg0;
    const Register len       = c_rarg1;
    const Register dst       = c_rarg2;
    const Register isURL     = c_rarg3;
    const Register dst_rem   = c_rarg4; // dead once max_quads is computed; reused as vl
    const Register rem_quads = c_rarg3; // aliases isURL after L_const_done
    const Register vl        = c_rarg4;
    const Register vlmax_m1  = c_rarg5;
    const Register reg_neg65 = c_rarg6;
    const Register reg_25    = c_rarg7;
    const Register reg_97    = t1;
    const Register reg_neg71 = t2;
    const Register reg_48    = t3;
    const Register reg_c62   = t4;
    const Register reg_off62 = t5;
    const Register reg_c63   = t6;
    const Register dst_start = x9;
    const Register reg_off63 = x18;
    const Register quads     = len;

    Label L_done, L_trap, L_no_overlap, L_url, L_const_done,
          L_max_quads_ready, L_cap_ok, L_loop, L_no_prefill,
          L_found_invalid, L_check_overflow;

    __ enter();
    __ push_reg(RegSet::of(x9, x18), sp);
    __ mv(dst_start, dst);
    __ sext_w(len, len);
    __ blez(len, L_done);
    __ srai(quads, len, 2);
    __ blez(quads, L_done);

    // If dst overlaps (src, src + len) with dst > src, trap before writing so the
    // interpreter handles forward-overlapping self-decode element-by-element.
    __ bleu(dst, src, L_no_overlap);
    __ slli(t0, quads, 2);
    __ add(t0, src, t0);
    __ bgeu(dst, t0, L_no_overlap);
    __ j(L_trap);
    __ bind(L_no_overlap);

    __ li(reg_neg65, -65);
    __ li(reg_25, 25);
    __ li(reg_97, 97);
    __ li(reg_neg71, -71);
    __ li(reg_48, 48);

    __ andi(isURL, isURL, 0xff);
    __ bnez(isURL, L_url);
    __ li(reg_c62, '+');
    __ li(reg_off62, 19);
    __ li(reg_c63, '/');
    __ li(reg_off63, 16);
    __ j(L_const_done);

    __ bind(L_url);
    __ li(reg_c62, '-');
    __ li(reg_off62, 17);
    __ li(reg_c63, '_');
    __ li(reg_off63, -32);

    __ bind(L_const_done);
    // isURL (c_rarg3) is now dead and repurposed as rem_quads.
    // Compute max_quads = (dst_rem <= 0) ? 0 : dst_rem / 3 in t0.
    __ sext_w(dst_rem, dst_rem);
    __ mv(t0, zr);
    __ blez(dst_rem, L_max_quads_ready);
    __ li(t0, 3);
    __ divu(t0, dst_rem, t0);
    __ bind(L_max_quads_ready);
    // dst_rem (c_rarg4) is now dead and repurposed as vl.

    __ mv(rem_quads, zr);
    __ ble(quads, t0, L_cap_ok);
    __ sub(rem_quads, quads, t0);
    __ mv(quads, t0);
    __ beqz(quads, L_check_overflow);
    __ bind(L_cap_ok);

    __ vsetvli(vlmax_m1, zr, Assembler::e8, Assembler::m1);

    __ bind(L_loop);
    __ slli(t0, vlmax_m1, 1);
    __ bge(quads, t0, L_no_prefill);
    __ vsetvli(t0, zr, Assembler::e8, Assembler::m4);
    __ li(t0, 'A');
    __ vmv_v_x(v8, t0);
    __ bind(L_no_prefill);

    __ vsetvli(vl, quads, Assembler::e8, Assembler::m1, Assembler::mu, Assembler::tu);
    __ vlseg4e8_v(v8, src);

    __ vsetvli(t0, zr, Assembler::e8, Assembler::m4);
    __ vmv_v_x(v4, reg_neg65);

    __ vadd_vx(v12, v8, reg_neg65);
    __ vmsleu_vx(v1, v12, reg_25);

    __ vsub_vx(v12, v8, reg_97);
    __ vmsleu_vx(v0, v12, reg_25);
    __ vmor_mm(v1, v1, v0);
    __ vmerge_vxm(v4, v4, reg_neg71);

    __ vsub_vx(v12, v8, reg_48);
    __ vmsleu_vi(v0, v12, 9);
    __ vmor_mm(v1, v1, v0);
    __ vmerge_vim(v4, v4, 4);

    __ vmseq_vx(v0, v8, reg_c62);
    __ vmor_mm(v1, v1, v0);
    __ vmerge_vxm(v4, v4, reg_off62);

    __ vmseq_vx(v0, v8, reg_c63);
    __ vmor_mm(v1, v1, v0);
    __ vmerge_vxm(v4, v4, reg_off63);

    __ vmnand_mm(v1, v1, v1);
    __ vadd_vv(v8, v8, v4);
    __ vfirst_m(t0, v1);
    __ bgez(t0, L_found_invalid);

    __ vsetvli(zr, vl, Assembler::e8, Assembler::m1);
    __ vsll_vi(v24, v8, 2);
    __ vsrl_vi(v12, v9, 4);
    __ vor_vv(v24, v24, v12);

    __ vsll_vi(v25, v9, 4);
    __ vsrl_vi(v12, v10, 2);
    __ vor_vv(v25, v25, v12);

    __ vsll_vi(v26, v10, 6);
    __ vor_vv(v26, v26, v11);

    __ vsseg3e8_v(v24, dst);

    __ slli(t0, vl, 2);
    __ add(src, src, t0);
    __ slli(t0, vl, 1);
    __ add(t0, t0, vl);
    __ add(dst, dst, t0);
    __ sub(quads, quads, vl);
    __ bgtz(quads, L_loop);
    __ beqz(rem_quads, L_done);

    // All max_quads fit in dst and were valid, and rem_quads > 0 remain in src.
    // Check the next quad without writing dst: if it has a non-Base64 byte, return
    // dst - dst_start (>= 0) cleanly; if all 4 bytes are valid Base64, return -1
    // so C2 traps to the interpreter to throw ArrayIndexOutOfBoundsException.
    __ bind(L_check_overflow);
    __ vsetvli(t0, zr, Assembler::e8, Assembler::m4);
    __ li(t0, 'A');
    __ vmv_v_x(v8, t0);
    __ vsetivli(zr, 1, Assembler::e8, Assembler::m1, Assembler::mu, Assembler::tu);
    __ vlseg4e8_v(v8, src);

    __ vsetvli(t0, zr, Assembler::e8, Assembler::m4);
    __ vadd_vx(v12, v8, reg_neg65);
    __ vmsleu_vx(v1, v12, reg_25);

    __ vsub_vx(v12, v8, reg_97);
    __ vmsleu_vx(v0, v12, reg_25);
    __ vmor_mm(v1, v1, v0);

    __ vsub_vx(v12, v8, reg_48);
    __ vmsleu_vi(v0, v12, 9);
    __ vmor_mm(v1, v1, v0);

    __ vmseq_vx(v0, v8, reg_c62);
    __ vmor_mm(v1, v1, v0);

    __ vmseq_vx(v0, v8, reg_c63);
    __ vmor_mm(v1, v1, v0);

    __ vmnand_mm(v1, v1, v1);
    __ vfirst_m(t0, v1);
    __ bgez(t0, L_done);

    __ bind(L_trap);
    __ li(c_rarg0, -1);
    __ pop_reg(RegSet::of(x9, x18), sp);
    __ leave();
    __ ret();

    __ bind(L_found_invalid);
    __ vsetvli(t0, zr, Assembler::e8, Assembler::m4);
    __ vmv_v_i(v12, 0);
    __ vmand_mm(v0, v1, v1);
    __ vmerge_vim(v12, v12, 1);

    __ vsetvli(zr, vl, Assembler::e8, Assembler::m1);
    __ vor_vv(v12, v12, v13);
    __ vor_vv(v14, v14, v15);
    __ vor_vv(v12, v12, v14);
    __ vmsne_vi(v0, v12, 0);
    __ vfirst_m(vl, v0);
    __ blez(vl, L_done);

    __ vsetvli(zr, vl, Assembler::e8, Assembler::m1);
    __ vsll_vi(v24, v8, 2);
    __ vsrl_vi(v12, v9, 4);
    __ vor_vv(v24, v24, v12);

    __ vsll_vi(v25, v9, 4);
    __ vsrl_vi(v12, v10, 2);
    __ vor_vv(v25, v25, v12);

    __ vsll_vi(v26, v10, 6);
    __ vor_vv(v26, v26, v11);

    __ vsseg3e8_v(v24, dst);
    __ slli(t0, vl, 1);
    __ add(t0, t0, vl);
    __ add(dst, dst, t0);

    __ bind(L_done);
    __ sub(c_rarg0, dst, dst_start);
    __ sext_w(c_rarg0, c_rarg0);
    __ pop_reg(RegSet::of(x9, x18), sp);
    __ leave();
    __ ret();

    return start;
  }

  // -------------------------------------------------------------
  // Phase 1 (generate_initial) and Phase 2 (generate_all)
  // -------------------------------------------------------------
  void generate_initial() {
    StubRoutines::_forward_exception_entry = generate_forward_exception();
    StubRoutines::_call_stub_entry = generate_call_stub(StubRoutines::_call_stub_return_address);
    StubRoutines::_catch_exception_entry = generate_catch_exception();
    StubRoutines::_throw_StackOverflowError_entry =
      generate_throw_exception("StackOverflowError throw_exception",
                               CAST_FROM_FN_PTR(address, SharedRuntime::throw_StackOverflowError));

    if (UseCRC32Intrinsics) {
      StubRoutines::_crc_table_adr    = (address)StubRoutines::riscv::_crc_table;
      StubRoutines::_updateBytesCRC32 = generate_updateBytesCRC32();
    }

    generate_math_stubs();
  }

  void generate_all() {
    StubRoutines::_verify_oop_subroutine_entry = generate_verify_oop();
    StubRoutines::_throw_AbstractMethodError_entry =
      generate_throw_exception("AbstractMethodError throw_exception",
                               CAST_FROM_FN_PTR(address, SharedRuntime::throw_AbstractMethodError));
    StubRoutines::_throw_IncompatibleClassChangeError_entry =
      generate_throw_exception("IncompatibleClassChangeError throw_exception",
                               CAST_FROM_FN_PTR(address, SharedRuntime::throw_IncompatibleClassChangeError));
    StubRoutines::_throw_NullPointerException_at_call_entry =
      generate_throw_exception("NullPointerException at call throw_exception",
                               CAST_FROM_FN_PTR(address, SharedRuntime::throw_NullPointerException_at_call));

    generate_arraycopy_stubs();

#ifdef COMPILER2
    if (UseMulAddIntrinsic) {
      StubRoutines::_mulAdd = generate_mulAdd();
    }

    if (UseMultiplyToLenIntrinsic) {
      StubRoutines::_multiplyToLen = generate_multiplyToLen();
    }

    if (UseSquareToLenIntrinsic) {
      StubRoutines::_squareToLen = generate_squareToLen();
    }

    if (UseMontgomeryMultiplyIntrinsic) {
      StubCodeMark mark(this, "StubRoutines", "montgomeryMultiply");
      MontgomeryMultiplyGenerator g(_masm, /*squaring*/false);
      StubRoutines::_montgomeryMultiply = g.generate_multiply();
    }

    if (UseMontgomerySquareIntrinsic) {
      StubCodeMark mark(this, "StubRoutines", "montgomerySquare");
      MontgomeryMultiplyGenerator g(_masm, /*squaring*/true);
      StubRoutines::_montgomerySquare = g.generate_square();
    }
#endif // COMPILER2

    if (UseAESIntrinsics) {
      StubRoutines::_aescrypt_encryptBlock = generate_aescrypt_encryptBlock();
      StubRoutines::_aescrypt_decryptBlock = generate_aescrypt_decryptBlock();
      StubRoutines::_cipherBlockChaining_encryptAESCrypt = generate_cipherBlockChaining_encryptAESCrypt();
      StubRoutines::_cipherBlockChaining_decryptAESCrypt = generate_cipherBlockChaining_decryptAESCrypt();
    }

    if (UseGHASHIntrinsics) {
      StubRoutines::_ghash_processBlocks = generate_ghash_processBlocks();
    }

    if (UseSHA1Intrinsics) {
      StubRoutines::_sha1_implCompress   = generate_sha1_implCompress(false, "sha1_implCompress");
      StubRoutines::_sha1_implCompressMB = generate_sha1_implCompress(true,  "sha1_implCompressMB");
    }
    if (UseSHA256Intrinsics) {
      StubRoutines::_sha256_implCompress   = generate_sha256_implCompress(false, "sha256_implCompress");
      StubRoutines::_sha256_implCompressMB = generate_sha256_implCompress(true,  "sha256_implCompressMB");
    }
    if (UseSHA512Intrinsics) {
      StubRoutines::_sha512_implCompress   = generate_sha512_implCompress(false, "sha512_implCompress");
      StubRoutines::_sha512_implCompressMB = generate_sha512_implCompress(true,  "sha512_implCompressMB");
    }

    if (UseAdler32Intrinsics) {
      StubRoutines::_updateBytesAdler32 = generate_updateBytesAdler32();
    }

    if (UseBASE64Intrinsics) {
      StubRoutines::_base64_encodeBlock = generate_base64_encodeBlock();
      StubRoutines::_base64_decodeBlock = generate_base64_decodeBlock();
    }

    generate_compare_long_strings();

    generate_string_indexof_stubs();

    generate_safefetch("SafeFetch32", sizeof(int), &StubRoutines::_safefetch32_entry,
                                                   &StubRoutines::_safefetch32_fault_pc,
                                                   &StubRoutines::_safefetch32_continuation_pc);
    generate_safefetch("SafeFetchN", sizeof(intptr_t), &StubRoutines::_safefetchN_entry,
                                                       &StubRoutines::_safefetchN_fault_pc,
                                                       &StubRoutines::_safefetchN_continuation_pc);

    StubRoutines::riscv::set_completed();
  }

 public:
  StubGenerator(CodeBuffer* code, bool all) : StubCodeGenerator(code) {
    if (all) {
      generate_all();
    } else {
      generate_initial();
    }
  }
}; // end class declaration

void StubGenerator_generate(CodeBuffer* code, bool all) {
  StubGenerator g(code, all);
}
