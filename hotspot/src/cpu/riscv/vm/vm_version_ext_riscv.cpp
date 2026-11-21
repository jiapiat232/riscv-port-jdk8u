/*
 * Copyright (c) 2016, 2018, Oracle and/or its affiliates. All rights reserved.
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

#include "memory/allocation.hpp"
#include "memory/allocation.inline.hpp"
#include "runtime/globals.hpp"
#include "runtime/os.hpp"
#include "vm_version_ext_riscv.hpp"

#ifdef LINUX
#include <stdio.h>
#include <string.h>
#endif

// VM_Version_Ext statics
int VM_Version_Ext::_no_of_threads = 0;
int VM_Version_Ext::_no_of_cores = 0;
int VM_Version_Ext::_no_of_sockets = 0;
bool VM_Version_Ext::_initialized = false;
char VM_Version_Ext::_cpu_name[CPU_TYPE_DESC_BUF_SIZE] = {0};
char VM_Version_Ext::_cpu_desc[CPU_DETAILED_DESC_BUF_SIZE] = {0};

#ifdef LINUX
static void trim_trailing_whitespace(char* s) {
  size_t len = strlen(s);
  while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
    s[--len] = '\0';
  }
}

static bool read_sysfs_int(const char* path, int* out_val) {
  FILE* fp = fopen(path, "r");
  if (fp == NULL) {
    return false;
  }
  int val = -1;
  bool ok = (fscanf(fp, "%d", &val) == 1 && val >= 0);
  fclose(fp);
  if (ok) {
    *out_val = val;
  }
  return ok;
}
#endif

void VM_Version_Ext::initialize_cpu_information(void) {
  if (_initialized) {
    return;
  }

  _no_of_threads = os::processor_count();
  if (_no_of_threads <= 0) {
    _no_of_threads = 1;
  }
  _no_of_cores = _no_of_threads;
  _no_of_sockets = 1;

  char uarch[128] = {0};
  char mmu[64] = {0};
  char isa_line[256] = {0};
  char mvendorid[64] = {0};
  char marchid[64] = {0};
  char mimpid[64] = {0};

#ifdef LINUX
  // Query Linux sysfs topology for physical package (socket) and core counts
  const int max_tracked = 1024;
  int seen_packages[64];
  int num_packages = 0;
  int seen_pkg_cores[max_tracked];
  int num_cores = 0;
  int limit = _no_of_threads < max_tracked ? _no_of_threads : max_tracked;
  for (int cpu = 0; cpu < limit; cpu++) {
    char path[128];
    int pkg_id = -1;
    int core_id = -1;
    jio_snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", cpu);
    if (read_sysfs_int(path, &pkg_id)) {
      bool found_pkg = false;
      for (int i = 0; i < num_packages; i++) {
        if (seen_packages[i] == pkg_id) {
          found_pkg = true;
          break;
        }
      }
      if (!found_pkg && num_packages < (int)(sizeof(seen_packages) / sizeof(seen_packages[0]))) {
        seen_packages[num_packages++] = pkg_id;
      }
      jio_snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/topology/core_id", cpu);
      if (read_sysfs_int(path, &core_id)) {
        int key = ((pkg_id & 0xfff) << 16) | (core_id & 0xffff);
        bool found_core = false;
        for (int i = 0; i < num_cores; i++) {
          if (seen_pkg_cores[i] == key) {
            found_core = true;
            break;
          }
        }
        if (!found_core && num_cores < max_tracked) {
          seen_pkg_cores[num_cores++] = key;
        }
      }
    }
  }
  if (num_packages > 0) {
    _no_of_sockets = num_packages;
  }
  if (num_cores > 0) {
    _no_of_cores = num_cores;
  }

  // Parse /proc/cpuinfo for RISC-V uarch, mmu, isa, and hardware IDs
  FILE* cpuinfo = fopen("/proc/cpuinfo", "r");
  if (cpuinfo != NULL) {
    char line[512];
    while (fgets(line, sizeof(line), cpuinfo) != NULL) {
      char* colon = strchr(line, ':');
      if (colon == NULL) {
        continue;
      }
      *colon = '\0';
      char* key = line;
      trim_trailing_whitespace(key);
      char* val = colon + 1;
      while (*val == ' ' || *val == '\t') {
        val++;
      }
      trim_trailing_whitespace(val);
      if (*val == '\0') {
        continue;
      }
      if ((strcmp(key, "uarch") == 0 || strcmp(key, "model name") == 0) && uarch[0] == '\0') {
        jio_snprintf(uarch, sizeof(uarch), "%s", val);
      } else if (strcmp(key, "mmu") == 0 && mmu[0] == '\0') {
        jio_snprintf(mmu, sizeof(mmu), "%s", val);
      } else if (strcmp(key, "isa") == 0 && isa_line[0] == '\0') {
        jio_snprintf(isa_line, sizeof(isa_line), "%s", val);
      } else if (strcmp(key, "mvendorid") == 0 && mvendorid[0] == '\0') {
        jio_snprintf(mvendorid, sizeof(mvendorid), "%s", val);
      } else if (strcmp(key, "marchid") == 0 && marchid[0] == '\0') {
        jio_snprintf(marchid, sizeof(marchid), "%s", val);
      } else if (strcmp(key, "mimpid") == 0 && mimpid[0] == '\0') {
        jio_snprintf(mimpid, sizeof(mimpid), "%s", val);
      }
    }
    fclose(cpuinfo);
  }
#endif

  if (uarch[0] != '\0') {
    jio_snprintf(_cpu_name, CPU_TYPE_DESC_BUF_SIZE, "RISC-V (%s)", uarch);
  } else {
    jio_snprintf(_cpu_name, CPU_TYPE_DESC_BUF_SIZE, "RISC-V (RV64)");
  }

  const char* features = VM_Version::cpu_features();
  if (features == NULL || features[0] == '\0') {
    features = (isa_line[0] != '\0') ? isa_line : "rv64imafdc";
  }

  char rvv_info[64] = {0};
#ifdef COMPILER2
  if (UseRVV && MaxVectorSize > 0) {
    jio_snprintf(rvv_info, sizeof(rvv_info), ", RVV VLEN=%d-bit", (int)(MaxVectorSize * 8));
  }
#endif

  char extra_info[512] = {0};
  size_t pos = 0;
  if (uarch[0] != '\0') {
    pos += jio_snprintf(extra_info + pos, sizeof(extra_info) - pos, ", uarch=%s", uarch);
  }
  if (mmu[0] != '\0' && pos < sizeof(extra_info)) {
    pos += jio_snprintf(extra_info + pos, sizeof(extra_info) - pos, ", mmu=%s", mmu);
  }
  if (mvendorid[0] != '\0' && pos < sizeof(extra_info)) {
    pos += jio_snprintf(extra_info + pos, sizeof(extra_info) - pos, ", mvendorid=%s", mvendorid);
  }
  if (marchid[0] != '\0' && pos < sizeof(extra_info)) {
    pos += jio_snprintf(extra_info + pos, sizeof(extra_info) - pos, ", marchid=%s", marchid);
  }
  if (mimpid[0] != '\0' && pos < sizeof(extra_info)) {
    pos += jio_snprintf(extra_info + pos, sizeof(extra_info) - pos, ", mimpid=%s", mimpid);
  }

  jio_snprintf(_cpu_desc, CPU_DETAILED_DESC_BUF_SIZE,
               "RISC-V 64-bit (%d sockets, %d cores, %d harts) features=[%s]%s, unaligned=%s%s",
               _no_of_sockets, _no_of_cores, _no_of_threads,
               features, rvv_info,
               AvoidUnalignedAccesses ? "avoided" : "fast",
               extra_info);
  _initialized = true;
}

int VM_Version_Ext::number_of_threads(void) {
  initialize_cpu_information();
  return _no_of_threads;
}

int VM_Version_Ext::number_of_cores(void) {
  initialize_cpu_information();
  return _no_of_cores;
}

int VM_Version_Ext::number_of_sockets(void) {
  initialize_cpu_information();
  return _no_of_sockets;
}

const char* VM_Version_Ext::cpu_name(void) {
  initialize_cpu_information();
  char* tmp = NEW_C_HEAP_ARRAY_RETURN_NULL(char, CPU_TYPE_DESC_BUF_SIZE, mtTracing);
  if (NULL == tmp) {
    return NULL;
  }
  strncpy(tmp, _cpu_name, CPU_TYPE_DESC_BUF_SIZE);
  return tmp;
}

const char* VM_Version_Ext::cpu_description(void) {
  initialize_cpu_information();
  char* tmp = NEW_C_HEAP_ARRAY_RETURN_NULL(char, CPU_DETAILED_DESC_BUF_SIZE, mtTracing);
  if (NULL == tmp) {
    return NULL;
  }
  strncpy(tmp, _cpu_desc, CPU_DETAILED_DESC_BUF_SIZE);
  return tmp;
}
