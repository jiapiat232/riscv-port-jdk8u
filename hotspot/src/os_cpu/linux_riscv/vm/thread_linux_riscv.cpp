/*
 * Copyright (c) 2003, 2010, Oracle and/or its affiliates. All rights reserved.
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
#include "code/codeCache.hpp"
#include "code/nmethod.hpp"
#include "runtime/frame.inline.hpp"
#include "runtime/thread.inline.hpp"
#include <ucontext.h>

#ifndef REG_RA
#define REG_RA 1
#endif

static inline bool is_riscv_ret_at(address pc) {
  if (pc == NULL || ((uintptr_t)pc & 0x1) != 0) {
    return false;
  }
  uint16_t low16 = *(uint16_t*)pc;
  if (low16 == 0x8082) { // c.jr ra
    return true;
  }
  if ((low16 & 0x3) == 0x3) {
    uint16_t high16 = *((uint16_t*)pc + 1);
    uint32_t insn32 = ((uint32_t)high16 << 16) | (uint32_t)low16;
    if (insn32 == 0x00008067) { // jalr zero, ra, 0
      return true;
    }
  }
  return false;
}

// For Forte Analyzer AsyncGetCallTrace profiling support - thread is
// currently interrupted by SIGPROF
bool JavaThread::pd_get_top_frame_for_signal_handler(frame* fr_addr,
  void* ucontext, bool isInJava) {

  assert(Thread::current() == this, "caller must be current thread");
  return pd_get_top_frame(fr_addr, ucontext, isInJava);
}

bool JavaThread::pd_get_top_frame_for_profiling(frame* fr_addr, void* ucontext, bool isInJava) {
  return pd_get_top_frame(fr_addr, ucontext, isInJava);
}

bool JavaThread::pd_get_top_frame(frame* fr_addr, void* ucontext, bool isInJava) {
  assert(this->is_Java_thread(), "must be JavaThread");
  JavaThread* jt = (JavaThread *)this;

  // If we have a last_Java_frame, then we should use it even if
  // isInJava == true.  It should be more reliable than ucontext info.
  if (jt->has_last_Java_frame() && jt->frame_anchor()->walkable()) {
    *fr_addr = jt->pd_last_frame();
    return true;
  }

  // At this point, we don't have a last_Java_frame, so
  // we try to glean some information out of the ucontext
  // if we were running Java code when SIGPROF came in.
  if (isInJava) {
    ucontext_t* uc = (ucontext_t*) ucontext;

    intptr_t* ret_fp;
    intptr_t* ret_sp;
    ExtendedPC addr = os::Linux::fetch_frame_from_ucontext(this, uc,
      &ret_sp, &ret_fp);
    if (addr.pc() == NULL || ret_sp == NULL ) {
      // ucontext wasn't useful
      return false;
    }

    frame ret_frame(ret_sp, ret_fp, addr.pc());
    if (!ret_frame.safe_for_sender(jt)) {
      bool recovered = false;
#ifdef COMPILER2
      // C2 uses fp as a general register; see if NULL fp helps
      frame ret_frame2(ret_sp, NULL, addr.pc());
      if (ret_frame2.safe_for_sender(jt)) {
        ret_frame = ret_frame2;
        recovered = true;
      }
#endif /* COMPILER2 */

      // On RISC-V, if async profiling interrupts a compiled nmethod at entry
      // (before `sp` is decremented) or at epilog `ret` (after `remove_frame`
      // has restored `sp = caller_sp`, `fp = caller_fp`, `ra = caller_pc`),
      // recover the caller frame directly via ucontext REG_RA (x1).
      if (!recovered && uc != NULL) {
        CodeBlob* cb = ret_frame.cb();
        nmethod* nm = (cb != NULL) ? cb->as_nmethod_or_null() : NULL;
        if (nm != NULL &&
            (addr.pc() == nm->entry_point() ||
             addr.pc() == nm->verified_entry_point() ||
             is_riscv_ret_at(addr.pc()))) {
          address ra_pc = (address)uc->uc_mcontext.__gregs[REG_RA];
          if (ra_pc != NULL) {
            frame ra_frame(ret_sp, ret_fp, ra_pc);
            if (ra_frame.safe_for_sender(jt)) {
              ret_frame = ra_frame;
              recovered = true;
            }
#ifdef COMPILER2
            else {
              frame ra_frame2(ret_sp, NULL, ra_pc);
              if (ra_frame2.safe_for_sender(jt)) {
                ret_frame = ra_frame2;
                recovered = true;
              }
            }
#endif /* COMPILER2 */
          }
        }
      }

      if (!recovered) {
        // nothing else to try if the frame isn't good
        return false;
      }
    }
    *fr_addr = ret_frame;
    return true;
  }

  // nothing else to try
  return false;
}

void JavaThread::cache_global_variables() { }
