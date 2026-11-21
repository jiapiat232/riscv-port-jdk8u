/*
 * Copyright (c) 2000, 2026, Oracle and/or its affiliates. All rights reserved.
 * Copyright (c) 2013, Red Hat Inc.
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

#ifndef CPU_RISCV_VM_GLOBALS_RISCV_HPP
#define CPU_RISCV_VM_GLOBALS_RISCV_HPP

#include "utilities/globalDefinitions.hpp"
#include "utilities/macros.hpp"

// Sets the default values for platform dependent flags used by the runtime system.
// (see globals.hpp)

define_pd_global(bool, ConvertSleepToYield,      true);
define_pd_global(bool, ShareVtableStubs,         true);
define_pd_global(bool, CountInterpCalls,         true);
define_pd_global(bool, NeedsDeoptSuspend,        false); // only register window machines need this

define_pd_global(bool, ImplicitNullChecks,       true);  // Generate code for implicit null checks
define_pd_global(bool, TrapBasedNullChecks,      false);
define_pd_global(bool, UncommonNullCast,         true);  // Uncommon-trap NULLs passed to check cast

define_pd_global(intx, CodeEntryAlignment,       64);
define_pd_global(intx, OptoLoopAlignment,        16);
define_pd_global(intx, InlineFrequencyCount,     100);

define_pd_global(intx, StackYellowPages,         2);
define_pd_global(intx, StackRedPages,            1);

// Java_java_net_SocketOutputStream_socketWrite0() uses a 64k buffer on the
// stack if compiled for unix and LP64. To pass stack overflow tests we need
// 20 shadow pages.
define_pd_global(intx, StackShadowPages,         20 DEBUG_ONLY(+5));

define_pd_global(intx, PreInflateSpin,           10);

define_pd_global(bool, RewriteBytecodes,         true);
define_pd_global(bool, RewriteFrequentPairs,     true);

define_pd_global(bool, UseMembar,                true);

define_pd_global(bool, PreserveFramePointer,     false);

// GC Ergo Flags
define_pd_global(uintx, CMSYoungGenPerWorker,    64*M);  // default max size of CMS young gen, per GC worker thread

define_pd_global(uintx, TypeProfileLevel,        111);

define_pd_global(intx, InlineSmallCode,          1000);

#define ARCH_FLAGS(develop, product, diagnostic, experimental, notproduct) \
  product(bool, NearCpool, true,                                           \
         "constant pool is close to instructions")                         \
  product(bool, UseBarriersForVolatile, false,                             \
          "Use memory barriers to implement volatile accesses")            \
  product(bool, UseRVC, false,                                             \
          "Use RVC instructions")                                          \
  product(bool, UseRVV, false,                                             \
          "Use RVV instructions")                                          \
  product(bool, UseZba, false,                                             \
          "Use Zba instructions")                                          \
  product(bool, UseZbb, false,                                             \
          "Use Zbb instructions")                                          \
  product(bool, UseZbs, false,                                             \
          "Use Zbs instructions")                                          \
  product(bool, UseZicond, false,                                          \
          "Use Zicond instructions")                                       \
  product(bool, UseZicboz, false,                                          \
          "Use Zicboz instructions")                                       \
  product(bool, UseZicbop, false,                                          \
          "Use Zicbop instructions")                                       \
  product(intx, CacheLineSize, 64,                                         \
          "Size of cache line in bytes")                                   \
  product(bool, UseZvbb, false,                                            \
          "Use Zvbb instructions")                                         \
  product(bool, UseZvbc, false,                                            \
          "Use Zvbc instructions")                                         \
  product(bool, UseZvkg, false,                                            \
          "Use Zvkg instructions")                                         \
  product(bool, UseZvkned, false,                                          \
          "Use Zvkned instructions")                                       \
  product(bool, UseConservativeFence, false,                               \
          "Extend i for r and o for w in the pred/succ flags of fence;"    \
          "Extend fence.i with fence.i + fence.")                          \
  product(bool, AvoidUnalignedAccesses, false,                             \
          "Avoid generating unaligned memory accesses")                    \
  product(bool, TraceTraps, false, "Trace all traps the signal handler")

#endif // CPU_RISCV_VM_GLOBALS_RISCV_HPP
