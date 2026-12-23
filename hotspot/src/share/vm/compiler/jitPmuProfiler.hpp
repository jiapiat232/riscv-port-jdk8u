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

#ifndef SHARE_VM_COMPILER_JITPMUPROFILER_HPP
#define SHARE_VM_COMPILER_JITPMUPROFILER_HPP

#include "memory/allocation.hpp"
#include "utilities/globalDefinitions.hpp"
#include "utilities/ostream.hpp"
#include "utilities/sizes.hpp"

class JavaThread;
class Method;
class JitPmuThreadState;

enum JitPmuBackendKind {
  JIT_PMU_BACKEND_NONE       = 0,
  JIT_PMU_BACKEND_PERF_RDPMC = 1, // perf_event_open + mmap cap_user_rdpmc (userspace hpmcounter CSR)
  JIT_PMU_BACKEND_PERF_GROUP = 2, // perf_event_open + PERF_FORMAT_GROUP ioctl/read
  JIT_PMU_BACKEND_RISCV_CSR  = 3, // inline RISC-V Zicntr rdcycle + rdinstret CSRs
  JIT_PMU_BACKEND_CPU_CLOCK  = 4  // CLOCK_THREAD_CPUTIME_ID fallback
};

enum JitPmuCounterIndex {
  JIT_PMU_COUNTER_CYCLES        = 0,
  JIT_PMU_COUNTER_INSTRUCTIONS  = 1,
  JIT_PMU_COUNTER_CACHE_MISSES  = 2,
  JIT_PMU_COUNTER_BRANCH_MISSES = 3,
  JIT_PMU_NUM_COUNTERS          = 4
};

enum JitPmuCounterMask {
  JIT_PMU_MASK_NONE          = 0,
  JIT_PMU_MASK_CYCLES        = 1u << JIT_PMU_COUNTER_CYCLES,
  JIT_PMU_MASK_INSTRUCTIONS  = 1u << JIT_PMU_COUNTER_INSTRUCTIONS,
  JIT_PMU_MASK_CACHE_MISSES  = 1u << JIT_PMU_COUNTER_CACHE_MISSES,
  JIT_PMU_MASK_BRANCH_MISSES = 1u << JIT_PMU_COUNTER_BRANCH_MISSES
};

class JitMethodPmuCounters : public CHeapObj<mtCompiler> {
 public:
  volatile julong        _total_invocations;
  volatile julong        _total_cycles;
  volatile julong        _total_instructions;
  volatile julong        _total_cache_misses;
  volatile julong        _total_branch_misses;
  volatile julong        _max_spike_cycles;

  volatile julong        _win_invocations;
  volatile julong        _win_cycles;
  volatile julong        _win_instructions;
  volatile julong        _win_cache_misses;
  volatile julong        _win_branch_misses;

  Method* volatile       _method;
  int                    _compile_id;
  bool                   _extended_mode;
  volatile int           _backend_kind;
  volatile uint32_t      _available_mask;
  char                   _method_name[256];
  JitMethodPmuCounters*  _next;

  JitMethodPmuCounters(Method* method, int compile_id, bool extended_mode, int default_backend);

  void reset();
  bool extended_mode() const { return _extended_mode; }
  int  compile_id()    const { return _compile_id; }

  static ByteSize total_invocations_offset()  { return byte_offset_of(JitMethodPmuCounters, _total_invocations); }
  static ByteSize total_cycles_offset()       { return byte_offset_of(JitMethodPmuCounters, _total_cycles); }
  static ByteSize total_instructions_offset() { return byte_offset_of(JitMethodPmuCounters, _total_instructions); }
  static ByteSize max_spike_cycles_offset()   { return byte_offset_of(JitMethodPmuCounters, _max_spike_cycles); }
  static ByteSize win_invocations_offset()    { return byte_offset_of(JitMethodPmuCounters, _win_invocations); }
  static ByteSize win_cycles_offset()         { return byte_offset_of(JitMethodPmuCounters, _win_cycles); }
  static ByteSize win_instructions_offset()   { return byte_offset_of(JitMethodPmuCounters, _win_instructions); }
};

class JitPmuProfiler : AllStatic {
 private:
  struct TargetRule : public CHeapObj<mtCompiler> {
    char        _pattern[256];
    bool        _extended;
    TargetRule* _next;
    TargetRule(const char* pattern, bool extended);
  };

  static volatile jint          _has_targets;
  static bool                   _csr_available;
  static TargetRule*            _rules;
  static JitMethodPmuCounters*  _counters_head;

  static int  recompile_matching_methods(const char* pattern, outputStream* st);

 public:
  static void initialize();
  static bool csr_available()   { return _csr_available; }
  static bool has_any_targets() { return _has_targets != 0; }
  static bool pattern_matches(const char* pattern, const char* full_name, const char* short_name);

  static const char* backend_name(int kind);
  static uint32_t    default_available_mask(int backend_kind);
  static uintx       sample_mask();
  static julong      spike_threshold();

  static bool decode_perf_group_compact(const uint64_t* buf,
                                        size_t nbytes,
                                        const int* slot_map,
                                        int slot_count,
                                        julong out_vals[JIT_PMU_NUM_COUNTERS],
                                        uint32_t* out_valid_mask = NULL);
  static bool decode_perf_group_with_ids(const uint64_t* buf,
                                         size_t nbytes,
                                         const uint64_t event_ids[JIT_PMU_NUM_COUNTERS],
                                         uint32_t expected_mask,
                                         julong out_vals[JIT_PMU_NUM_COUNTERS],
                                         uint32_t* out_valid_mask = NULL);
  static void print_counter_row(outputStream* st, const JitMethodPmuCounters* c);

#ifndef PRODUCT
  static void test_perf_group_decode();
#endif

  static bool should_profile(Method* method, bool* out_extended = NULL);
  static JitMethodPmuCounters* get_or_create_counters(Method* method, int compile_id, bool extended);
  static void notify_nmethod_unloaded(Method* method, int compile_id);

  // Dynamic jcmd operations
  static void add_target(const char* pattern, bool extended, outputStream* st, TRAPS);
  static void remove_target(const char* pattern, outputStream* st, TRAPS);
  static void clear_targets(outputStream* st, TRAPS);
  static void reset_all_counters(outputStream* st);
  static void print_status(outputStream* st);

  // Per-thread state cleanup
  static void destroy_thread_state(JitPmuThreadState* state);

  // Runtime leaf helpers invoked from C2 generated code
  static void on_enter_ext_C(JavaThread* thread, intptr_t frame_sp, JitMethodPmuCounters* counters);
  static void on_exit_slow_C(JavaThread* thread, JitMethodPmuCounters* counters, julong delta_cycles, julong delta_instret);
};

#endif // SHARE_VM_COMPILER_JITPMUPROFILER_HPP
