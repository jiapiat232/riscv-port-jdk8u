/*
 * Copyright (c) 2026, Oracle and/or its affiliates. All rights reserved.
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
 */

#ifndef SHARE_VM_CODE_PERFJITDUMP_HPP
#define SHARE_VM_CODE_PERFJITDUMP_HPP

#include "memory/allocation.hpp"
#include "utilities/globalDefinitions.hpp"
#include "utilities/ostream.hpp"

class CodeBlob;
class nmethod;

// Native Linux perf jit-<pid>.dump writer supporting `perf record -k 1` +
// `perf inject --jit` + `perf annotate` (with RISC-V / AArch64 / x86_64
// machine code bytes and BCI-to-source-line debug records) without requiring
// external libperf-jvmti.so.
class PerfJitDump : AllStatic {
 private:
  static volatile jint _active;
  static int           _fd;
  static void*         _marker_addr;
  static size_t        _marker_size;
  static julong        _code_index;
  static char          _dump_path[JVM_MAXPATHLEN];

  static julong monotonic_ns();
  static bool write_all(const void* buf, size_t len);
  static void write_code_load_locked(const char* name, address code_begin, size_t code_size, uint32_t tid);
  static void write_debug_info_locked(nmethod* nm);
  static void dump_existing_code_blobs(outputStream* st);

 public:
  static bool is_active() { return _active != 0; }
  static const char* dump_path() { return _dump_path; }

  static void initialize_if_enabled();
  static bool start(const char* dir, outputStream* st);
  static void record_nmethod(nmethod* nm);
  static void record_code_blob(const char* name, address code_begin, size_t code_size);
  static void close();
};

#endif // SHARE_VM_CODE_PERFJITDUMP_HPP
