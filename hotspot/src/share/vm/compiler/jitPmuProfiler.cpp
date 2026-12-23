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

#include "precompiled.hpp"
#include "classfile/classLoaderData.hpp"
#include "classfile/systemDictionary.hpp"
#include "code/codeCache.hpp"
#include "code/nmethod.hpp"
#include "compiler/compileBroker.hpp"
#include "compiler/compilerOracle.hpp"
#include "compiler/jitPmuProfiler.hpp"
#include "jfr/jfrEvents.hpp"
#include "memory/oopFactory.hpp"
#include "memory/resourceArea.hpp"
#include "oops/instanceKlass.hpp"
#include "oops/method.hpp"
#include "runtime/atomic.inline.hpp"
#include "runtime/interfaceSupport.hpp"
#include "runtime/mutexLocker.hpp"
#include "runtime/orderAccess.inline.hpp"
#include "runtime/os.hpp"
#include "runtime/thread.inline.hpp"

#ifdef LINUX
#include <errno.h>
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#endif

volatile jint                 JitPmuProfiler::_has_targets   = 0;
bool                          JitPmuProfiler::_csr_available = false;
JitPmuProfiler::TargetRule*   JitPmuProfiler::_rules         = NULL;
JitMethodPmuCounters*         JitPmuProfiler::_counters_head = NULL;

class JitPmuThreadState : public CHeapObj<mtCompiler> {
 public:
  static const int NUM_COUNTERS = JIT_PMU_NUM_COUNTERS;
  int       _fds[NUM_COUNTERS];
  void*     _mmap_pages[NUM_COUNTERS];
  size_t    _mmap_size;
  int       _backend;
  uint32_t  _available_mask;
  int       _group_slots[NUM_COUNTERS];
  int       _group_count;
  bool      _use_format_id;
  uint64_t  _event_ids[NUM_COUNTERS];
  julong    _start_vals[NUM_COUNTERS];

  JitPmuThreadState()
    : _mmap_size(0),
      _backend(JIT_PMU_BACKEND_NONE),
      _available_mask(JIT_PMU_MASK_NONE),
      _group_count(0),
      _use_format_id(false) {
    for (int i = 0; i < NUM_COUNTERS; i++) {
      _fds[i]         = -1;
      _mmap_pages[i]  = NULL;
      _group_slots[i] = -1;
      _event_ids[i]   = 0;
      _start_vals[i]  = 0;
    }
  }

  ~JitPmuThreadState() {
#ifdef LINUX
    for (int i = 0; i < NUM_COUNTERS; i++) {
      if (_mmap_pages[i] != NULL && _mmap_size > 0) {
        ::munmap(_mmap_pages[i], _mmap_size);
        _mmap_pages[i] = NULL;
      }
      if (_fds[i] >= 0) {
        ::close(_fds[i]);
        _fds[i] = -1;
      }
    }
#endif
  }

#if defined(LINUX) && defined(__riscv) && (__riscv_xlen == 64)
  static inline julong read_riscv_csr_by_index(uint32_t csr_idx) {
    julong val = 0;
    switch (csr_idx) {
      case 0:  asm volatile("csrr %0, 0xc00" : "=r"(val)); break; // cycle
      case 1:  asm volatile("csrr %0, 0xc01" : "=r"(val)); break; // time
      case 2:  asm volatile("csrr %0, 0xc02" : "=r"(val)); break; // instret
      case 3:  asm volatile("csrr %0, 0xc03" : "=r"(val)); break;
      case 4:  asm volatile("csrr %0, 0xc04" : "=r"(val)); break;
      case 5:  asm volatile("csrr %0, 0xc05" : "=r"(val)); break;
      case 6:  asm volatile("csrr %0, 0xc06" : "=r"(val)); break;
      case 7:  asm volatile("csrr %0, 0xc07" : "=r"(val)); break;
      case 8:  asm volatile("csrr %0, 0xc08" : "=r"(val)); break;
      case 9:  asm volatile("csrr %0, 0xc09" : "=r"(val)); break;
      case 10: asm volatile("csrr %0, 0xc0a" : "=r"(val)); break;
      case 11: asm volatile("csrr %0, 0xc0b" : "=r"(val)); break;
      case 12: asm volatile("csrr %0, 0xc0c" : "=r"(val)); break;
      case 13: asm volatile("csrr %0, 0xc0d" : "=r"(val)); break;
      case 14: asm volatile("csrr %0, 0xc0e" : "=r"(val)); break;
      case 15: asm volatile("csrr %0, 0xc0f" : "=r"(val)); break;
      case 16: asm volatile("csrr %0, 0xc10" : "=r"(val)); break;
      case 17: asm volatile("csrr %0, 0xc11" : "=r"(val)); break;
      case 18: asm volatile("csrr %0, 0xc12" : "=r"(val)); break;
      case 19: asm volatile("csrr %0, 0xc13" : "=r"(val)); break;
      case 20: asm volatile("csrr %0, 0xc14" : "=r"(val)); break;
      case 21: asm volatile("csrr %0, 0xc15" : "=r"(val)); break;
      case 22: asm volatile("csrr %0, 0xc16" : "=r"(val)); break;
      case 23: asm volatile("csrr %0, 0xc17" : "=r"(val)); break;
      case 24: asm volatile("csrr %0, 0xc18" : "=r"(val)); break;
      case 25: asm volatile("csrr %0, 0xc19" : "=r"(val)); break;
      case 26: asm volatile("csrr %0, 0xc1a" : "=r"(val)); break;
      case 27: asm volatile("csrr %0, 0xc1b" : "=r"(val)); break;
      case 28: asm volatile("csrr %0, 0xc1c" : "=r"(val)); break;
      case 29: asm volatile("csrr %0, 0xc1d" : "=r"(val)); break;
      case 30: asm volatile("csrr %0, 0xc1e" : "=r"(val)); break;
      case 31: asm volatile("csrr %0, 0xc1f" : "=r"(val)); break;
      default: break;
    }
    return val;
  }

  static bool read_mmap_counter(const struct perf_event_mmap_page* pc, julong& out) {
    if (pc == NULL) return false;
    uint32_t seq;
    julong count = 0;
    int retries = 0;
    do {
      seq = pc->lock;
      OrderAccess::acquire();
      if (!pc->cap_user_rdpmc || pc->index == 0) {
        return false;
      }
      uint32_t idx = pc->index - 1;
      julong raw = read_riscv_csr_by_index(idx);
      uint16_t width = pc->pmc_width;
      if (width > 0 && width < 64) {
        raw = (julong)(((int64_t)(raw << (64 - width))) >> (64 - width));
      }
      count = (julong)((int64_t)pc->offset + (int64_t)raw);
      OrderAccess::acquire();
    } while (pc->lock != seq && ++retries < 8);
    out = count;
    return retries < 8;
  }
#endif

  static julong thread_cpu_ns() {
#ifdef LINUX
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) {
      return (julong)ts.tv_sec * 1000000000ULL + (julong)ts.tv_nsec;
    }
#endif
    return (julong)os::javaTimeNanos();
  }

  void init_for_current_thread() {
    if (_backend != JIT_PMU_BACKEND_NONE) return;

#ifdef LINUX
#ifdef __NR_perf_event_open
    static const uint64_t hw_configs[NUM_COUNTERS] = {
      PERF_COUNT_HW_CPU_CYCLES,
      PERF_COUNT_HW_INSTRUCTIONS,
      PERF_COUNT_HW_CACHE_MISSES,
      PERF_COUNT_HW_BRANCH_MISSES
    };

    int leader_fd = -1;
    bool opened_any = false;
    _available_mask = JIT_PMU_MASK_NONE;
    _group_count = 0;
    _use_format_id = false;
    for (int i = 0; i < NUM_COUNTERS; i++) {
      struct perf_event_attr attr;
      memset(&attr, 0, sizeof(attr));
      attr.type           = PERF_TYPE_HARDWARE;
      attr.size           = sizeof(attr);
      attr.config         = hw_configs[i];
      attr.disabled       = (i == 0) ? 1 : 0;
      attr.exclude_kernel = 1;
      attr.exclude_hv     = 1;
      if (i == 0) {
#if defined(PERF_FORMAT_ID) && defined(PERF_EVENT_IOC_ID)
        attr.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_ID;
#else
        attr.read_format = PERF_FORMAT_GROUP;
#endif
      }
      int fd = (int)syscall(__NR_perf_event_open, &attr, 0, -1, leader_fd, 0);
      if (fd < 0) {
        if (i == 0) break;
        _fds[i] = -1;
        continue;
      }
#if defined(PERF_FORMAT_ID) && defined(PERF_EVENT_IOC_ID)
      if (i == 0) {
        uint64_t id = 0;
        if (::ioctl(fd, PERF_EVENT_IOC_ID, &id) == 0) {
          _use_format_id = true;
          _event_ids[i] = id;
        } else {
          // Fall back to compact PERF_FORMAT_GROUP slot mapping if PERF_EVENT_IOC_ID is unsupported.
          ::close(fd);
          attr.read_format = PERF_FORMAT_GROUP;
          fd = (int)syscall(__NR_perf_event_open, &attr, 0, -1, -1, 0);
          if (fd < 0) break;
          _use_format_id = false;
        }
      } else if (_use_format_id) {
        uint64_t id = 0;
        if (::ioctl(fd, PERF_EVENT_IOC_ID, &id) != 0) {
          ::close(fd);
          _fds[i] = -1;
          continue;
        }
        _event_ids[i] = id;
      }
#endif
      _fds[i] = fd;
      _group_slots[_group_count++] = i;
      _available_mask |= (1u << i);
      if (i == 0) {
        leader_fd = fd;
        opened_any = true;
      }
    }

    if (opened_any && leader_fd >= 0) {
      _mmap_size = (size_t)os::vm_page_size();
      bool all_rdpmc = true;
      // TODO(PMU-TODO-02): Re-evaluate checking cap_user_rdpmc/index after
      // PERF_EVENT_IOC_ENABLE on a real RISC-V board with OpenSBI PMU support.
      // Kept conservative before enabling until verified on physical silicon.
      for (int i = 0; i < NUM_COUNTERS; i++) {
        if (_fds[i] >= 0) {
          void* p = ::mmap(NULL, _mmap_size, PROT_READ, MAP_SHARED, _fds[i], 0);
          if (p != MAP_FAILED) {
            _mmap_pages[i] = p;
            const struct perf_event_mmap_page* pc = (const struct perf_event_mmap_page*)p;
            if (!pc->cap_user_rdpmc || pc->index == 0) {
              all_rdpmc = false;
            }
          } else {
            all_rdpmc = false;
          }
        }
      }
#if defined(__riscv) && (__riscv_xlen == 64)
      if (all_rdpmc && _mmap_pages[0] != NULL) {
        ::ioctl(leader_fd, PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
        ::ioctl(leader_fd, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
        _backend = JIT_PMU_BACKEND_PERF_RDPMC;
        return;
      }
#endif
      _backend = JIT_PMU_BACKEND_PERF_GROUP;
      return;
    }
#endif // __NR_perf_event_open
#endif // LINUX

    if (JitPmuProfiler::csr_available()) {
      _backend = JIT_PMU_BACKEND_RISCV_CSR;
      _available_mask = JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_INSTRUCTIONS;
    } else {
      _backend = JIT_PMU_BACKEND_CPU_CLOCK;
      _available_mask = JIT_PMU_MASK_CYCLES;
    }
  }

  void sample_begin() {
#ifdef LINUX
    if (_backend == JIT_PMU_BACKEND_PERF_RDPMC) {
#if defined(__riscv) && (__riscv_xlen == 64)
      OrderAccess::fence();
      for (int i = 0; i < NUM_COUNTERS; i++) {
        julong v = 0;
        if (_mmap_pages[i] != NULL &&
            read_mmap_counter((const struct perf_event_mmap_page*)_mmap_pages[i], v)) {
          _start_vals[i] = v;
        } else {
          _start_vals[i] = 0;
        }
      }
      return;
#endif
    } else if (_backend == JIT_PMU_BACKEND_PERF_GROUP && _fds[0] >= 0) {
      ::ioctl(_fds[0], PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
      ::ioctl(_fds[0], PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
      return;
    }
#endif
#if defined(__riscv) && (__riscv_xlen == 64)
    if (_backend == JIT_PMU_BACKEND_RISCV_CSR) {
      julong c = 0, ins = 0;
      asm volatile("fence rw, rw\n\trdcycle %0\n\trdinstret %1" : "=r"(c), "=r"(ins) : : "memory");
      _start_vals[0] = c;
      _start_vals[1] = ins;
      _start_vals[2] = 0;
      _start_vals[3] = 0;
      return;
    }
#endif
    _start_vals[0] = thread_cpu_ns();
    _start_vals[1] = 0;
    _start_vals[2] = 0;
    _start_vals[3] = 0;
  }

  void sample_end(julong& d_cycles, julong& d_insts, julong& d_cmiss, julong& d_bmiss) {
    d_cycles = 0;
    d_insts  = 0;
    d_cmiss  = 0;
    d_bmiss  = 0;
#ifdef LINUX
    if (_backend == JIT_PMU_BACKEND_PERF_RDPMC) {
#if defined(__riscv) && (__riscv_xlen == 64)
      OrderAccess::fence();
      julong end_vals[NUM_COUNTERS] = {0, 0, 0, 0};
      for (int i = 0; i < NUM_COUNTERS; i++) {
        julong v = 0;
        if (_mmap_pages[i] != NULL &&
            read_mmap_counter((const struct perf_event_mmap_page*)_mmap_pages[i], v)) {
          end_vals[i] = v - _start_vals[i];
        }
      }
      d_cycles = end_vals[0];
      d_insts  = end_vals[1];
      d_cmiss  = end_vals[2];
      d_bmiss  = end_vals[3];
      return;
#endif
    } else if (_backend == JIT_PMU_BACKEND_PERF_GROUP && _fds[0] >= 0) {
      ::ioctl(_fds[0], PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
      uint64_t group_buf[1 + 2 * NUM_COUNTERS];
      memset(group_buf, 0, sizeof(group_buf));
      ssize_t n = ::read(_fds[0], group_buf, sizeof(group_buf));
      if (n > 0) {
        julong vals[NUM_COUNTERS];
        bool ok = _use_format_id
            ? JitPmuProfiler::decode_perf_group_with_ids(group_buf, (size_t)n, _event_ids, _available_mask, vals, NULL)
            : JitPmuProfiler::decode_perf_group_compact(group_buf, (size_t)n, _group_slots, _group_count, vals, NULL);
        if (ok) {
          d_cycles = vals[JIT_PMU_COUNTER_CYCLES];
          d_insts  = vals[JIT_PMU_COUNTER_INSTRUCTIONS];
          d_cmiss  = vals[JIT_PMU_COUNTER_CACHE_MISSES];
          d_bmiss  = vals[JIT_PMU_COUNTER_BRANCH_MISSES];
        }
      }
      return;
    }
#endif
#if defined(__riscv) && (__riscv_xlen == 64)
    if (_backend == JIT_PMU_BACKEND_RISCV_CSR) {
      julong c = 0, ins = 0;
      asm volatile("fence rw, rw\n\trdcycle %0\n\trdinstret %1" : "=r"(c), "=r"(ins) : : "memory");
      d_cycles = c - _start_vals[0];
      d_insts  = ins - _start_vals[1];
      return;
    }
#endif
    d_cycles = thread_cpu_ns() - _start_vals[0];
  }
};

JitMethodPmuCounters::JitMethodPmuCounters(Method* method, int compile_id, bool extended_mode, int default_backend)
  : _total_invocations(0),
    _total_cycles(0),
    _total_instructions(0),
    _total_cache_misses(0),
    _total_branch_misses(0),
    _max_spike_cycles(0),
    _win_invocations(0),
    _win_cycles(0),
    _win_instructions(0),
    _win_cache_misses(0),
    _win_branch_misses(0),
    _method(method),
    _compile_id(compile_id),
    _extended_mode(extended_mode),
    _backend_kind(default_backend),
    _available_mask(JitPmuProfiler::default_available_mask(default_backend)),
    _next(NULL) {
  _method_name[0] = '\0';
  if (method != NULL) {
    ResourceMark rm;
    const char* name = method->name_and_sig_as_C_string();
    jio_snprintf(_method_name, sizeof(_method_name), "%s", name != NULL ? name : "<unknown>");
  }
}

void JitMethodPmuCounters::reset() {
  _total_invocations  = 0;
  _total_cycles       = 0;
  _total_instructions = 0;
  _total_cache_misses = 0;
  _total_branch_misses= 0;
  _max_spike_cycles   = 0;
  _win_invocations    = 0;
  _win_cycles         = 0;
  _win_instructions   = 0;
  _win_cache_misses   = 0;
  _win_branch_misses  = 0;
}

JitPmuProfiler::TargetRule::TargetRule(const char* pattern, bool extended)
  : _extended(extended), _next(NULL) {
  jio_snprintf(_pattern, sizeof(_pattern), "%s", pattern != NULL ? pattern : "");
}

void JitPmuProfiler::initialize() {
  _csr_available = false;
#if defined(LINUX) && defined(__riscv) && (__riscv_xlen == 64)
  bool blocked_by_sysctl = false;
  FILE* fp = ::fopen("/proc/sys/kernel/perf_user_access", "r");
  if (fp != NULL) {
    int mode = 1;
    if (::fscanf(fp, "%d", &mode) == 1 && mode == 0) {
      blocked_by_sysctl = true;
    }
    ::fclose(fp);
  }
  if (!blocked_by_sysctl) {
    _csr_available = true;
  }
#endif
}

const char* JitPmuProfiler::backend_name(int kind) {
  switch (kind) {
    case JIT_PMU_BACKEND_PERF_RDPMC: return "perf_rdpmc";
    case JIT_PMU_BACKEND_PERF_GROUP: return "perf_group";
    case JIT_PMU_BACKEND_RISCV_CSR:  return "riscv_csr";
    case JIT_PMU_BACKEND_CPU_CLOCK:  return "cpu_clock";
    default:                         return "none";
  }
}

uint32_t JitPmuProfiler::default_available_mask(int backend_kind) {
  switch (backend_kind) {
    case JIT_PMU_BACKEND_RISCV_CSR:
      return JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_INSTRUCTIONS;
    case JIT_PMU_BACKEND_CPU_CLOCK:
      return JIT_PMU_MASK_CYCLES;
    default:
      return JIT_PMU_MASK_NONE;
  }
}

bool JitPmuProfiler::decode_perf_group_compact(const uint64_t* buf,
                                               size_t nbytes,
                                               const int* slot_map,
                                               int slot_count,
                                               julong out_vals[JIT_PMU_NUM_COUNTERS],
                                               uint32_t* out_valid_mask) {
  for (int i = 0; i < JIT_PMU_NUM_COUNTERS; i++) {
    out_vals[i] = 0;
  }
  if (out_valid_mask != NULL) {
    *out_valid_mask = JIT_PMU_MASK_NONE;
  }
  if (buf == NULL || slot_map == NULL || slot_count <= 0 || slot_count > JIT_PMU_NUM_COUNTERS) {
    return false;
  }
  if (nbytes < sizeof(uint64_t)) {
    return false;
  }
  uint64_t nr = buf[0];
  if (nr == 0 || nr > (uint64_t)slot_count || nr > (uint64_t)JIT_PMU_NUM_COUNTERS) {
    return false;
  }
  if (nbytes < (size_t)(1 + nr) * sizeof(uint64_t)) {
    return false;
  }
  uint32_t mask = JIT_PMU_MASK_NONE;
  for (uint64_t k = 0; k < nr; k++) {
    int logical = slot_map[k];
    if (logical >= 0 && logical < JIT_PMU_NUM_COUNTERS) {
      out_vals[logical] = (julong)buf[1 + k];
      mask |= (1u << logical);
    }
  }
  if (out_valid_mask != NULL) {
    *out_valid_mask = mask;
  }
  return mask != JIT_PMU_MASK_NONE;
}

bool JitPmuProfiler::decode_perf_group_with_ids(const uint64_t* buf,
                                                size_t nbytes,
                                                const uint64_t event_ids[JIT_PMU_NUM_COUNTERS],
                                                uint32_t expected_mask,
                                                julong out_vals[JIT_PMU_NUM_COUNTERS],
                                                uint32_t* out_valid_mask) {
  for (int i = 0; i < JIT_PMU_NUM_COUNTERS; i++) {
    out_vals[i] = 0;
  }
  if (out_valid_mask != NULL) {
    *out_valid_mask = JIT_PMU_MASK_NONE;
  }
  if (buf == NULL || event_ids == NULL || expected_mask == JIT_PMU_MASK_NONE) {
    return false;
  }
  if (nbytes < sizeof(uint64_t)) {
    return false;
  }
  uint64_t nr = buf[0];
  if (nr == 0 || nr > (uint64_t)JIT_PMU_NUM_COUNTERS) {
    return false;
  }
  if (nbytes < (size_t)(1 + 2 * nr) * sizeof(uint64_t)) {
    return false;
  }
  uint32_t mask = JIT_PMU_MASK_NONE;
  for (uint64_t k = 0; k < nr; k++) {
    uint64_t val = buf[1 + 2 * k];
    uint64_t id  = buf[1 + 2 * k + 1];
    for (int logical = 0; logical < JIT_PMU_NUM_COUNTERS; logical++) {
      if ((expected_mask & (1u << logical)) != 0 && event_ids[logical] == id) {
        out_vals[logical] = (julong)val;
        mask |= (1u << logical);
        break;
      }
    }
  }
  if (out_valid_mask != NULL) {
    *out_valid_mask = mask;
  }
  return mask != JIT_PMU_MASK_NONE;
}

uintx JitPmuProfiler::sample_mask() {
  uintx interval = JitPmuSampleInterval;
  if (interval == 0) return 0;
  uintx pow2 = 1;
  while (pow2 < interval && pow2 < (1ULL << 30)) {
    pow2 <<= 1;
  }
  return pow2 - 1;
}

julong JitPmuProfiler::spike_threshold() {
  return (julong)JitPmuSpikeThreshold;
}

static void normalize_pattern(const char* src, char* dst, size_t dst_sz) {
  size_t j = 0;
  for (size_t i = 0; src[i] != '\0' && j + 1 < dst_sz; i++) {
    if (src[i] == '/' ) {
      dst[j++] = '.';
    } else if (src[i] == ':' && src[i + 1] == ':') {
      dst[j++] = '.';
      i++;
    } else {
      dst[j++] = src[i];
    }
  }
  dst[j] = '\0';
}

bool JitPmuProfiler::pattern_matches(const char* pattern, const char* full_name, const char* short_name) {
  if (pattern == NULL || pattern[0] == '\0') return false;
  if (strcmp(pattern, "*") == 0) return true;

  char norm[256];
  normalize_pattern(pattern, norm, sizeof(norm));
  size_t plen = strlen(norm);

  // Prefix wildcard e.g. "com.pkg.Foo.*"
  if (plen > 1 && norm[plen - 1] == '*') {
    size_t prefix_len = plen - 1;
    if (full_name != NULL && strncmp(full_name, norm, prefix_len) == 0) return true;
    if (short_name != NULL && strncmp(short_name, norm, prefix_len) == 0) return true;
    return false;
  }

  if (short_name != NULL && strcmp(short_name, norm) == 0) return true;
  if (full_name != NULL) {
    if (strcmp(full_name, norm) == 0) return true;
    size_t flen = strlen(full_name);
    if (flen > plen && strncmp(full_name, norm, plen) == 0 && full_name[plen] == '(') {
      return true;
    }
  }
  return false;
}

bool JitPmuProfiler::should_profile(Method* method, bool* out_extended) {
  if (method == NULL) return false;
  bool ext = JitPmuExtendedCounters;

  methodHandle mh(method);
  if (CompilerOracle::has_option_string(mh, "PmuProfile")) {
    if (CompilerOracle::has_option_string(mh, "PmuExtended")) {
      ext = true;
    }
    if (out_extended != NULL) *out_extended = ext;
    return true;
  }

  if (OrderAccess::load_acquire(&_has_targets) == 0) {
    return false;
  }

  ResourceMark rm;
  const char* full_sig = method->name_and_sig_as_C_string();
  char short_name[256];
  Symbol* ksym = method->method_holder()->name();
  Symbol* msym = method->name();
  char kbuf[192];
  ksym->as_C_string(kbuf, sizeof(kbuf));
  for (size_t i = 0; kbuf[i] != '\0'; i++) {
    if (kbuf[i] == '/') kbuf[i] = '.';
  }
  char mbuf[64];
  msym->as_C_string(mbuf, sizeof(mbuf));
  jio_snprintf(short_name, sizeof(short_name), "%s.%s", kbuf, mbuf);

  MutexLockerEx mu(JitPmu_lock, Mutex::_no_safepoint_check_flag);
  for (TargetRule* r = _rules; r != NULL; r = r->_next) {
    if (pattern_matches(r->_pattern, full_sig, short_name)) {
      if (r->_extended) ext = true;
      if (out_extended != NULL) *out_extended = ext;
      return true;
    }
  }
  return false;
}

JitMethodPmuCounters* JitPmuProfiler::get_or_create_counters(Method* method, int compile_id, bool extended) {
  int default_backend = (_csr_available && !extended) ? JIT_PMU_BACKEND_RISCV_CSR : JIT_PMU_BACKEND_CPU_CLOCK;
  MutexLockerEx mu(JitPmu_lock, Mutex::_no_safepoint_check_flag);
  for (JitMethodPmuCounters* c = _counters_head; c != NULL; c = c->_next) {
    if (c->_method == method && c->_compile_id == compile_id) {
      return c;
    }
  }
  JitMethodPmuCounters* created = new JitMethodPmuCounters(method, compile_id, extended, default_backend);
  created->_next = _counters_head;
  OrderAccess::release_store_ptr(&_counters_head, created);
  return created;
}

void JitPmuProfiler::notify_nmethod_unloaded(Method* method, int compile_id) {
  JitMethodPmuCounters* head = (JitMethodPmuCounters*)OrderAccess::load_ptr_acquire(&_counters_head);
  if (head == NULL) return;
  for (JitMethodPmuCounters* c = head; c != NULL; c = c->_next) {
    if (c->_method == method && c->_compile_id == compile_id) {
      OrderAccess::release_store_ptr((volatile void*)&c->_method, (void*)NULL);
    }
  }
}

class JitPmuMethodCollectorClosure : public KlassClosure {
 private:
  const char*             _pat;
  GrowableArray<Method*>* _out;
 public:
  JitPmuMethodCollectorClosure(const char* pat, GrowableArray<Method*>* out) : _pat(pat), _out(out) {}
  virtual void do_klass(Klass* k) {
    if (k == NULL || !k->oop_is_instance()) return;
    InstanceKlass* ik = InstanceKlass::cast(k);
    if (!ik->is_linked()) return;
    Array<Method*>* methods = ik->methods();
    if (methods == NULL) return;
    for (int i = 0; i < methods->length(); i++) {
      Method* m = methods->at(i);
      if (m == NULL || m->is_native() || m->is_abstract()) continue;
      ResourceMark rm;
      const char* full_sig = m->name_and_sig_as_C_string();
      char kbuf[192];
      ik->name()->as_C_string(kbuf, sizeof(kbuf));
      for (size_t j = 0; kbuf[j] != '\0'; j++) {
        if (kbuf[j] == '/') kbuf[j] = '.';
      }
      char mbuf[64];
      m->name()->as_C_string(mbuf, sizeof(mbuf));
      char short_name[256];
      jio_snprintf(short_name, sizeof(short_name), "%s.%s", kbuf, mbuf);
      if (JitPmuProfiler::pattern_matches(_pat, full_sig, short_name) && !_out->contains(m)) {
        _out->append(m);
      }
    }
  }
};

int JitPmuProfiler::recompile_matching_methods(const char* pattern, outputStream* st) {
  GrowableArray<Method*>* matched = new (ResourceObj::C_HEAP, mtCompiler) GrowableArray<Method*>(16, true, mtCompiler);

  if (pattern == NULL) {
    // clear_targets: only deoptimize/recompile methods that were actually instrumented
    for (JitMethodPmuCounters* c = (JitMethodPmuCounters*)OrderAccess::load_ptr_acquire(&_counters_head);
         c != NULL; c = c->_next) {
      Method* m = (Method*)OrderAccess::load_ptr_acquire((volatile void*)&c->_method);
      if (m != NULL && !matched->contains(m)) {
        matched->append(m);
      }
    }
  } else {
    // Collect matching compiled nmethods safely under CodeCache_lock (do not call make_not_entrant under CodeCache_lock)
    {
      MutexLockerEx mu_cc(CodeCache_lock, Mutex::_no_safepoint_check_flag);
      for (CodeBlob* cb = CodeCache::first(); cb != NULL; cb = CodeCache::next(cb)) {
        if (cb != NULL && cb->is_nmethod()) {
          nmethod* nm = (nmethod*)cb;
          if (nm->is_in_use() && nm->method() != NULL && !nm->is_osr_method()) {
            Method* m = nm->method();
            ResourceMark rm;
            const char* full_sig = m->name_and_sig_as_C_string();
            char kbuf[192];
            m->method_holder()->name()->as_C_string(kbuf, sizeof(kbuf));
            for (size_t i = 0; kbuf[i] != '\0'; i++) {
              if (kbuf[i] == '/') kbuf[i] = '.';
            }
            char mbuf[64];
            m->name()->as_C_string(mbuf, sizeof(mbuf));
            char short_name[256];
            jio_snprintf(short_name, sizeof(short_name), "%s.%s", kbuf, mbuf);
            if (pattern_matches(pattern, full_sig, short_name) && !matched->contains(m)) {
              matched->append(m);
            }
          }
        }
      }
    }

    // Also scan loaded classes in ClassLoaderDataGraph for methods not yet compiled at Tier 4
    {
      MutexLocker mu_sd(SystemDictionary_lock);
      JitPmuMethodCollectorClosure cl(pattern, matched);
      ClassLoaderDataGraph::classes_do(&cl);
    }
  }

  Thread* THREAD = Thread::current();
  int queued = 0;
  for (int i = 0; i < matched->length(); i++) {
    methodHandle mh(THREAD, matched->at(i));
    nmethod* current_nm = mh->code();
    if (current_nm != NULL && current_nm->is_in_use()) {
      current_nm->make_not_entrant();
    }
    if (!mh->is_not_compilable(CompLevel_full_optimization)) {
      CompileBroker::compile_method(mh, InvocationEntryBci, CompLevel_full_optimization,
                                    methodHandle(), 0, "JitPmuProfile", THREAD);
      if (HAS_PENDING_EXCEPTION) {
        CLEAR_PENDING_EXCEPTION;
      } else {
        queued++;
      }
    }
  }
  delete matched;
  return queued;
}

void JitPmuProfiler::add_target(const char* pattern, bool extended, outputStream* st, TRAPS) {
  if (pattern == NULL || pattern[0] == '\0') {
    if (st != NULL) st->print_cr("Error: Missing method pattern (e.g. com.pkg.Foo.bar or Foo::bar).");
    return;
  }
  {
    MutexLockerEx mu(JitPmu_lock, Mutex::_no_safepoint_check_flag);
    bool exists = false;
    for (TargetRule* r = _rules; r != NULL; r = r->_next) {
      if (strcmp(r->_pattern, pattern) == 0) {
        r->_extended = extended;
        exists = true;
        break;
      }
    }
    if (!exists) {
      TargetRule* r = new TargetRule(pattern, extended);
      r->_next = _rules;
      _rules = r;
    }
    OrderAccess::release_store(&_has_targets, 1);
  }

  ResourceMark rm(THREAD);
  int queued = recompile_matching_methods(pattern, st);
  if (st != NULL) {
    st->print_cr("Added JIT PMU target '%s' (extended=%s, queued %d method(s) for C2 recompilation).",
                 pattern, extended ? "true" : "false", queued);
  }
}

void JitPmuProfiler::remove_target(const char* pattern, outputStream* st, TRAPS) {
  if (pattern == NULL || pattern[0] == '\0') {
    if (st != NULL) st->print_cr("Error: Missing method pattern.");
    return;
  }
  bool removed = false;
  {
    MutexLockerEx mu(JitPmu_lock, Mutex::_no_safepoint_check_flag);
    TargetRule** prev = &_rules;
    while (*prev != NULL) {
      if (strcmp((*prev)->_pattern, pattern) == 0) {
        TargetRule* victim = *prev;
        *prev = victim->_next;
        delete victim;
        removed = true;
      } else {
        prev = &((*prev)->_next);
      }
    }
    if (_rules == NULL) {
      OrderAccess::release_store(&_has_targets, 0);
    }
  }

  ResourceMark rm(THREAD);
  int queued = recompile_matching_methods(pattern, st);
  if (st != NULL) {
    st->print_cr("Removed JIT PMU target '%s' (found=%s, queued %d method(s) for clean C2 recompilation).",
                 pattern, removed ? "true" : "false", queued);
  }
}

void JitPmuProfiler::clear_targets(outputStream* st, TRAPS) {
  {
    MutexLockerEx mu(JitPmu_lock, Mutex::_no_safepoint_check_flag);
    while (_rules != NULL) {
      TargetRule* victim = _rules;
      _rules = victim->_next;
      delete victim;
    }
    OrderAccess::release_store(&_has_targets, 0);
  }
  ResourceMark rm(THREAD);
  int queued = recompile_matching_methods(NULL, st);
  if (st != NULL) {
    st->print_cr("Cleared all JIT PMU targets (deoptimized/requeued %d compiled method(s)).", queued);
  }
}

void JitPmuProfiler::reset_all_counters(outputStream* st) {
  int count = 0;
  {
    MutexLockerEx mu(JitPmu_lock, Mutex::_no_safepoint_check_flag);
    for (JitMethodPmuCounters* c = _counters_head; c != NULL; c = c->_next) {
      c->reset();
      count++;
    }
  }
  if (st != NULL) {
    st->print_cr("Reset PMU counters for %d instrumented compilation(s).", count);
  }
}

void JitPmuProfiler::print_counter_row(outputStream* st, const JitMethodPmuCounters* c) {
  if (st == NULL || c == NULL) return;
  julong calls = c->_total_invocations;
  julong cyc   = c->_total_cycles;
  julong ins   = c->_total_instructions;
  julong cmiss = c->_total_cache_misses;
  julong bmiss = c->_total_branch_misses;
  julong spike = c->_max_spike_cycles;
  uint32_t avail = c->_available_mask;

  bool has_cyc   = (avail & JIT_PMU_MASK_CYCLES) != 0;
  bool has_ins   = (avail & JIT_PMU_MASK_INSTRUCTIONS) != 0;
  bool has_cmiss = (avail & JIT_PMU_MASK_CACHE_MISSES) != 0;
  bool has_bmiss = (avail & JIT_PMU_MASK_BRANCH_MISSES) != 0;

  julong avg_c = calls > 0 ? cyc / calls : 0;
  julong avg_i = calls > 0 ? ins / calls : 0;
  double ipc   = cyc > 0 ? (double)ins / (double)cyc : 0.0;

  char avg_i_buf[32];
  char ipc_buf[32];
  char cmiss_buf[32];
  char bmiss_buf[32];

  if (has_ins) {
    jio_snprintf(avg_i_buf, sizeof(avg_i_buf), UINT64_FORMAT, (uint64_t)avg_i);
  } else {
    jio_snprintf(avg_i_buf, sizeof(avg_i_buf), "N/A");
  }
  if (has_cyc && has_ins) {
    jio_snprintf(ipc_buf, sizeof(ipc_buf), "%.3f", ipc);
  } else {
    jio_snprintf(ipc_buf, sizeof(ipc_buf), "N/A");
  }
  if (has_cmiss) {
    jio_snprintf(cmiss_buf, sizeof(cmiss_buf), UINT64_FORMAT, (uint64_t)cmiss);
  } else {
    jio_snprintf(cmiss_buf, sizeof(cmiss_buf), "N/A");
  }
  if (has_bmiss) {
    jio_snprintf(bmiss_buf, sizeof(bmiss_buf), UINT64_FORMAT, (uint64_t)bmiss);
  } else {
    jio_snprintf(bmiss_buf, sizeof(bmiss_buf), "N/A");
  }

  st->print_cr("%-7d %-11s " UINT64_FORMAT_W(12) " " UINT64_FORMAT_W(14) " " UINT64_FORMAT_W(10) " "
               UINT64_FORMAT_W(12) " %10s %7s %10s %10s  %s",
               c->_compile_id, backend_name(c->_backend_kind),
               (uint64_t)calls, (uint64_t)cyc, (uint64_t)avg_c,
               (uint64_t)spike, avg_i_buf, ipc_buf,
               cmiss_buf, bmiss_buf, c->_method_name);
}

void JitPmuProfiler::print_status(outputStream* st) {
  if (st == NULL) return;
  MutexLockerEx mu(JitPmu_lock, Mutex::_no_safepoint_check_flag);
  st->print_cr("JIT PMU Profiler Status (csr_available=%s, sample_interval=" UINTX_FORMAT ", spike_threshold=" UINTX_FORMAT "):",
               _csr_available ? "true" : "false", JitPmuSampleInterval, JitPmuSpikeThreshold);

  st->print("Active rules: ");
  if (_rules == NULL) {
    st->print_cr("<none>");
  } else {
    for (TargetRule* r = _rules; r != NULL; r = r->_next) {
      st->print("%s%s%s", r->_pattern, r->_extended ? "[ext]" : "", r->_next != NULL ? ", " : "\n");
    }
  }

  st->print_cr("%-7s %-11s %12s %14s %10s %12s %10s %7s %10s %10s  %s",
               "CompId", "Backend", "Calls", "TotalCycles", "AvgCycles", "MaxSpike", "AvgInsts", "IPC", "CacheMiss", "BrMiss", "Method");
  for (JitMethodPmuCounters* c = _counters_head; c != NULL; c = c->_next) {
    print_counter_row(st, c);
  }
}

void JitPmuProfiler::destroy_thread_state(JitPmuThreadState* state) {
  if (state != NULL) {
    delete state;
  }
}

JRT_LEAF(void, JitPmuProfiler::on_enter_ext_C(JavaThread* thread, intptr_t frame_sp, JitMethodPmuCounters* counters))
  if (thread == NULL || counters == NULL) return;
  intptr_t active_sp = thread->pmu_active_sp();
  if (active_sp != 0 && (uintptr_t)frame_sp < (uintptr_t)active_sp) {
    return;
  }
  JitPmuThreadState* st = thread->pmu_thread_state();
  if (st == NULL) {
    st = new JitPmuThreadState();
    st->init_for_current_thread();
    thread->set_pmu_thread_state(st);
  }
  counters->_backend_kind = st->_backend;
  counters->_available_mask = st->_available_mask;
  thread->set_pmu_active_sp(frame_sp);
  st->sample_begin();
JRT_END

JRT_LEAF(void, JitPmuProfiler::on_exit_slow_C(JavaThread* thread, JitMethodPmuCounters* counters, julong delta_cycles, julong delta_instret))
  if (thread == NULL || counters == NULL) return;

  julong d_cmiss = 0;
  julong d_bmiss = 0;

  if (counters->extended_mode() || !_csr_available) {
    JitPmuThreadState* st = thread->pmu_thread_state();
    if (st == NULL) return;
    st->sample_end(delta_cycles, delta_instret, d_cmiss, d_bmiss);
    counters->_backend_kind = st->_backend;
    counters->_available_mask = st->_available_mask;

    Atomic::add_ptr((intptr_t)1, (volatile intptr_t*)&counters->_total_invocations);
    Atomic::add_ptr((intptr_t)delta_cycles, (volatile intptr_t*)&counters->_total_cycles);
    Atomic::add_ptr((intptr_t)delta_instret, (volatile intptr_t*)&counters->_total_instructions);
    Atomic::add_ptr((intptr_t)d_cmiss, (volatile intptr_t*)&counters->_total_cache_misses);
    Atomic::add_ptr((intptr_t)d_bmiss, (volatile intptr_t*)&counters->_total_branch_misses);

    julong prev_max = counters->_max_spike_cycles;
    while (delta_cycles > prev_max) {
      julong cur = (julong)Atomic::cmpxchg_ptr((intptr_t)delta_cycles, (volatile intptr_t*)&counters->_max_spike_cycles, (intptr_t)prev_max);
      if (cur == prev_max) break;
      prev_max = cur;
    }

    julong new_win_inv = (julong)Atomic::add_ptr((intptr_t)1, (volatile intptr_t*)&counters->_win_invocations);
    Atomic::add_ptr((intptr_t)delta_cycles, (volatile intptr_t*)&counters->_win_cycles);
    Atomic::add_ptr((intptr_t)delta_instret, (volatile intptr_t*)&counters->_win_instructions);
    Atomic::add_ptr((intptr_t)d_cmiss, (volatile intptr_t*)&counters->_win_cache_misses);
    Atomic::add_ptr((intptr_t)d_bmiss, (volatile intptr_t*)&counters->_win_branch_misses);

    uintx mask = sample_mask();
    bool window_hit = (mask == 0) || ((new_win_inv & mask) == 0);
    bool spike_hit  = (spike_threshold() > 0) && (delta_cycles >= spike_threshold());
    if (!window_hit && !spike_hit) {
      return;
    }
  }

  // Harvest current window atomically via xchg_ptr (64-bit julong on LP64)
  julong win_inv   = (julong)Atomic::xchg_ptr((intptr_t)0, (volatile intptr_t*)&counters->_win_invocations);
  julong win_cyc   = (julong)Atomic::xchg_ptr((intptr_t)0, (volatile intptr_t*)&counters->_win_cycles);
  julong win_ins   = (julong)Atomic::xchg_ptr((intptr_t)0, (volatile intptr_t*)&counters->_win_instructions);
  julong win_cmiss = (julong)Atomic::xchg_ptr((intptr_t)0, (volatile intptr_t*)&counters->_win_cache_misses);
  julong win_bmiss = (julong)Atomic::xchg_ptr((intptr_t)0, (volatile intptr_t*)&counters->_win_branch_misses);
  if (win_inv == 0) {
    win_inv = 1;
    win_cyc = delta_cycles;
    win_ins = delta_instret;
    win_cmiss = d_cmiss;
    win_bmiss = d_bmiss;
  }

#if INCLUDE_JFR
  if (EventJitMethodPmuSample::is_enabled()) {
    EventJitMethodPmuSample event;
    if (event.should_commit()) {
      Method* m = counters->_method;
      double ipc = win_cyc > 0 ? (double)win_ins / (double)win_cyc : 0.0;
      bool is_spike = (spike_threshold() > 0) && (delta_cycles >= spike_threshold());
      event.set_method(m);
      event.set_compileId((unsigned)counters->_compile_id);
      event.set_backend(backend_name(counters->_backend_kind));
      event.set_invocations(win_inv);
      event.set_cycles(win_cyc);
      event.set_instructions(win_ins);
      event.set_ipc(ipc);
      event.set_cacheMisses(win_cmiss);
      event.set_branchMisses(win_bmiss);
      event.set_lastCallCycles(delta_cycles);
      event.set_maxSpikeCycles(counters->_max_spike_cycles);
      event.set_spikeTriggered(is_spike);
      event.commit();
    }
  }
#endif
JRT_END

#ifndef PRODUCT
void JitPmuProfiler::test_perf_group_decode() {
  julong vals[JIT_PMU_NUM_COUNTERS];
  uint32_t valid_mask = JIT_PMU_MASK_NONE;

  // Case 1: Compact PERF_FORMAT_GROUP where CACHE_MISSES failed to open and BRANCH_MISSES succeeded.
  // Linux returns [3, 10000, 8000, 37]; 37 must map to BRANCH_MISSES, not CACHE_MISSES.
  {
    const uint64_t buf[4] = { 3, 10000, 8000, 37 };
    const int slots[3] = {
      JIT_PMU_COUNTER_CYCLES,
      JIT_PMU_COUNTER_INSTRUCTIONS,
      JIT_PMU_COUNTER_BRANCH_MISSES
    };
    bool ok = decode_perf_group_compact(buf, sizeof(buf), slots, 3, vals, &valid_mask);
    assert(ok, "compact partial group decode must succeed");
    assert(vals[JIT_PMU_COUNTER_CYCLES] == 10000, "cycles mismatch");
    assert(vals[JIT_PMU_COUNTER_INSTRUCTIONS] == 8000, "instructions mismatch");
    assert(vals[JIT_PMU_COUNTER_CACHE_MISSES] == 0, "unavailable cache misses must stay 0");
    assert(vals[JIT_PMU_COUNTER_BRANCH_MISSES] == 37, "branch misses must be 37, not misattributed");
    assert(valid_mask == (JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_INSTRUCTIONS | JIT_PMU_MASK_BRANCH_MISSES),
           "valid_mask must exclude unavailable cache misses");
  }

  // Case 2: All 4 events open with real measured zeros for cache and branch misses.
  {
    const uint64_t buf[5] = { 4, 5000, 4000, 0, 0 };
    const int slots[4] = {
      JIT_PMU_COUNTER_CYCLES,
      JIT_PMU_COUNTER_INSTRUCTIONS,
      JIT_PMU_COUNTER_CACHE_MISSES,
      JIT_PMU_COUNTER_BRANCH_MISSES
    };
    bool ok = decode_perf_group_compact(buf, sizeof(buf), slots, 4, vals, &valid_mask);
    assert(ok, "compact full group decode must succeed");
    assert(vals[JIT_PMU_COUNTER_CACHE_MISSES] == 0 && vals[JIT_PMU_COUNTER_BRANCH_MISSES] == 0,
           "measured zero misses must stay 0");
    assert((valid_mask & JIT_PMU_MASK_CACHE_MISSES) != 0 && (valid_mask & JIT_PMU_MASK_BRANCH_MISSES) != 0,
           "measured zero misses must still be marked available");
  }

  // Case 3: Both INSTRUCTIONS and CACHE_MISSES failed; only CYCLES and BRANCH_MISSES opened.
  {
    const uint64_t buf[3] = { 2, 9999, 19 };
    const int slots[2] = { JIT_PMU_COUNTER_CYCLES, JIT_PMU_COUNTER_BRANCH_MISSES };
    bool ok = decode_perf_group_compact(buf, sizeof(buf), slots, 2, vals, &valid_mask);
    assert(ok, "2-counter compact decode must succeed");
    assert(vals[JIT_PMU_COUNTER_CYCLES] == 9999, "cycles mismatch");
    assert(vals[JIT_PMU_COUNTER_INSTRUCTIONS] == 0, "unavailable instructions must be 0");
    assert(vals[JIT_PMU_COUNTER_CACHE_MISSES] == 0, "unavailable cache misses must be 0");
    assert(vals[JIT_PMU_COUNTER_BRANCH_MISSES] == 19, "branch misses mismatch");
    assert(valid_mask == (JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_BRANCH_MISSES), "valid_mask mismatch");
  }

  // Case 4: PERF_FORMAT_GROUP | PERF_FORMAT_ID with CACHE_MISSES absent and out-of-order IDs.
  {
    const uint64_t event_ids[JIT_PMU_NUM_COUNTERS] = { 101, 102, 0, 104 };
    const uint32_t expected = JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_INSTRUCTIONS | JIT_PMU_MASK_BRANCH_MISSES;
    const uint64_t buf[7] = {
      3,
      37,    104,
      10000, 101,
      8000,  102
    };
    bool ok = decode_perf_group_with_ids(buf, sizeof(buf), event_ids, expected, vals, &valid_mask);
    assert(ok, "id-based group decode must succeed");
    assert(vals[JIT_PMU_COUNTER_CYCLES] == 10000, "id cycles mismatch");
    assert(vals[JIT_PMU_COUNTER_INSTRUCTIONS] == 8000, "id instructions mismatch");
    assert(vals[JIT_PMU_COUNTER_CACHE_MISSES] == 0, "id absent cache misses must stay 0");
    assert(vals[JIT_PMU_COUNTER_BRANCH_MISSES] == 37, "id branch misses mismatch");
    assert(valid_mask == expected, "id valid_mask mismatch");
  }

  // Case 5: PERF_FORMAT_GROUP | PERF_FORMAT_ID distinguishing measured 0 from unavailable.
  {
    const uint64_t event_ids[JIT_PMU_NUM_COUNTERS] = { 11, 22, 33, 44 };
    const uint32_t expected = JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_INSTRUCTIONS |
                              JIT_PMU_MASK_CACHE_MISSES | JIT_PMU_MASK_BRANCH_MISSES;
    const uint64_t buf[9] = { 4, 2000, 11, 1500, 22, 0, 33, 0, 44 };
    bool ok = decode_perf_group_with_ids(buf, sizeof(buf), event_ids, expected, vals, &valid_mask);
    assert(ok, "id-based full decode must succeed");
    assert(vals[JIT_PMU_COUNTER_CACHE_MISSES] == 0 && vals[JIT_PMU_COUNTER_BRANCH_MISSES] == 0,
           "id measured zeros mismatch");
    assert(valid_mask == expected, "id measured zeros must be marked available");
  }

  // Case 6: Malformed / truncated / out-of-range nr buffers must fail cleanly.
  {
    const uint64_t bad_nr_zero[2] = { 0, 123 };
    const uint64_t bad_nr_big[6]  = { 5, 1, 2, 3, 4, 5 };
    const uint64_t short_buf[4]   = { 3, 10000, 8000, 37 };
    const int slots[3] = { 0, 1, 3 };
    const uint64_t event_ids[JIT_PMU_NUM_COUNTERS] = { 1, 2, 3, 4 };

    assert(!decode_perf_group_compact(bad_nr_zero, sizeof(bad_nr_zero), slots, 3, vals, &valid_mask),
           "nr=0 must fail");
    assert(!decode_perf_group_compact(bad_nr_big, sizeof(bad_nr_big), slots, 3, vals, &valid_mask),
           "nr>slot_count must fail");
    assert(!decode_perf_group_compact(short_buf, 3 * sizeof(uint64_t), slots, 3, vals, &valid_mask),
           "short compact buffer must fail");
    assert(!decode_perf_group_with_ids(short_buf, sizeof(short_buf), event_ids,
                                       JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_INSTRUCTIONS | JIT_PMU_MASK_BRANCH_MISSES,
                                       vals, &valid_mask),
           "short id-format buffer must fail");
    assert(valid_mask == JIT_PMU_MASK_NONE, "failed decode must reset valid_mask");
  }

  // Case 7: Status formatting distinguishes unavailable (N/A) from measured zero (0).
  {
    ResourceMark rm;
    JitMethodPmuCounters* c = new JitMethodPmuCounters(NULL, 42, true, JIT_PMU_BACKEND_PERF_GROUP);
    jio_snprintf(c->_method_name, sizeof(c->_method_name), "Test.foo()V");
    c->_total_invocations  = 10;
    c->_total_cycles       = 10000;
    c->_total_instructions = 8000;
    c->_total_cache_misses = 0;
    c->_total_branch_misses = 37;
    c->_max_spike_cycles   = 1200;
    c->_available_mask     = JIT_PMU_MASK_CYCLES | JIT_PMU_MASK_INSTRUCTIONS | JIT_PMU_MASK_BRANCH_MISSES;

    stringStream ss_partial;
    print_counter_row(&ss_partial, c);
    const char* row_partial = ss_partial.as_string();
    assert(strstr(row_partial, "0.800") != NULL, "IPC must be printed when cycles and insts are available");
    assert(strstr(row_partial, "N/A") != NULL, "unavailable CacheMiss must be printed as N/A");
    assert(strstr(row_partial, " 37 ") != NULL, "available BrMiss=37 must be printed");

    c->_available_mask |= JIT_PMU_MASK_CACHE_MISSES;
    c->_total_branch_misses = 0;
    stringStream ss_zero;
    print_counter_row(&ss_zero, c);
    const char* row_zero = ss_zero.as_string();
    assert(strstr(row_zero, "N/A") == NULL, "available measured-zero counters must not print N/A");

    c->_backend_kind = JIT_PMU_BACKEND_CPU_CLOCK;
    c->_available_mask = default_available_mask(JIT_PMU_BACKEND_CPU_CLOCK);
    stringStream ss_clock;
    print_counter_row(&ss_clock, c);
    const char* row_clock = ss_clock.as_string();
    assert(strstr(row_clock, "cpu_clock") != NULL && strstr(row_clock, "N/A") != NULL,
           "cpu_clock fallback must mark unavailable columns as N/A");

    delete c;
  }
}
#endif // !PRODUCT
