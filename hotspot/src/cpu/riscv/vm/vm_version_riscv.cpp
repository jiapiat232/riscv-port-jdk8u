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
#include "runtime/os.hpp"
#include "vm_version_riscv.hpp"

int VM_Version::_cpuFeatures = 0;
const char* VM_Version::_features_str = "";

void VM_Version::determine_features() {
  _cpuFeatures = CPU_RV64I | CPU_RV64M | CPU_RV64A | CPU_RV64F | CPU_RV64D | CPU_RV64C;

  os_aux_features();

  if (UseZba)    _cpuFeatures |= CPU_ZBA;
  if (UseZbb)    _cpuFeatures |= CPU_ZBB;
  if (UseZbs)    _cpuFeatures |= CPU_ZBS;
  if (UseZicond) _cpuFeatures |= CPU_ZICOND;

  static char buf[256];
  jio_snprintf(buf, sizeof(buf), "rv64imafdc%s%s%s%s",
               (UseZba    ? " zba"    : ""),
               (UseZbb    ? " zbb"    : ""),
               (UseZbs    ? " zbs"    : ""),
               (UseZicond ? " zicond" : ""));
  _features_str = buf;
}

void VM_Version::initialize() {
  _supports_cx8 = true;
  _supports_atomic_getset4 = true;
  _supports_atomic_getadd4 = true;
  _supports_atomic_getset8 = true;
  _supports_atomic_getadd8 = true;

  determine_features();

  if (UseZbb) {
    if (FLAG_IS_DEFAULT(UsePopCountInstruction)) {
      FLAG_SET_DEFAULT(UsePopCountInstruction, true);
    }
  } else if (UsePopCountInstruction) {
    warning("PopCount instruction is not supported on this CPU");
    FLAG_SET_DEFAULT(UsePopCountInstruction, false);
  }

  if (FLAG_IS_DEFAULT(UseSSE42Intrinsics)) {
    FLAG_SET_DEFAULT(UseSSE42Intrinsics, true);
  }

  if (FLAG_IS_DEFAULT(UseCRC32Intrinsics)) {
    FLAG_SET_DEFAULT(UseCRC32Intrinsics, true);
  }

  if (UseAES) {
    FLAG_SET_DEFAULT(UseAES, false);
  }
  if (UseAESIntrinsics) {
    FLAG_SET_DEFAULT(UseAESIntrinsics, false);
  }
  if (UseGHASHIntrinsics) {
    FLAG_SET_DEFAULT(UseGHASHIntrinsics, false);
  }
  if (UseSHA) {
    FLAG_SET_DEFAULT(UseSHA, false);
  }
  if (UseSHA1Intrinsics) {
    FLAG_SET_DEFAULT(UseSHA1Intrinsics, false);
  }
  if (UseSHA256Intrinsics) {
    FLAG_SET_DEFAULT(UseSHA256Intrinsics, false);
  }
  if (UseSHA512Intrinsics) {
    FLAG_SET_DEFAULT(UseSHA512Intrinsics, false);
  }

#ifdef COMPILER2
  if (UseZicond) {
    if (FLAG_IS_DEFAULT(ConditionalMoveLimit)) {
      FLAG_SET_DEFAULT(ConditionalMoveLimit, 3);
    }
  } else if (ConditionalMoveLimit > 0) {
    FLAG_SET_DEFAULT(ConditionalMoveLimit, 0);
  }
  if (FLAG_IS_DEFAULT(AllocatePrefetchStyle)) {
    FLAG_SET_DEFAULT(AllocatePrefetchStyle, 0);
  }
  if (FLAG_IS_DEFAULT(MaxVectorSize)) {
    FLAG_SET_DEFAULT(MaxVectorSize, 0);
  }
  if (FLAG_IS_DEFAULT(UseMulAddIntrinsic)) {
    FLAG_SET_DEFAULT(UseMulAddIntrinsic, true);
  }
  if (FLAG_IS_DEFAULT(UseMultiplyToLenIntrinsic)) {
    FLAG_SET_DEFAULT(UseMultiplyToLenIntrinsic, true);
  }
  if (FLAG_IS_DEFAULT(UseSquareToLenIntrinsic)) {
    FLAG_SET_DEFAULT(UseSquareToLenIntrinsic, true);
  }
  if (FLAG_IS_DEFAULT(UseMontgomeryMultiplyIntrinsic)) {
    FLAG_SET_DEFAULT(UseMontgomeryMultiplyIntrinsic, true);
  }
  if (FLAG_IS_DEFAULT(UseMontgomerySquareIntrinsic)) {
    FLAG_SET_DEFAULT(UseMontgomerySquareIntrinsic, true);
  }
#endif // COMPILER2

  _initialized = true;
}
