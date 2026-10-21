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
  // Zero Longs Stub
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
  // Disjoint Array Copy
  // -------------------------------------------------------------
  address generate_disjoint_copy(size_t elem_size, bool is_oop, address* entry, const char* name,
                                 bool dest_uninitialized = false) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();
    if (entry != NULL) *entry = __ pc();

    Label done;
    __ beqz(c_rarg2, done);

    Register s   = c_rarg0;
    Register d   = c_rarg1;
    Register cnt = c_rarg2;
    Register tmp = t0;

    if (is_oop) {
      gen_write_ref_array_pre_barrier(d, cnt, dest_uninitialized, RegSet::of(s, d, cnt));
      __ push_reg(RegSet::of(d, cnt), sp);
    }

    Label loop;
    __ bind(loop);
    switch (elem_size) {
      case 1:
        __ lb(tmp, Address(s, 0));
        __ sb(tmp, Address(d, 0));
        break;
      case 2:
        __ lh(tmp, Address(s, 0));
        __ sh(tmp, Address(d, 0));
        break;
      case 4:
        __ lw(tmp, Address(s, 0));
        __ sw(tmp, Address(d, 0));
        break;
      case 8:
        __ ld(tmp, Address(s, 0));
        __ sd(tmp, Address(d, 0));
        break;
    }
    __ addi(s, s, elem_size);
    __ addi(d, d, elem_size);
    __ addi(cnt, cnt, -1);
    __ bgtz(cnt, loop);

    if (is_oop) {
      __ pop_reg(RegSet::of(d, cnt), sp);
      gen_write_ref_array_post_barrier(d, cnt, t0, RegSet());
    }

    __ bind(done);
    __ mv(a0, zr);
    __ leave();
    __ ret();
    return start;
  }

  // -------------------------------------------------------------
  // Conjoint Array Copy
  // -------------------------------------------------------------
  address generate_conjoint_copy(size_t elem_size, bool is_oop, address nooverlap_target,
                                 address* entry, const char* name,
                                 bool dest_uninitialized = false) {
    __ align(CodeEntryAlignment);
    StubCodeMark mark(this, "StubRoutines", name);
    address start = __ pc();
    __ enter();
    if (entry != NULL) *entry = __ pc();

    Label done, copy_done;
    __ beqz(c_rarg2, done);

    Register s   = c_rarg0;
    Register d   = c_rarg1;
    Register cnt = c_rarg2;
    Register tmp = t0;

    if (is_oop) {
      gen_write_ref_array_pre_barrier(d, cnt, dest_uninitialized, RegSet::of(s, d, cnt));
      __ push_reg(RegSet::of(d, cnt), sp);
    }

    Label copy_backwards;
    __ bltu(s, d, copy_backwards);

    // Forward copy loop
    Label loop_fwd;
    __ bind(loop_fwd);
    switch (elem_size) {
      case 1:
        __ lb(tmp, Address(s, 0));
        __ sb(tmp, Address(d, 0));
        break;
      case 2:
        __ lh(tmp, Address(s, 0));
        __ sh(tmp, Address(d, 0));
        break;
      case 4:
        __ lw(tmp, Address(s, 0));
        __ sw(tmp, Address(d, 0));
        break;
      case 8:
        __ ld(tmp, Address(s, 0));
        __ sd(tmp, Address(d, 0));
        break;
    }
    __ addi(s, s, elem_size);
    __ addi(d, d, elem_size);
    __ addi(cnt, cnt, -1);
    __ bgtz(cnt, loop_fwd);
    __ j(copy_done);

    // Backward copy loop
    __ bind(copy_backwards);
    Register s_end = t1;
    Register d_end = t2;
    switch (elem_size) {
      case 1: __ mv(tmp, cnt); break;
      case 2: __ slli(tmp, cnt, 1); break;
      case 4: __ slli(tmp, cnt, 2); break;
      case 8: __ slli(tmp, cnt, 3); break;
    }
    __ add(s_end, s, tmp);
    __ add(d_end, d, tmp);

    Label loop_bwd;
    __ bind(loop_bwd);
    __ addi(s_end, s_end, -elem_size);
    __ addi(d_end, d_end, -elem_size);
    switch (elem_size) {
      case 1:
        __ lb(tmp, Address(s_end, 0));
        __ sb(tmp, Address(d_end, 0));
        break;
      case 2:
        __ lh(tmp, Address(s_end, 0));
        __ sh(tmp, Address(d_end, 0));
        break;
      case 4:
        __ lw(tmp, Address(s_end, 0));
        __ sw(tmp, Address(d_end, 0));
        break;
      case 8:
        __ ld(tmp, Address(s_end, 0));
        __ sd(tmp, Address(d_end, 0));
        break;
    }
    __ addi(cnt, cnt, -1);
    __ bgtz(cnt, loop_bwd);

    __ bind(copy_done);
    if (is_oop) {
      __ pop_reg(RegSet::of(d, cnt), sp);
      gen_write_ref_array_post_barrier(d, cnt, t0, RegSet());
    }

    __ bind(done);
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

    StubRoutines::riscv::_zero_longs = generate_zero_longs();

    // jbyte
    StubRoutines::_jbyte_disjoint_arraycopy         = generate_disjoint_copy(sizeof(jbyte), false, &entry, "jbyte_disjoint_arraycopy");
    StubRoutines::_jbyte_arraycopy                  = generate_conjoint_copy(sizeof(jbyte), false, entry, &entry_jbyte_arraycopy, "jbyte_arraycopy");
    StubRoutines::_arrayof_jbyte_disjoint_arraycopy = generate_disjoint_copy(sizeof(jbyte), false, &entry, "arrayof_jbyte_disjoint_arraycopy");
    StubRoutines::_arrayof_jbyte_arraycopy          = generate_conjoint_copy(sizeof(jbyte), false, entry, NULL, "arrayof_jbyte_arraycopy");

    // jshort
    StubRoutines::_jshort_disjoint_arraycopy         = generate_disjoint_copy(sizeof(jshort), false, &entry, "jshort_disjoint_arraycopy");
    StubRoutines::_jshort_arraycopy                  = generate_conjoint_copy(sizeof(jshort), false, entry, &entry_jshort_arraycopy, "jshort_arraycopy");
    StubRoutines::_arrayof_jshort_disjoint_arraycopy = generate_disjoint_copy(sizeof(jshort), false, &entry, "arrayof_jshort_disjoint_arraycopy");
    StubRoutines::_arrayof_jshort_arraycopy          = generate_conjoint_copy(sizeof(jshort), false, entry, NULL, "arrayof_jshort_arraycopy");

    // jint
    StubRoutines::_jint_disjoint_arraycopy         = generate_disjoint_copy(sizeof(jint), false, &entry, "jint_disjoint_arraycopy");
    StubRoutines::_jint_arraycopy                  = generate_conjoint_copy(sizeof(jint), false, entry, &entry_jint_arraycopy, "jint_arraycopy");
    StubRoutines::_arrayof_jint_disjoint_arraycopy = generate_disjoint_copy(sizeof(jint), false, &entry, "arrayof_jint_disjoint_arraycopy");
    StubRoutines::_arrayof_jint_arraycopy          = generate_conjoint_copy(sizeof(jint), false, entry, NULL, "arrayof_jint_arraycopy");

    // jlong
    StubRoutines::_jlong_disjoint_arraycopy         = generate_disjoint_copy(sizeof(jlong), false, &entry, "jlong_disjoint_arraycopy");
    StubRoutines::_jlong_arraycopy                  = generate_conjoint_copy(sizeof(jlong), false, entry, &entry_jlong_arraycopy, "jlong_arraycopy");
    StubRoutines::_arrayof_jlong_disjoint_arraycopy = generate_disjoint_copy(sizeof(jlong), false, &entry, "arrayof_jlong_disjoint_arraycopy");
    StubRoutines::_arrayof_jlong_arraycopy          = generate_conjoint_copy(sizeof(jlong), false, entry, NULL, "arrayof_jlong_arraycopy");

    // oop
    size_t oop_size = UseCompressedOops ? sizeof(narrowOop) : sizeof(oop);
    StubRoutines::_oop_disjoint_arraycopy         = generate_disjoint_copy(oop_size, true, &entry, "oop_disjoint_arraycopy", /*dest_uninitialized*/false);
    StubRoutines::_oop_arraycopy                  = generate_conjoint_copy(oop_size, true, entry, &entry_oop_arraycopy, "oop_arraycopy", /*dest_uninitialized*/false);
    StubRoutines::_arrayof_oop_disjoint_arraycopy = StubRoutines::_oop_disjoint_arraycopy;
    StubRoutines::_arrayof_oop_arraycopy          = StubRoutines::_oop_arraycopy;

    StubRoutines::_oop_disjoint_arraycopy_uninit         = generate_disjoint_copy(oop_size, true, &entry, "oop_disjoint_arraycopy_uninit", /*dest_uninitialized*/true);
    StubRoutines::_oop_arraycopy_uninit                  = generate_conjoint_copy(oop_size, true, entry, NULL, "oop_arraycopy_uninit", /*dest_uninitialized*/true);
    StubRoutines::_arrayof_oop_disjoint_arraycopy_uninit = StubRoutines::_oop_disjoint_arraycopy_uninit;
    StubRoutines::_arrayof_oop_arraycopy_uninit          = StubRoutines::_oop_arraycopy_uninit;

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
  // Phase 1 (generate_initial) and Phase 2 (generate_all)
  // -------------------------------------------------------------
  void generate_initial() {
    StubRoutines::_forward_exception_entry = generate_forward_exception();
    StubRoutines::_call_stub_entry = generate_call_stub(StubRoutines::_call_stub_return_address);
    StubRoutines::_catch_exception_entry = generate_catch_exception();
    StubRoutines::_throw_StackOverflowError_entry =
      generate_throw_exception("StackOverflowError throw_exception",
                               CAST_FROM_FN_PTR(address, SharedRuntime::throw_StackOverflowError));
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

    generate_safefetch("SafeFetch32", sizeof(int), &StubRoutines::_safefetch32_entry,
                                                   &StubRoutines::_safefetch32_fault_pc,
                                                   &StubRoutines::_safefetch32_continuation_pc);
    generate_safefetch("SafeFetchN", sizeof(intptr_t), &StubRoutines::_safefetchN_entry,
                                                       &StubRoutines::_safefetchN_fault_pc,
                                                       &StubRoutines::_safefetchN_continuation_pc);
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
