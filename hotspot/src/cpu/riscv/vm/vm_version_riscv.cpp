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
int VM_Version::_zicboz_block_size = 0;
const char* VM_Version::_features_str = "";

void VM_Version::determine_features() {
  _cpuFeatures = CPU_RV64I | CPU_RV64M | CPU_RV64A | CPU_RV64F | CPU_RV64D;

  os_aux_features();

  if (UseRVV)    _cpuFeatures |= CPU_RV64V;
  if (UseZba)    _cpuFeatures |= CPU_ZBA;
  if (UseZbb)    _cpuFeatures |= CPU_ZBB;
  if (UseZbs)    _cpuFeatures |= CPU_ZBS;
  if (UseZicond) _cpuFeatures |= CPU_ZICOND;

  if (!UseRVV) {
    if (UseZvbb) {
      if (!FLAG_IS_DEFAULT(UseZvbb)) warning("Zvbb instructions required UseRVV to be enabled");
      FLAG_SET_DEFAULT(UseZvbb, false);
    }
    if (UseZvbc) {
      if (!FLAG_IS_DEFAULT(UseZvbc)) warning("Zvbc instructions required UseRVV to be enabled");
      FLAG_SET_DEFAULT(UseZvbc, false);
    }
    if (UseZvkg) {
      if (!FLAG_IS_DEFAULT(UseZvkg)) warning("Zvkg instructions required UseRVV to be enabled");
      FLAG_SET_DEFAULT(UseZvkg, false);
    }
    if (UseZvkned) {
      if (!FLAG_IS_DEFAULT(UseZvkned)) warning("Zvkned instructions required UseRVV to be enabled");
      FLAG_SET_DEFAULT(UseZvkned, false);
    }
  }

  if (UseZvbb)   _cpuFeatures |= CPU_ZVBB;
  if (UseZvbc)   _cpuFeatures |= CPU_ZVBC;
  if (UseZvkg)   _cpuFeatures |= CPU_ZVKG;
  if (UseZvkned) _cpuFeatures |= CPU_ZVKNED;

  if (UseZicboz) {
    if (!supports_zicboz() || _zicboz_block_size < 16 || _zicboz_block_size > 2048 ||
        !is_power_of_2((size_t)_zicboz_block_size)) {
      if (!FLAG_IS_DEFAULT(UseZicboz)) {
        warning("Zicboz instructions are not available on this CPU");
      }
      FLAG_SET_DEFAULT(UseZicboz, false);
    } else if (CacheLineSize != _zicboz_block_size) {
      if (!FLAG_IS_DEFAULT(CacheLineSize)) {
        warning("CacheLineSize (%ld) does not match Zicboz block size (%d); disabling UseZicboz",
                (long)CacheLineSize, _zicboz_block_size);
      }
      FLAG_SET_DEFAULT(UseZicboz, false);
    }
  }

  if (CacheLineSize <= 0 || CacheLineSize > 2048 || !is_power_of_2((size_t)CacheLineSize)) {
    int fallback = (_zicboz_block_size >= 16 && _zicboz_block_size <= 2048 &&
                    is_power_of_2((size_t)_zicboz_block_size)) ? _zicboz_block_size : 64;
    warning("CacheLineSize (%ld) must be a power of 2 in [1, 2048]; resetting to %d",
            (long)CacheLineSize, fallback);
    FLAG_SET_DEFAULT(CacheLineSize, (intx)fallback);
  }

  static char buf[256];
  jio_snprintf(buf, sizeof(buf), "rv64imafd%s%s%s%s%s%s%s%s%s%s%s%s",
               (supports_rv64c() ? "c" : ""),
               (UseRVV    ? "v"       : ""),
               (UseZba    ? " zba"    : ""),
               (UseZbb    ? " zbb"    : ""),
               (UseZbs    ? " zbs"    : ""),
               (UseZicond ? " zicond" : ""),
               (UseZicboz ? " zicboz" : ""),
               (UseZicbop ? " zicbop" : ""),
               (UseZvbb   ? " zvbb"   : ""),
               (UseZvbc   ? " zvbc"   : ""),
               (UseZvkg   ? " zvkg"   : ""),
               (UseZvkned ? " zvkned" : ""));
  _features_str = buf;
}

void VM_Version::initialize() {
  _supports_cx8 = true;
  _supports_atomic_getset4 = true;
  _supports_atomic_getadd4 = true;
  _supports_atomic_getset8 = true;
  _supports_atomic_getadd8 = true;

  determine_features();

  if (_L1_data_cache_line_size == 0) {
    _L1_data_cache_line_size = (unsigned int)CacheLineSize;
  }

  if (UseZicbop) {
    if (FLAG_IS_DEFAULT(PrefetchScanIntervalInBytes)) {
      FLAG_SET_DEFAULT(PrefetchScanIntervalInBytes, 3 * CacheLineSize);
    }
    if (FLAG_IS_DEFAULT(PrefetchCopyIntervalInBytes)) {
      FLAG_SET_DEFAULT(PrefetchCopyIntervalInBytes, 3 * CacheLineSize);
    }
  }

  if (UseRVC && !supports_rv64c()) {
    if (!FLAG_IS_DEFAULT(UseRVC)) {
      warning("RVC instructions are not available on this CPU");
    }
    FLAG_SET_DEFAULT(UseRVC, false);
  }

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

  if (UseRVV) {
    if (FLAG_IS_DEFAULT(UseAdler32Intrinsics)) {
      FLAG_SET_DEFAULT(UseAdler32Intrinsics, true);
    }
    if (FLAG_IS_DEFAULT(UseBASE64Intrinsics)) {
      FLAG_SET_DEFAULT(UseBASE64Intrinsics, true);
    }
  } else {
    if (UseAdler32Intrinsics) {
      if (!FLAG_IS_DEFAULT(UseAdler32Intrinsics)) {
        warning("Adler32 intrinsics require UseRVV to be enabled. Intrinsics will be disabled.");
      }
      FLAG_SET_DEFAULT(UseAdler32Intrinsics, false);
    }
    if (UseBASE64Intrinsics) {
      if (!FLAG_IS_DEFAULT(UseBASE64Intrinsics)) {
        warning("BASE64 intrinsics require UseRVV to be enabled. Intrinsics will be disabled.");
      }
      FLAG_SET_DEFAULT(UseBASE64Intrinsics, false);
    }
  }

  if (UseRVV && UseZvkned && UseZvbb) {
    if (FLAG_IS_DEFAULT(UseAES)) {
      FLAG_SET_DEFAULT(UseAES, true);
    }
    if (UseAES) {
      if (FLAG_IS_DEFAULT(UseAESIntrinsics)) {
        FLAG_SET_DEFAULT(UseAESIntrinsics, true);
      }
    } else if (UseAESIntrinsics) {
      if (!FLAG_IS_DEFAULT(UseAESIntrinsics)) {
        warning("AES intrinsics require UseAES flag to be enabled. Intrinsics will be disabled.");
      }
      FLAG_SET_DEFAULT(UseAESIntrinsics, false);
    }
  } else {
    if (UseAES) {
      if (!FLAG_IS_DEFAULT(UseAES)) {
        warning("AES instructions are not available on this CPU");
      }
      FLAG_SET_DEFAULT(UseAES, false);
    }
    if (UseAESIntrinsics) {
      if (!FLAG_IS_DEFAULT(UseAESIntrinsics)) {
        warning("AES intrinsics are not available on this CPU");
      }
      FLAG_SET_DEFAULT(UseAESIntrinsics, false);
    }
  }

  if (UseRVV && UseZvkg && UseZvbb) {
    if (FLAG_IS_DEFAULT(UseGHASHIntrinsics)) {
      FLAG_SET_DEFAULT(UseGHASHIntrinsics, true);
    }
  } else if (UseGHASHIntrinsics) {
    if (!FLAG_IS_DEFAULT(UseGHASHIntrinsics)) {
      warning("GHASH intrinsics are not available on this CPU");
    }
    FLAG_SET_DEFAULT(UseGHASHIntrinsics, false);
  }
  if (FLAG_IS_DEFAULT(UseSHA)) {
    FLAG_SET_DEFAULT(UseSHA, true);
  }
  if (UseSHA) {
    if (FLAG_IS_DEFAULT(UseSHA1Intrinsics)) {
      FLAG_SET_DEFAULT(UseSHA1Intrinsics, true);
    }
    if (FLAG_IS_DEFAULT(UseSHA256Intrinsics)) {
      FLAG_SET_DEFAULT(UseSHA256Intrinsics, true);
    }
    if (FLAG_IS_DEFAULT(UseSHA512Intrinsics)) {
      FLAG_SET_DEFAULT(UseSHA512Intrinsics, true);
    }
    if (!(UseSHA1Intrinsics || UseSHA256Intrinsics || UseSHA512Intrinsics)) {
      FLAG_SET_DEFAULT(UseSHA, false);
    }
  } else {
    if (UseSHA1Intrinsics) {
      FLAG_SET_DEFAULT(UseSHA1Intrinsics, false);
    }
    if (UseSHA256Intrinsics) {
      FLAG_SET_DEFAULT(UseSHA256Intrinsics, false);
    }
    if (UseSHA512Intrinsics) {
      FLAG_SET_DEFAULT(UseSHA512Intrinsics, false);
    }
  }

#ifdef COMPILER2
  if (UseZicond) {
    if (FLAG_IS_DEFAULT(ConditionalMoveLimit)) {
      FLAG_SET_DEFAULT(ConditionalMoveLimit, 3);
    }
  } else if (ConditionalMoveLimit > 0) {
    FLAG_SET_DEFAULT(ConditionalMoveLimit, 0);
  }
  int dcache_line = (int)CacheLineSize;
  if (FLAG_IS_DEFAULT(AllocatePrefetchStyle)) {
    FLAG_SET_DEFAULT(AllocatePrefetchStyle, UseZicbop ? 1 : 0);
  }
  if (FLAG_IS_DEFAULT(AllocatePrefetchDistance)) {
    FLAG_SET_DEFAULT(AllocatePrefetchDistance, MIN2(512, 3 * dcache_line));
  }
  if (FLAG_IS_DEFAULT(AllocatePrefetchStepSize)) {
    FLAG_SET_DEFAULT(AllocatePrefetchStepSize, dcache_line);
  }
  if (AllocatePrefetchStepSize <= 0 || (AllocatePrefetchStepSize & 7)) {
    warning("AllocatePrefetchStepSize must be positive multiple of 8");
    AllocatePrefetchStepSize = MAX2(8, (int)(AllocatePrefetchStepSize & ~7));
  }
  if (AllocatePrefetchDistance != -1 && (AllocatePrefetchDistance & 7)) {
    warning("AllocatePrefetchDistance must be multiple of 8");
    AllocatePrefetchDistance &= ~7;
  }
  if (UseRVV) {
    if (FLAG_IS_DEFAULT(MaxVectorSize)) {
      MaxVectorSize = 16;
    } else if (MaxVectorSize < 0) {
      warning("MaxVectorSize must be at least 0 on this platform");
      FLAG_SET_DEFAULT(MaxVectorSize, 16);
    } else if (MaxVectorSize > 16) {
      warning("MaxVectorSize must be at most 16 on this platform");
      FLAG_SET_DEFAULT(MaxVectorSize, 16);
    } else if (MaxVectorSize > 0 && (!is_power_of_2(MaxVectorSize) || MaxVectorSize < 8)) {
      FLAG_SET_DEFAULT(MaxVectorSize, 0);
    }
  } else {
    if (FLAG_IS_DEFAULT(MaxVectorSize)) {
      FLAG_SET_DEFAULT(MaxVectorSize, 0);
    } else if (MaxVectorSize > 0) {
      warning("Disabling vectorization (UseRVV is disabled)");
      FLAG_SET_DEFAULT(MaxVectorSize, 0);
    }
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
