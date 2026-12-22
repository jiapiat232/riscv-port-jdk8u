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
#include "code/codeBlob.hpp"
#include "code/codeCache.hpp"
#include "code/nmethod.hpp"
#include "code/pcDesc.hpp"
#include "code/perfJitDump.hpp"
#include "code/scopeDesc.hpp"
#include "code/stubs.hpp"
#include "code/vtableStubs.hpp"
#include "interpreter/abstractInterpreter.hpp"
#include "memory/resourceArea.hpp"
#include "oops/instanceKlass.hpp"
#include "oops/method.hpp"
#include "oops/symbol.hpp"
#include "runtime/atomic.inline.hpp"
#include "runtime/globals_extension.hpp"
#include "runtime/mutexLocker.hpp"
#include "runtime/os.hpp"
#include "runtime/stubCodeGenerator.hpp"

#ifdef LINUX
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#endif

volatile jint PerfJitDump::_active      = 0;
int           PerfJitDump::_fd          = -1;
void*         PerfJitDump::_marker_addr = NULL;
size_t        PerfJitDump::_marker_size = 0;
julong        PerfJitDump::_code_index  = 0;
char          PerfJitDump::_dump_path[JVM_MAXPATHLEN] = {0};

#ifdef LINUX

#ifndef EM_RISCV
#define EM_RISCV 243
#endif
#ifndef EM_AARCH64
#define EM_AARCH64 183
#endif

// Linux tools/perf/util/jitdump.h binary format definitions
static const uint32_t PERF_JITHEADER_MAGIC   = 0x4A695444U; // "JiTD"
static const uint32_t PERF_JITHEADER_VERSION = 1U;

enum PerfJitRecordType {
  PERF_JIT_CODE_LOAD       = 0,
  PERF_JIT_CODE_MOVE       = 1,
  PERF_JIT_CODE_DEBUG_INFO = 2,
  PERF_JIT_CODE_CLOSE      = 3
};

struct PerfJitHeader {
  uint32_t magic;
  uint32_t version;
  uint32_t total_size;
  uint32_t elf_mach;
  uint32_t pad1;
  uint32_t pid;
  uint64_t timestamp;
  uint64_t flags;
};

struct PerfJitPrefix {
  uint32_t id;
  uint32_t total_size;
  uint64_t timestamp;
};

struct PerfJitCodeLoad {
  PerfJitPrefix prefix;
  uint32_t      pid;
  uint32_t      tid;
  uint64_t      vma;
  uint64_t      code_addr;
  uint64_t      code_size;
  uint64_t      code_index;
};

struct PerfJitDebugInfoHeader {
  PerfJitPrefix prefix;
  uint64_t      code_addr;
  uint64_t      nr_entry;
};

struct PerfJitDebugEntryFixed {
  uint64_t addr;
  int32_t  lineno;
  int32_t  discrim;
};

static uint32_t current_elf_mach() {
#if defined(RISCV) || defined(__riscv)
  return EM_RISCV;
#elif defined(AARCH64) || defined(__aarch64__)
  return EM_AARCH64;
#elif defined(AMD64) || defined(__x86_64__)
  return EM_X86_64;
#elif defined(IA32) || defined(__i386__)
  return EM_386;
#elif defined(PPC64)
  return EM_PPC64;
#else
  return EM_NONE;
#endif
}

static uint32_t current_tid() {
#ifdef SYS_gettid
  return (uint32_t)syscall(SYS_gettid);
#else
  return (uint32_t)os::current_thread_id();
#endif
}

julong PerfJitDump::monotonic_ns() {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
    return (julong)ts.tv_sec * 1000000000ULL + (julong)ts.tv_nsec;
  }
  return (julong)os::javaTimeNanos();
}

bool PerfJitDump::write_all(const void* buf, size_t len) {
  if (_fd < 0) return false;
  const char* p = (const char*)buf;
  size_t rem = len;
  while (rem > 0) {
    ssize_t n = ::write(_fd, p, rem);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    p += (size_t)n;
    rem -= (size_t)n;
  }
  return true;
}

void PerfJitDump::write_code_load_locked(const char* name, address code_begin, size_t code_size, uint32_t tid) {
  if (_fd < 0 || code_begin == NULL || code_size == 0) return;
  if (name == NULL) name = "unknown_jit_blob";

  size_t name_len = strlen(name) + 1;
  uint32_t total_size = (uint32_t)(sizeof(PerfJitCodeLoad) + name_len + code_size);

  PerfJitCodeLoad rec;
  rec.prefix.id         = PERF_JIT_CODE_LOAD;
  rec.prefix.total_size = total_size;
  rec.prefix.timestamp  = monotonic_ns();
  rec.pid               = (uint32_t)os::current_process_id();
  rec.tid               = tid;
  rec.vma               = (uint64_t)(uintptr_t)code_begin;
  rec.code_addr         = (uint64_t)(uintptr_t)code_begin;
  rec.code_size         = (uint64_t)code_size;
  rec.code_index        = ++_code_index;

  write_all(&rec, sizeof(rec));
  write_all(name, name_len);
  write_all(code_begin, code_size);
}

void PerfJitDump::write_debug_info_locked(nmethod* nm) {
  if (_fd < 0 || nm == NULL || nm->method() == NULL) return;
  PcDesc* pcs_begin = nm->scopes_pcs_begin();
  PcDesc* pcs_end   = nm->scopes_pcs_end();
  if (pcs_begin == NULL || pcs_end <= pcs_begin) return;

  ResourceMark rm;
  Symbol* src_sym = nm->method()->method_holder()->source_file_name();
  const char* fallback_file = (src_sym != NULL) ? src_sym->as_C_string() : "UnknownSource.java";

  // First pass: count valid line entries and payload bytes
  uint64_t nr_entry = 0;
  size_t entries_bytes = 0;
  for (PcDesc* p = pcs_begin; p < pcs_end; p++) {
    if (p->scope_decode_offset() <= 0) continue;
    address pc = p->real_pc(nm);
    if (pc < nm->insts_begin() || pc >= nm->insts_end()) continue;
    ScopeDesc sd(nm, p->scope_decode_offset(), p->obj_decode_offset(), p->should_reexecute(), p->return_oop());
    if (sd.method() == NULL) continue;
    int line = sd.method()->line_number_from_bci(sd.bci());
    if (line <= 0) continue;
    Symbol* s = sd.method()->method_holder()->source_file_name();
    const char* fname = (s != NULL) ? s->as_C_string() : fallback_file;
    nr_entry++;
    entries_bytes += sizeof(PerfJitDebugEntryFixed) + strlen(fname) + 1;
  }

  if (nr_entry == 0) return;

  PerfJitDebugInfoHeader hdr;
  hdr.prefix.id         = PERF_JIT_CODE_DEBUG_INFO;
  hdr.prefix.total_size = (uint32_t)(sizeof(PerfJitDebugInfoHeader) + entries_bytes);
  hdr.prefix.timestamp  = monotonic_ns();
  hdr.code_addr         = (uint64_t)(uintptr_t)nm->insts_begin();
  hdr.nr_entry          = nr_entry;

  if (!write_all(&hdr, sizeof(hdr))) return;

  for (PcDesc* p = pcs_begin; p < pcs_end; p++) {
    if (p->scope_decode_offset() <= 0) continue;
    address pc = p->real_pc(nm);
    if (pc < nm->insts_begin() || pc >= nm->insts_end()) continue;
    ScopeDesc sd(nm, p->scope_decode_offset(), p->obj_decode_offset(), p->should_reexecute(), p->return_oop());
    if (sd.method() == NULL) continue;
    int line = sd.method()->line_number_from_bci(sd.bci());
    if (line <= 0) continue;
    Symbol* s = sd.method()->method_holder()->source_file_name();
    const char* fname = (s != NULL) ? s->as_C_string() : fallback_file;

    PerfJitDebugEntryFixed fixed;
    fixed.addr    = (uint64_t)(uintptr_t)pc;
    fixed.lineno  = (int32_t)line;
    fixed.discrim = 0;
    write_all(&fixed, sizeof(fixed));
    write_all(fname, strlen(fname) + 1);
  }
}

void PerfJitDump::dump_existing_code_blobs(outputStream* st) {
  uint32_t tid = current_tid();
  MutexLockerEx mu_jd(PerfJitDump_lock, Mutex::_no_safepoint_check_flag);
  MutexLockerEx mu_cc(CodeCache_lock, Mutex::_no_safepoint_check_flag);

  for (int idx = 1; ; idx++) {
    StubCodeDesc* d = StubCodeDesc::desc_for_index(idx);
    if (d == NULL) break;
    if (d->begin() != NULL && d->end() != NULL && d->size_in_bytes() > 0) {
      char buf[256];
      jio_snprintf(buf, sizeof(buf), "%s::%s", d->group(), d->name());
      write_code_load_locked(buf, d->begin(), (size_t)d->size_in_bytes(), tid);
    }
  }

  for (CodeBlob* cb = CodeCache::first(); cb != NULL; cb = CodeCache::next(cb)) {
    if (cb == NULL || !cb->is_alive()) continue;
    if (cb->is_nmethod()) {
      nmethod* nm = (nmethod*)cb;
      if (nm->method() != NULL) {
        ResourceMark rm;
        const char* mname = nm->method()->name_and_sig_as_C_string();
        write_debug_info_locked(nm);
        write_code_load_locked(mname, nm->insts_begin(), (size_t)nm->insts_size(), tid);
      }
    } else if (!cb->is_buffer_blob() || cb->is_adapter_blob() || cb->is_vtable_blob()) {
      write_code_load_locked(cb->name(), cb->code_begin(), (size_t)cb->code_size(), tid);
    }
  }
}

bool PerfJitDump::start(const char* dir, outputStream* st) {
  if (OrderAccess::load_acquire(&_active) != 0) {
    if (st != NULL) {
      st->print_cr("PerfJitDump is already active: %s", _dump_path);
    }
    return true;
  }

  if (FLAG_IS_DEFAULT(DebugNonSafepoints)) {
    FLAG_SET_ERGO(bool, DebugNonSafepoints, true);
  }

  const char* base_dir = (dir != NULL && dir[0] != '\0') ? dir : PerfJitDumpDir;
  if (base_dir == NULL || base_dir[0] == '\0') {
    base_dir = "/tmp";
  }

  (void)::mkdir(base_dir, 0777);

  int pid = os::current_process_id();
  {
    MutexLockerEx mu(PerfJitDump_lock, Mutex::_no_safepoint_check_flag);
    if (_active != 0) {
      if (st != NULL) st->print_cr("PerfJitDump is already active: %s", _dump_path);
      return true;
    }

    jio_snprintf(_dump_path, sizeof(_dump_path), "%s/jit-%d.dump", base_dir, pid);
    int fd = ::open(_dump_path, O_CREAT | O_TRUNC | O_RDWR, 0666);
    if (fd < 0) {
      if (st != NULL) {
        st->print_cr("Warning: Failed to open %s for PerfJitDump (errno=%d)", _dump_path, errno);
      }
      return false;
    }

    size_t page_sz = (size_t)os::vm_page_size();
    // Map a PROT_READ | PROT_EXEC marker page so `perf record -k 1` records an
    // MMAP2 event pointing to jit-<pid>.dump for `perf inject --jit`.
    void* marker = ::mmap(NULL, page_sz, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0);
    if (marker == MAP_FAILED) {
      marker = NULL;
    }

    _fd          = fd;
    _marker_addr = marker;
    _marker_size = (marker != NULL) ? page_sz : 0;
    _code_index  = 0;

    PerfJitHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic      = PERF_JITHEADER_MAGIC;
    hdr.version    = PERF_JITHEADER_VERSION;
    hdr.total_size = sizeof(PerfJitHeader);
    hdr.elf_mach   = current_elf_mach();
    hdr.pad1       = 0;
    hdr.pid        = (uint32_t)pid;
    hdr.timestamp  = monotonic_ns();
    hdr.flags      = 0;

    if (!write_all(&hdr, sizeof(hdr))) {
      if (_marker_addr != NULL) {
        ::munmap(_marker_addr, _marker_size);
        _marker_addr = NULL;
        _marker_size = 0;
      }
      ::close(_fd);
      _fd = -1;
      return false;
    }

    OrderAccess::release_store(&_active, 1);
  }

  dump_existing_code_blobs(st);
  if (st != NULL) {
    st->print_cr("PerfJitDump active: %s (marker=%s, use `perf record -k 1` then `perf inject --jit`)",
                 _dump_path, _marker_addr != NULL ? "PROT_EXEC_MMAP" : "NONE");
  }
  return true;
}

void PerfJitDump::initialize_if_enabled() {
  if (::PerfJitDump) {
    start(PerfJitDumpDir, tty);
  }
}

void PerfJitDump::record_nmethod(nmethod* nm) {
  if (OrderAccess::load_acquire(&_active) == 0 || nm == NULL || nm->method() == NULL) {
    return;
  }
  uint32_t tid = current_tid();
  ResourceMark rm;
  const char* mname = nm->method()->name_and_sig_as_C_string();
  MutexLockerEx mu(PerfJitDump_lock, Mutex::_no_safepoint_check_flag);
  if (_active != 0 && _fd >= 0) {
    write_debug_info_locked(nm);
    write_code_load_locked(mname, nm->insts_begin(), (size_t)nm->insts_size(), tid);
  }
}

void PerfJitDump::record_code_blob(const char* name, address code_begin, size_t code_size) {
  if (OrderAccess::load_acquire(&_active) == 0) return;
  uint32_t tid = current_tid();
  MutexLockerEx mu(PerfJitDump_lock, Mutex::_no_safepoint_check_flag);
  if (_active != 0 && _fd >= 0) {
    write_code_load_locked(name, code_begin, code_size, tid);
  }
}

void PerfJitDump::close() {
  if (OrderAccess::load_acquire(&_active) == 0) return;
  MutexLockerEx mu(PerfJitDump_lock, Mutex::_no_safepoint_check_flag);
  if (_active == 0) return;
  OrderAccess::release_store(&_active, 0);

  if (_fd >= 0) {
    PerfJitPrefix close_rec;
    close_rec.id         = PERF_JIT_CODE_CLOSE;
    close_rec.total_size = sizeof(PerfJitPrefix);
    close_rec.timestamp  = monotonic_ns();
    write_all(&close_rec, sizeof(close_rec));
    ::close(_fd);
    _fd = -1;
  }
  if (_marker_addr != NULL) {
    ::munmap(_marker_addr, _marker_size);
    _marker_addr = NULL;
    _marker_size = 0;
  }
}

#else // !LINUX

julong PerfJitDump::monotonic_ns() { return (julong)os::javaTimeNanos(); }
bool PerfJitDump::write_all(const void*, size_t) { return false; }
void PerfJitDump::write_code_load_locked(const char*, address, size_t, uint32_t) {}
void PerfJitDump::write_debug_info_locked(nmethod*) {}
void PerfJitDump::dump_existing_code_blobs(outputStream*) {}
void PerfJitDump::initialize_if_enabled() {}
bool PerfJitDump::start(const char*, outputStream* st) {
  if (st != NULL) st->print_cr("PerfJitDump is only supported on Linux.");
  return false;
}
void PerfJitDump::record_nmethod(nmethod*) {}
void PerfJitDump::record_code_blob(const char*, address, size_t) {}
void PerfJitDump::close() {}

#endif // LINUX
