/*
 * Copyright (c) 2014, 2026, Oracle and/or its affiliates. All rights reserved.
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
#include "classfile/classFileStream.hpp"
#include "classfile/classListParser.hpp"
#include "classfile/classLoader.hpp"
#include "classfile/classLoaderData.inline.hpp"
#include "classfile/classLoaderExt.hpp"
#include "classfile/dictionary.hpp"
#include "classfile/javaClasses.hpp"
#include "classfile/sharedClassUtil.hpp"
#include "classfile/symbolTable.hpp"
#include "classfile/systemDictionary.hpp"
#include "classfile/systemDictionaryShared.hpp"
#include "classfile/vmSymbols.hpp"
#include "memory/allocation.inline.hpp"
#include "memory/filemap.hpp"
#include "memory/metadataFactory.hpp"
#include "memory/metaspaceShared.hpp"
#include "memory/oopFactory.hpp"
#include "memory/resourceArea.hpp"
#include "oops/instanceKlass.hpp"
#include "oops/objArrayKlass.hpp"
#include "oops/objArrayOop.hpp"
#include "oops/oop.inline.hpp"
#include "oops/typeArrayOop.hpp"
#include "runtime/arguments.hpp"
#include "runtime/atomic.inline.hpp"
#include "runtime/handles.inline.hpp"
#include "runtime/javaCalls.hpp"
#include "runtime/mutexLocker.hpp"
#include "runtime/orderAccess.inline.hpp"
#include "runtime/os.hpp"
#include "runtime/synchronizer.hpp"
#include "utilities/growableArray.hpp"
#include "utilities/ostream.hpp"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#ifndef _WINDOWS
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#if INCLUDE_CDS

oop SystemDictionaryShared::_shared_protection_domains = NULL;
oop SystemDictionaryShared::_shared_jar_urls           = NULL;
oop SystemDictionaryShared::_shared_jar_manifests      = NULL;

UnregisteredClassArchiveEntry** SystemDictionaryShared::_unregistered_buckets = NULL;
int SystemDictionaryShared::_unregistered_bucket_count = 0;

namespace {

struct DumpClassMeta : public CHeapObj<mtClass> {
  InstanceKlass*          _ik;
  jint                    _id;
  jint                    _clsfile_size;
  jint                    _clsfile_crc32;
  bool                    _is_unregistered;
  GrowableArray<Symbol*>* _verifier_deps; // alternating (from_name, target_name)
  Array<Symbol*>*         _archived_constraints;

  DumpClassMeta(InstanceKlass* ik, bool is_unregistered)
    : _ik(ik),
      _id(-1),
      _clsfile_size(0),
      _clsfile_crc32(0),
      _is_unregistered(is_unregistered),
      _verifier_deps(NULL),
      _archived_constraints(NULL) {}
};

static GrowableArray<DumpClassMeta*>* _dump_class_metas = NULL;
static GrowableArray<DumpClassMeta*>* _dump_unregistered_metas = NULL;

static DumpClassMeta* get_or_create_dump_meta(InstanceKlass* ik, bool is_unregistered) {
  if (_dump_class_metas == NULL) {
    _dump_class_metas = new (ResourceObj::C_HEAP, mtClass) GrowableArray<DumpClassMeta*>(512, true);
  }
  for (int i = 0; i < _dump_class_metas->length(); i++) {
    DumpClassMeta* m = _dump_class_metas->at(i);
    if (m->_ik == ik) {
      if (is_unregistered && !m->_is_unregistered) {
        m->_is_unregistered = true;
      }
      return m;
    }
  }
  DumpClassMeta* m = new DumpClassMeta(ik, is_unregistered);
  _dump_class_metas->append(m);
  if (is_unregistered) {
    if (_dump_unregistered_metas == NULL) {
      _dump_unregistered_metas = new (ResourceObj::C_HEAP, mtClass) GrowableArray<DumpClassMeta*>(64, true);
    }
    _dump_unregistered_metas->append(m);
  }
  return m;
}

static DumpClassMeta* find_dump_meta(InstanceKlass* ik) {
  if (_dump_class_metas == NULL) {
    return NULL;
  }
  for (int i = 0; i < _dump_class_metas->length(); i++) {
    DumpClassMeta* m = _dump_class_metas->at(i);
    if (m->_ik == ik) {
      return m;
    }
  }
  return NULL;
}

// Runtime topological recorder for -XX:DumpLoadedClassList (with UseAppCDS) and
// -XX:ArchiveClassesAtExit / -XX:+AutoCreateSharedArchive
struct RecordedKlassEntry : public CHeapObj<mtClass> {
  InstanceKlass* _ik;
  int            _id;
  bool           _is_custom;

  RecordedKlassEntry(InstanceKlass* ik, int id, bool is_custom)
    : _ik(ik), _id(id), _is_custom(is_custom) {}
};

static Mutex*                            _recorder_lock        = NULL;
static GrowableArray<RecordedKlassEntry*>* _recorded_klasses   = NULL;
static int                               _next_recorded_id     = 0;
static FILE*                             _exit_classlist_fp    = NULL;
static char                              _exit_classlist_path[JVM_MAXPATHLEN];
static char                              _exit_custom_dir[JVM_MAXPATHLEN];
static bool                              _exit_custom_dir_made = false;
static int                               _exit_custom_files    = 0;

static void decode_url_escapes_in_place(char* s) {
  char* r = s;
  char* w = s;
  while (*r != '\0') {
    if (r[0] == '%' && r[1] != '\0' && r[2] != '\0') {
      int hi = -1, lo = -1;
      char c1 = r[1], c2 = r[2];
      if (c1 >= '0' && c1 <= '9') hi = c1 - '0';
      else if (c1 >= 'a' && c1 <= 'f') hi = c1 - 'a' + 10;
      else if (c1 >= 'A' && c1 <= 'F') hi = c1 - 'A' + 10;
      if (c2 >= '0' && c2 <= '9') lo = c2 - '0';
      else if (c2 >= 'a' && c2 <= 'f') lo = c2 - 'a' + 10;
      else if (c2 >= 'A' && c2 <= 'F') lo = c2 - 'A' + 10;
      if (hi >= 0 && lo >= 0) {
        *w++ = (char)((hi << 4) | lo);
        r += 3;
        continue;
      }
    }
    *w++ = *r++;
  }
  *w = '\0';
}

static bool extract_local_path_from_source(const char* src, char* out_buf, size_t out_len) {
  if (src == NULL || src[0] == '\0' || strcmp(src, "__JVM_DefineClass__") == 0) {
    return false;
  }
  const char* p = src;
  if (strncmp(p, "jar:", 4) == 0) {
    p += 4;
  }
  if (strncmp(p, "file:", 5) == 0) {
    p += 5;
    while (p[0] == '/' && p[1] == '/') {
      p++;
    }
  }
  size_t len = strlen(p);
  const char* bang = strstr(p, "!/");
  if (bang != NULL) {
    len = (size_t)(bang - p);
  }
  if (len == 0 || len >= out_len) {
    return false;
  }
  memcpy(out_buf, p, len);
  out_buf[len] = '\0';
  decode_url_escapes_in_place(out_buf);
  return true;
}

static RecordedKlassEntry* find_recorded_locked(InstanceKlass* ik) {
  if (_recorded_klasses == NULL) {
    return NULL;
  }
  for (int i = 0; i < _recorded_klasses->length(); i++) {
    RecordedKlassEntry* e = _recorded_klasses->at(i);
    if (e->_ik == ik) {
      return e;
    }
  }
  return NULL;
}

static bool should_record_extended_classlist() {
  if (DumpSharedSpaces) {
    return false;
  }
  if (SharedClassUtil::should_dump_archive_at_exit()) {
    return true;
  }
  if (DumpLoadedClassList != NULL && UseAppCDS) {
    return true;
  }
  return false;
}

static bool ensure_exit_recorder_initialized_locked() {
  if (_recorded_klasses == NULL) {
    _recorded_klasses = new (ResourceObj::C_HEAP, mtClass) GrowableArray<RecordedKlassEntry*>(1024, true);
  }
  if (SharedClassUtil::should_dump_archive_at_exit() && _exit_classlist_fp == NULL) {
    int pid = os::current_process_id();
    jio_snprintf(_exit_classlist_path, sizeof(_exit_classlist_path),
                 "/tmp/appcds_list_%d.classlist", pid);
    jio_snprintf(_exit_custom_dir, sizeof(_exit_custom_dir),
                 "/tmp/appcds_custom_%d", pid);
    _exit_classlist_fp = fopen(_exit_classlist_path, "w");
    if (_exit_classlist_fp == NULL) {
      return false;
    }
  }
  return true;
}

static void emit_classlist_line_locked(const char* line) {
  if (_exit_classlist_fp != NULL) {
    fprintf(_exit_classlist_fp, "%s\n", line);
    fflush(_exit_classlist_fp);
  }
  if (DumpLoadedClassList != NULL && UseAppCDS && classlist_file != NULL && classlist_file->is_open()) {
    classlist_file->print_cr("%s", line);
    classlist_file->flush();
  }
}

static bool is_builtin_loader_oop(oop loader) {
  if (loader == NULL) {
    return true;
  }
  Symbol* nm = loader->klass()->name();
  return (nm == vmSymbols::sun_misc_Launcher_ExtClassLoader() ||
          nm == vmSymbols::sun_misc_Launcher_AppClassLoader());
}

static RecordedKlassEntry* record_builtin_recursive_locked(InstanceKlass* ik) {
  if (ik == NULL) {
    return NULL;
  }
  RecordedKlassEntry* existing = find_recorded_locked(ik);
  if (existing != NULL) {
    return existing;
  }
  // Skip VM anonymous classes (e.g. LambdaForm / $$Lambda$) and dynamic proxies
  if (ik->is_anonymous()) {
    return NULL;
  }
  oop loader = ik->class_loader();
  if (!is_builtin_loader_oop(loader)) {
    return NULL;
  }

  // Ensure superclass and local interfaces are recorded first
  InstanceKlass* sup = ik->java_super();
  if (sup != NULL) {
    if (record_builtin_recursive_locked(sup) == NULL) {
      return NULL;
    }
  }
  Array<Klass*>* ifaces = ik->local_interfaces();
  if (ifaces != NULL) {
    for (int i = 0; i < ifaces->length(); i++) {
      InstanceKlass* ifk = InstanceKlass::cast(ifaces->at(i));
      if (record_builtin_recursive_locked(ifk) == NULL) {
        return NULL;
      }
    }
  }

  int id = ++_next_recorded_id;
  RecordedKlassEntry* rec = new RecordedKlassEntry(ik, id, false);
  _recorded_klasses->append(rec);

  ResourceMark rm;
  char line[4096];
  jio_snprintf(line, sizeof(line), "%s id: %d", ik->name()->as_C_string(), id);
  emit_classlist_line_locked(line);
  return rec;
}

} // anonymous namespace

unsigned int SystemDictionaryShared::utf8_hash(const Symbol* sym) {
  unsigned int h = 2166136261u;
  const u1* p = (const u1*)sym->bytes();
  int len = sym->utf8_length();
  for (int i = 0; i < len; i++) {
    h ^= (unsigned int)p[i];
    h *= 16777619u;
  }
  return h;
}

bool SystemDictionaryShared::is_app_class_loader(Handle class_loader) {
  if (class_loader.is_null()) {
    return false;
  }
  return (class_loader->klass()->name() == vmSymbols::sun_misc_Launcher_AppClassLoader());
}

void SystemDictionaryShared::initialize(TRAPS) {
  if (_recorder_lock == NULL) {
    _recorder_lock = new Mutex(Mutex::native, "AppCDSRecorder_lock", true);
  }
  if (UseSharedSpaces && _shared_protection_domains == NULL) {
    int count = SharedClassUtil::app_classpath_end();
    if (count > 0) {
      objArrayOop pds = oopFactory::new_objArray(SystemDictionary::Object_klass(), count, CHECK);
      _shared_protection_domains = pds;
      objArrayOop urls = oopFactory::new_objArray(SystemDictionary::Object_klass(), count, CHECK);
      _shared_jar_urls = urls;
      objArrayOop mans = oopFactory::new_objArray(SystemDictionary::Object_klass(), count, CHECK);
      _shared_jar_manifests = mans;
    }
  }
}

void SystemDictionaryShared::roots_oops_do(OopClosure* blk) {
  blk->do_oop(&_shared_protection_domains);
  blk->do_oop(&_shared_jar_urls);
  blk->do_oop(&_shared_jar_manifests);
}

void SystemDictionaryShared::oops_do(OopClosure* f) {
  f->do_oop(&_shared_protection_domains);
  f->do_oop(&_shared_jar_urls);
  f->do_oop(&_shared_jar_manifests);
}

void SystemDictionaryShared::init_shared_dictionary_entry(Klass* k, DictionaryEntry* entry) {
  SharedDictionaryEntry* sde = (SharedDictionaryEntry*)entry;
  sde->_verifier_constraints = NULL;
  sde->_id = -1;
  sde->_clsfile_size = 0;
  sde->_clsfile_crc32 = 0;
  sde->_claimed = 0;
  if (k != NULL && k->oop_is_instance()) {
    DumpClassMeta* m = find_dump_meta(InstanceKlass::cast(k));
    if (m != NULL) {
      sde->_id = m->_id;
      sde->_clsfile_size = m->_clsfile_size;
      sde->_clsfile_crc32 = m->_clsfile_crc32;
      sde->_verifier_constraints = m->_archived_constraints;
    }
  }
}

bool SystemDictionaryShared::has_dumptime_unregistered_classes() {
  if (_dump_unregistered_metas == NULL) {
    return false;
  }
  for (int i = 0; i < _dump_unregistered_metas->length(); i++) {
    DumpClassMeta* m = _dump_unregistered_metas->at(i);
    if (m->_ik != NULL && !m->_ik->is_in_error_state()) {
      return true;
    }
  }
  return false;
}

void SystemDictionaryShared::record_dumptime_class_file_info(InstanceKlass* ik,
                                                             int clsfile_size,
                                                             int clsfile_crc32) {
  assert(DumpSharedSpaces, "dump time only");
  DumpClassMeta* m = get_or_create_dump_meta(ik, false);
  m->_clsfile_size = clsfile_size;
  m->_clsfile_crc32 = clsfile_crc32;
}

void SystemDictionaryShared::record_dumptime_class_id(InstanceKlass* ik, int id) {
  assert(DumpSharedSpaces, "dump time only");
  DumpClassMeta* m = get_or_create_dump_meta(ik, SharedClassUtil::is_shared_unregistered_class(ik));
  m->_id = id;
}

void SystemDictionaryShared::add_dumptime_unregistered_class(InstanceKlass* ik,
                                                             int id,
                                                             int clsfile_size,
                                                             int clsfile_crc32) {
  assert(DumpSharedSpaces, "dump time only");
  Thread* THREAD = Thread::current();
  instanceKlassHandle h_ik(THREAD, ik);
  {
    MutexLocker mu_r(Compile_lock, THREAD);
    add_to_hierarchy(h_ik, THREAD);
  }
  CLEAR_PENDING_EXCEPTION;
  DumpClassMeta* m = get_or_create_dump_meta(h_ik(), true);
  m->_id = id;
  m->_clsfile_size = clsfile_size;
  m->_clsfile_crc32 = clsfile_crc32;
}

void SystemDictionaryShared::dumptime_classes_do(void f(Klass*)) {
  if (_dump_unregistered_metas == NULL) {
    return;
  }
  for (int i = 0; i < _dump_unregistered_metas->length(); i++) {
    InstanceKlass* ik = _dump_unregistered_metas->at(i)->_ik;
    if (ik != NULL) {
      f(ik);
    }
  }
}

void SystemDictionaryShared::dumptime_classes_do(void f(Klass*, TRAPS), TRAPS) {
  if (_dump_unregistered_metas == NULL) {
    return;
  }
  for (int i = 0; i < _dump_unregistered_metas->length(); i++) {
    InstanceKlass* ik = _dump_unregistered_metas->at(i)->_ik;
    if (ik != NULL) {
      f(ik, CHECK);
    }
  }
}

void SystemDictionaryShared::remove_dumptime_classes_in_error_state() {
  if (_dump_unregistered_metas == NULL) {
    return;
  }
  int write_idx = 0;
  for (int i = 0; i < _dump_unregistered_metas->length(); i++) {
    DumpClassMeta* m = _dump_unregistered_metas->at(i);
    if (m->_ik != NULL && !m->_ik->is_in_error_state()) {
      _dump_unregistered_metas->at_put(write_idx++, m);
    } else {
      m->_ik = NULL;
    }
  }
  _dump_unregistered_metas->trunc_to(write_idx);
}

Klass* SystemDictionaryShared::resolve_for_dump_verification(instanceKlassHandle current_klass,
                                                             Symbol* name,
                                                             TRAPS) {
  assert(DumpSharedSpaces, "dump time only");
  // Check current_klass hierarchy first (essential for unregistered custom super/interfaces)
  for (InstanceKlass* cur = current_klass(); cur != NULL; cur = cur->java_super()) {
    if (cur->name() == name) {
      return cur;
    }
    Array<Klass*>* trans_ifaces = cur->transitive_interfaces();
    if (trans_ifaces != NULL) {
      for (int i = 0; i < trans_ifaces->length(); i++) {
        Klass* ifk = trans_ifaces->at(i);
        if (ifk->name() == name) {
          return ifk;
        }
      }
    }
  }
  if (SharedClassUtil::is_shared_unregistered_class(current_klass()) &&
      _dump_unregistered_metas != NULL) {
    for (int i = _dump_unregistered_metas->length() - 1; i >= 0; i--) {
      InstanceKlass* cand = _dump_unregistered_metas->at(i)->_ik;
      if (cand != NULL && !cand->is_in_error_state() && cand->name() == name) {
        return cand;
      }
    }
  }
  return SystemDictionary::resolve_or_fail(name,
                                           Handle(THREAD, current_klass->class_loader()),
                                           Handle(THREAD, current_klass->protection_domain()),
                                           true, THREAD);
}

void SystemDictionaryShared::add_verification_dependency(Klass* k,
                                                         Symbol* accessor_clsname,
                                                         Symbol* target_clsname) {
  assert(DumpSharedSpaces, "dump time only");
  if (k == NULL || !k->oop_is_instance()) {
    return;
  }
  InstanceKlass* ik = InstanceKlass::cast(k);
  if (SharedClassUtil::is_shared_boot_class(ik)) {
    // Boot classes have invariant boot classpath checked by SharedPathsMiscInfo
    return;
  }
  DumpClassMeta* m = get_or_create_dump_meta(ik, SharedClassUtil::is_shared_unregistered_class(ik));
  if (m->_verifier_deps == NULL) {
    m->_verifier_deps = new (ResourceObj::C_HEAP, mtClass) GrowableArray<Symbol*>(8, true);
  }
  for (int i = 0; i < m->_verifier_deps->length(); i += 2) {
    if (m->_verifier_deps->at(i) == accessor_clsname &&
        m->_verifier_deps->at(i + 1) == target_clsname) {
      return;
    }
  }
  accessor_clsname->increment_refcount();
  target_clsname->increment_refcount();
  m->_verifier_deps->append(accessor_clsname);
  m->_verifier_deps->append(target_clsname);
}

void SystemDictionaryShared::finalize_verification_dependencies() {
  assert(DumpSharedSpaces, "dump time only");
  Thread* THREAD = Thread::current();
  ClassLoaderData* null_cld = ClassLoaderData::the_null_class_loader_data();

  if (_dump_class_metas != NULL) {
    for (int i = 0; i < _dump_class_metas->length(); i++) {
      DumpClassMeta* m = _dump_class_metas->at(i);
      if (m->_ik != NULL && !m->_ik->is_in_error_state() &&
          m->_verifier_deps != NULL && m->_verifier_deps->length() > 0) {
        int len = m->_verifier_deps->length();
        Array<Symbol*>* arr = MetadataFactory::new_array<Symbol*>(
            null_cld, len, (Symbol*)NULL, THREAD);
        guarantee(!HAS_PENDING_EXCEPTION && arr != NULL, "Failed to allocate verifier constraints in RO space");
        for (int j = 0; j < len; j++) {
          arr->at_put(j, m->_verifier_deps->at(j));
        }
        m->_archived_constraints = arr;
      }
    }
  }

  // Attach finalized metadata to all existing DictionaryEntry nodes in SystemDictionary::dictionary()
  Dictionary* dict = dictionary();
  if (dict != NULL) {
    for (int idx = 0; idx < dict->table_size(); idx++) {
      for (DictionaryEntry* p = dict->bucket(idx); p != NULL; p = p->next()) {
        SharedDictionaryEntry* sde = (SharedDictionaryEntry*)p;
        Klass* k = sde->klass();
        sde->_claimed = 0;
        if (k != NULL && k->oop_is_instance()) {
          DumpClassMeta* m = find_dump_meta(InstanceKlass::cast(k));
          if (m != NULL) {
            sde->_id = m->_id;
            sde->_clsfile_size = m->_clsfile_size;
            sde->_clsfile_crc32 = m->_clsfile_crc32;
            sde->_verifier_constraints = m->_archived_constraints;
          }
        }
      }
    }
  }
}

void SystemDictionaryShared::write_extra_archive_data(char** top, char* end) {
  *top = (char*)align_size_up((intptr_t)(*top), (intptr_t)sizeof(intptr_t));
  int valid_count = 0;
  if (_dump_unregistered_metas != NULL) {
    for (int i = 0; i < _dump_unregistered_metas->length(); i++) {
      DumpClassMeta* m = _dump_unregistered_metas->at(i);
      if (m->_ik != NULL && !m->_ik->is_in_error_state()) {
        valid_count++;
      }
    }
  }

  size_t entry_stride = (size_t)align_size_up((intptr_t)sizeof(UnregisteredClassArchiveEntry),
                                              (intptr_t)sizeof(intptr_t));
  size_t header_bytes = 3 * sizeof(intptr_t);
  size_t bucket_bytes = (valid_count > 0) ? (UNREGISTERED_TABLE_SIZE * sizeof(UnregisteredClassArchiveEntry*)) : 0;
  size_t entries_bytes = (size_t)valid_count * entry_stride;

  if (*top + header_bytes + bucket_bytes + entries_bytes > end) {
    report_out_of_shared_space(SharedMiscData);
  }

  intptr_t* hdr = (intptr_t*)(*top);
  hdr[0] = (intptr_t)UNREGISTERED_MAGIC;
  hdr[1] = (intptr_t)UNREGISTERED_TABLE_SIZE;
  hdr[2] = (intptr_t)valid_count;
  *top += header_bytes;

  if (valid_count == 0) {
    return;
  }

  UnregisteredClassArchiveEntry** buckets = (UnregisteredClassArchiveEntry**)(*top);
  memset(buckets, 0, bucket_bytes);
  *top += bucket_bytes;

  UnregisteredClassArchiveEntry** tails[UNREGISTERED_TABLE_SIZE];
  for (int b = 0; b < UNREGISTERED_TABLE_SIZE; b++) {
    tails[b] = &buckets[b];
  }

  for (int i = 0; i < _dump_unregistered_metas->length(); i++) {
    DumpClassMeta* m = _dump_unregistered_metas->at(i);
    if (m->_ik == NULL || m->_ik->is_in_error_state()) {
      continue;
    }
    UnregisteredClassArchiveEntry* ent = (UnregisteredClassArchiveEntry*)(*top);
    *top += entry_stride;
    memset(ent, 0, entry_stride);
    ent->_name = m->_ik->name();
    ent->_ik = m->_ik;
    ent->_verifier_constraints = m->_archived_constraints;
    ent->_next = NULL;
    ent->_id = m->_id;
    ent->_clsfile_size = m->_clsfile_size;
    ent->_clsfile_crc32 = m->_clsfile_crc32;
    ent->_claimed = 0;

    unsigned int b_idx = utf8_hash(ent->_name) % UNREGISTERED_TABLE_SIZE;
    *(tails[b_idx]) = ent;
    tails[b_idx] = &(ent->_next);
  }
}

char* SystemDictionaryShared::read_extra_archive_data(char* buffer) {
  buffer = (char*)align_size_up((intptr_t)buffer, (intptr_t)sizeof(intptr_t));
  intptr_t* hdr = (intptr_t*)buffer;
  intptr_t magic = hdr[0];
  intptr_t num_buckets = hdr[1];
  intptr_t num_entries = hdr[2];
  FileMapInfo::assert_mark(magic == (intptr_t)UNREGISTERED_MAGIC);
  buffer += 3 * sizeof(intptr_t);

  if (num_entries > 0) {
    _unregistered_buckets = (UnregisteredClassArchiveEntry**)buffer;
    _unregistered_bucket_count = (int)num_buckets;
    size_t entry_stride = (size_t)align_size_up((intptr_t)sizeof(UnregisteredClassArchiveEntry),
                                                (intptr_t)sizeof(intptr_t));
    buffer += (size_t)num_buckets * sizeof(UnregisteredClassArchiveEntry*);
    buffer += (size_t)num_entries * entry_stride;
  } else {
    _unregistered_buckets = NULL;
    _unregistered_bucket_count = 0;
  }
  return buffer;
}

Array<Symbol*>* SystemDictionaryShared::find_verifier_constraints(Klass* k) {
  if (k == NULL || !k->oop_is_instance()) {
    return NULL;
  }
  InstanceKlass* ik = InstanceKlass::cast(k);
  if (SharedClassUtil::is_shared_boot_class(ik)) {
    return NULL;
  }
  if (SharedClassUtil::is_shared_unregistered_class(ik)) {
    if (_unregistered_buckets == NULL || _unregistered_bucket_count <= 0) {
      return NULL;
    }
    unsigned int b_idx = utf8_hash(ik->name()) % (unsigned int)_unregistered_bucket_count;
    for (UnregisteredClassArchiveEntry* e = _unregistered_buckets[b_idx]; e != NULL; e = e->_next) {
      if (e->_ik == ik) {
        return e->_verifier_constraints;
      }
    }
    return NULL;
  }
  if (shared_dictionary() != NULL) {
    unsigned int d_hash = shared_dictionary()->compute_hash(ik->name(), NULL);
    int d_index = shared_dictionary()->hash_to_index(d_hash);
    SharedDictionaryEntry* sde =
        (SharedDictionaryEntry*)shared_dictionary()->find_shared_class_entry(d_index, d_hash, ik->name());
    if (sde != NULL && sde->klass() == k) {
      return sde->_verifier_constraints;
    }
  }
  return NULL;
}

bool SystemDictionaryShared::check_verification_dependencies(Klass* k,
                                                             Handle class_loader,
                                                             Handle protection_domain,
                                                             char** message_buffer,
                                                             TRAPS) {
  Array<Symbol*>* constraints = find_verifier_constraints(k);
  if (constraints == NULL || constraints->length() == 0) {
    return true;
  }
  int len = constraints->length();
  for (int i = 0; i < len; i += 2) {
    Symbol* accessor_name = constraints->at(i);
    Symbol* target_name   = constraints->at(i + 1);

    Klass* target_k = SystemDictionary::resolve_or_fail(target_name, class_loader,
                                                        protection_domain, true, CHECK_false);
    KlassHandle h_target(THREAD, target_k);
    Klass* accessor_k = SystemDictionary::resolve_or_fail(accessor_name, class_loader,
                                                          protection_domain, true, CHECK_false);
    if (!InstanceKlass::cast(accessor_k)->is_subclass_of(h_target())) {
      const char* src_str = accessor_name->as_klass_external_name();
      const char* dst_str = target_name->as_klass_external_name();
      size_t msg_len = strlen(src_str) + strlen(dst_str) + 80;
      *message_buffer = NEW_RESOURCE_ARRAY(char, msg_len);
      jio_snprintf(*message_buffer, msg_len,
                   "Bad type on operand stack: '%s' is not assignable to '%s'",
                   src_str, dst_str);
      return false;
    }
  }
  return true;
}

Handle SystemDictionaryShared::get_class_loading_lock(Handle class_loader,
                                                      Symbol* class_name,
                                                      TRAPS) {
  if (class_loader.is_null()) {
    return Handle();
  }
  if (!is_parallelCapable(class_loader)) {
    return class_loader;
  }
  Handle s = java_lang_String::create_from_symbol(class_name, CHECK_NH);
  Handle ext_name = java_lang_String::externalize_classname(s, CHECK_NH);
  JavaValue result(T_OBJECT);
  KlassHandle cl_klass(THREAD, SystemDictionary::ClassLoader_klass());
  JavaCalls::call_virtual(&result,
                          class_loader,
                          cl_klass,
                          vmSymbols::getClassLoadingLock_name(),
                          vmSymbols::string_object_signature(),
                          ext_name,
                          CHECK_NH);
  return Handle(THREAD, (oop)result.get_jobject());
}

Handle SystemDictionaryShared::get_shared_jar_url(int shared_path_index, TRAPS) {
  objArrayHandle urls(THREAD, objArrayOop(_shared_jar_urls));
  if (urls.is_null() || shared_path_index < 0 || shared_path_index >= urls->length()) {
    return Handle();
  }
  oop cached = urls->obj_at(shared_path_index);
  if (cached != NULL) {
    return Handle(THREAD, cached);
  }

  const char* path = SharedClassUtil::runtime_classpath_name(shared_path_index);
  if (path == NULL) {
    return Handle();
  }

  Klass* file_k = SystemDictionary::resolve_or_fail(vmSymbols::java_io_File(), true, CHECK_NH);
  instanceKlassHandle file_ik(THREAD, file_k);
  file_ik->initialize(CHECK_NH);
  Handle file_obj = file_ik->allocate_instance_handle(CHECK_NH);
  Handle path_str = java_lang_String::create_from_str(path, CHECK_NH);

  JavaValue void_res(T_VOID);
  JavaCalls::call_special(&void_res,
                          file_obj,
                          KlassHandle(THREAD, file_ik()),
                          vmSymbols::object_initializer_name(),
                          vmSymbols::string_void_signature(),
                          path_str,
                          CHECK_NH);

  Klass* parse_util_k = SystemDictionary::resolve_or_fail(vmSymbols::sun_net_www_ParseUtil(), true, CHECK_NH);
  instanceKlassHandle parse_util_ik(THREAD, parse_util_k);
  parse_util_ik->initialize(CHECK_NH);

  JavaValue url_res(T_OBJECT);
  JavaCalls::call_static(&url_res,
                         KlassHandle(THREAD, parse_util_ik()),
                         vmSymbols::fileToEncodedURL_name(),
                         vmSymbols::fileToEncodedURL_signature(),
                         file_obj,
                         CHECK_NH);

  Handle url(THREAD, (oop)url_res.get_jobject());
  if (url.not_null()) {
    objArrayOop cur_urls = objArrayOop(_shared_jar_urls);
    cur_urls->obj_at_put(shared_path_index, url());
  }
  return url;
}

Handle SystemDictionaryShared::get_shared_jar_manifest(int shared_path_index, TRAPS) {
  AppCDSSharedClassPathEntry* cpe = SharedClassUtil::shared_classpath(shared_path_index);
  if (cpe == NULL || cpe->manifest_data() == NULL || cpe->manifest_size() <= 0) {
    return Handle();
  }

  objArrayHandle mans(THREAD, objArrayOop(_shared_jar_manifests));
  if (mans.not_null() && shared_path_index >= 0 && shared_path_index < mans->length()) {
    oop cached = mans->obj_at(shared_path_index);
    if (cached != NULL) {
      return Handle(THREAD, cached);
    }
  }

  int sz = cpe->manifest_size();
  typeArrayOop buf_oop = oopFactory::new_byteArray(sz, CHECK_NH);
  typeArrayHandle buf_h(THREAD, buf_oop);
  memcpy(buf_h->byte_at_addr(0), cpe->manifest_data(), (size_t)sz);

  Klass* bais_k = SystemDictionary::resolve_or_fail(vmSymbols::java_io_ByteArrayInputStream(), true, CHECK_NH);
  instanceKlassHandle bais_ik(THREAD, bais_k);
  bais_ik->initialize(CHECK_NH);
  Handle bais_obj = bais_ik->allocate_instance_handle(CHECK_NH);

  JavaValue void_res(T_VOID);
  JavaCalls::call_special(&void_res,
                          bais_obj,
                          KlassHandle(THREAD, bais_ik()),
                          vmSymbols::object_initializer_name(),
                          vmSymbols::byte_array_void_signature(),
                          buf_h,
                          CHECK_NH);

  Klass* man_k = SystemDictionary::resolve_or_fail(vmSymbols::java_util_jar_Manifest(), true, CHECK_NH);
  instanceKlassHandle man_ik(THREAD, man_k);
  man_ik->initialize(CHECK_NH);
  Handle man_obj = man_ik->allocate_instance_handle(CHECK_NH);

  JavaCalls::call_special(&void_res,
                          man_obj,
                          KlassHandle(THREAD, man_ik()),
                          vmSymbols::object_initializer_name(),
                          vmSymbols::input_stream_void_signature(),
                          bais_obj,
                          CHECK_NH);

  if (man_obj.not_null() && _shared_jar_manifests != NULL) {
    objArrayOop(_shared_jar_manifests)->obj_at_put(shared_path_index, man_obj());
  }
  return man_obj;
}

Handle SystemDictionaryShared::get_shared_protection_domain(Handle class_loader,
                                                            int shared_path_index,
                                                            Handle url,
                                                            TRAPS) {
  objArrayHandle pds(THREAD, objArrayOop(_shared_protection_domains));
  if (pds.not_null() && shared_path_index >= 0 && shared_path_index < pds->length()) {
    oop cached = pds->obj_at(shared_path_index);
    if (cached != NULL) {
      return Handle(THREAD, cached);
    }
  }

  Klass* cs_k = SystemDictionary::resolve_or_fail(vmSymbols::java_security_CodeSource(), true, CHECK_NH);
  instanceKlassHandle cs_ik(THREAD, cs_k);
  cs_ik->initialize(CHECK_NH);
  Handle cs_obj = cs_ik->allocate_instance_handle(CHECK_NH);

  JavaValue void_res(T_VOID);
  JavaCallArguments cs_args;
  cs_args.push_oop(cs_obj);
  cs_args.push_oop(url);
  cs_args.push_oop(Handle()); // (CodeSigner[])null
  JavaCalls::call_special(&void_res,
                          KlassHandle(THREAD, cs_ik()),
                          vmSymbols::object_initializer_name(),
                          vmSymbols::url_code_signer_array_void_signature(),
                          &cs_args,
                          CHECK_NH);

  Klass* scl_k = SystemDictionary::resolve_or_fail(vmSymbols::java_security_SecureClassLoader(), true, CHECK_NH);
  JavaValue pd_res(T_OBJECT);
  JavaCalls::call_special(&pd_res,
                          class_loader,
                          KlassHandle(THREAD, scl_k),
                          vmSymbols::getProtectionDomain_name(),
                          vmSymbols::getProtectionDomain_signature(),
                          cs_obj,
                          CHECK_NH);

  Handle pd(THREAD, (oop)pd_res.get_jobject());
  if (pd.not_null() && _shared_protection_domains != NULL) {
    objArrayOop(_shared_protection_domains)->obj_at_put(shared_path_index, pd());
  }
  return pd;
}

void SystemDictionaryShared::define_shared_package(Symbol* class_name,
                                                   Handle class_loader,
                                                   Handle manifest,
                                                   Handle url,
                                                   TRAPS) {
  ResourceMark rm(THREAD);
  const char* utf8 = class_name->as_C_string();
  const char* last_slash = strrchr(utf8, '/');
  if (last_slash == NULL) {
    return; // Unnamed package
  }
  size_t pkg_len = (size_t)(last_slash - utf8);
  char* pkg_dot = NEW_RESOURCE_ARRAY(char, pkg_len + 1);
  for (size_t i = 0; i < pkg_len; i++) {
    pkg_dot[i] = (utf8[i] == '/') ? '.' : utf8[i];
  }
  pkg_dot[pkg_len] = '\0';

  Handle pkg_str = java_lang_String::create_from_str(pkg_dot, CHECK);
  Klass* ucl_k = SystemDictionary::resolve_or_fail(vmSymbols::java_net_URLClassLoader(), true, CHECK);

  JavaValue void_res(T_VOID);
  JavaCallArguments args;
  args.push_oop(class_loader);
  args.push_oop(pkg_str);
  args.push_oop(manifest);
  args.push_oop(url);
  JavaCalls::call_special(&void_res,
                          KlassHandle(THREAD, ucl_k),
                          vmSymbols::definePackageInternal_name(),
                          vmSymbols::definePackageInternal_signature(),
                          &args,
                          CHECK);
}

instanceKlassHandle SystemDictionaryShared::find_or_load_shared_class(Symbol* class_name,
                                                                      Handle class_loader,
                                                                      TRAPS) {
  instanceKlassHandle nh;
  if (!UseSharedSpaces || !UseAppCDS || shared_dictionary() == NULL || class_loader.is_null()) {
    return nh;
  }

  bool is_ext = is_ext_class_loader(class_loader);
  bool is_app = !is_ext && is_app_class_loader(class_loader);
  if (!is_ext && !is_app) {
    return nh;
  }

  unsigned int sd_hash = shared_dictionary()->compute_hash(class_name, NULL);
  int sd_index = shared_dictionary()->hash_to_index(sd_hash);
  SharedDictionaryEntry* ent =
      (SharedDictionaryEntry*)shared_dictionary()->find_shared_class_entry(sd_index, sd_hash, class_name);
  if (ent == NULL) {
    return nh;
  }

  Klass* k = ent->klass();
  if (is_ext && !SharedClassUtil::is_shared_ext_class(k)) {
    return nh;
  }
  if (is_app && !SharedClassUtil::is_shared_app_class(k)) {
    return nh;
  }
  if (is_app && SharedClassUtil::is_shadowed_by_runtime_dir(class_name)) {
    return nh;
  }

  Handle lock_obj = get_class_loading_lock(class_loader, class_name, CHECK_(nh));
  ObjectLocker ol(lock_obj, THREAD, lock_obj.not_null());

  ClassLoaderData* loader_data = register_loader(class_loader, CHECK_(nh));
  {
    MutexLocker mu(SystemDictionary_lock, THREAD);
    unsigned int d_hash = dictionary()->compute_hash(class_name, loader_data);
    int d_index = dictionary()->hash_to_index(d_hash);
    Klass* already = find_class(d_index, d_hash, class_name, loader_data);
    if (already != NULL) {
      return instanceKlassHandle(THREAD, already);
    }
  }

  if (ent->_claimed != 0 || Atomic::cmpxchg(1, &ent->_claimed, 0) != 0) {
    return nh;
  }

  int cp_idx = k->shared_classpath_index();
  Handle url = get_shared_jar_url(cp_idx, THREAD);
  if (HAS_PENDING_EXCEPTION) {
    OrderAccess::release_store(&ent->_claimed, 0);
    return nh;
  }
  Handle manifest = get_shared_jar_manifest(cp_idx, THREAD);
  if (HAS_PENDING_EXCEPTION) {
    OrderAccess::release_store(&ent->_claimed, 0);
    return nh;
  }
  define_shared_package(class_name, class_loader, manifest, url, THREAD);
  if (HAS_PENDING_EXCEPTION) {
    OrderAccess::release_store(&ent->_claimed, 0);
    return nh;
  }
  Handle pd = get_shared_protection_domain(class_loader, cp_idx, url, THREAD);
  if (HAS_PENDING_EXCEPTION) {
    OrderAccess::release_store(&ent->_claimed, 0);
    return nh;
  }

  instanceKlassHandle ik(THREAD, k);
  instanceKlassHandle loaded = load_shared_class(ik, class_loader, pd, THREAD);
  if (HAS_PENDING_EXCEPTION || loaded.is_null()) {
    if (ik->class_loader_data() == NULL) {
      OrderAccess::release_store(&ent->_claimed, 0);
    }
    return nh;
  }

  if (is_parallelCapable(class_loader)) {
    loaded = find_or_define_instance_class(class_name, class_loader, loaded, CHECK_(nh));
  } else {
    define_instance_class(loaded, CHECK_(nh));
  }
  return loaded;
}

Symbol* SystemDictionaryShared::peek_class_name_from_stream(const ClassFileStream* cfs) {
  if (cfs == NULL) {
    return NULL;
  }
  const u1* buf = cfs->buffer();
  int len = cfs->length();
  if (buf == NULL || len < 16) {
    return NULL;
  }
  // Magic 0xCAFEBABE
  if (buf[0] != 0xCA || buf[1] != 0xFE || buf[2] != 0xBA || buf[3] != 0xBE) {
    return NULL;
  }
  int cp_count = ((int)buf[8] << 8) | (int)buf[9];
  if (cp_count < 2 || cp_count > 65535) {
    return NULL;
  }

  ResourceMark rm;
  int* offsets = NEW_RESOURCE_ARRAY(int, cp_count);
  memset(offsets, 0, (size_t)cp_count * sizeof(int));

  int pos = 10;
  for (int i = 1; i < cp_count; i++) {
    if (pos >= len) {
      return NULL;
    }
    offsets[i] = pos;
    u1 tag = buf[pos++];
    switch (tag) {
      case JVM_CONSTANT_Utf8: {
        if (pos + 2 > len) return NULL;
        int ulen = ((int)buf[pos] << 8) | (int)buf[pos + 1];
        pos += 2 + ulen;
        break;
      }
      case JVM_CONSTANT_Integer:
      case JVM_CONSTANT_Float:
      case JVM_CONSTANT_Fieldref:
      case JVM_CONSTANT_Methodref:
      case JVM_CONSTANT_InterfaceMethodref:
      case JVM_CONSTANT_NameAndType:
      case JVM_CONSTANT_InvokeDynamic:
        pos += 4;
        break;
      case JVM_CONSTANT_Long:
      case JVM_CONSTANT_Double:
        pos += 8;
        i++;
        break;
      case JVM_CONSTANT_Class:
      case JVM_CONSTANT_String:
      case JVM_CONSTANT_MethodType:
        pos += 2;
        break;
      case JVM_CONSTANT_MethodHandle:
        pos += 3;
        break;
      default:
        return NULL;
    }
    if (pos > len) {
      return NULL;
    }
  }

  // access_flags(2), this_class(2)
  if (pos + 4 > len) {
    return NULL;
  }
  int this_cls_idx = ((int)buf[pos + 2] << 8) | (int)buf[pos + 3];
  if (this_cls_idx <= 0 || this_cls_idx >= cp_count) {
    return NULL;
  }
  int cls_pos = offsets[this_cls_idx];
  if (cls_pos <= 0 || cls_pos + 3 > len || buf[cls_pos] != JVM_CONSTANT_Class) {
    return NULL;
  }
  int name_idx = ((int)buf[cls_pos + 1] << 8) | (int)buf[cls_pos + 2];
  if (name_idx <= 0 || name_idx >= cp_count) {
    return NULL;
  }
  int utf_pos = offsets[name_idx];
  if (utf_pos <= 0 || utf_pos + 3 > len || buf[utf_pos] != JVM_CONSTANT_Utf8) {
    return NULL;
  }
  int utf_len = ((int)buf[utf_pos + 1] << 8) | (int)buf[utf_pos + 2];
  if (utf_pos + 3 + utf_len > len) {
    return NULL;
  }

  unsigned int dummy_hash = 0;
  return SymbolTable::lookup_only((const char*)(buf + utf_pos + 3), utf_len, dummy_hash);
}

instanceKlassHandle SystemDictionaryShared::lookup_from_stream(Symbol* class_name,
                                                               Handle class_loader,
                                                               Handle protection_domain,
                                                               const ClassFileStream* cfs,
                                                               bool verify,
                                                               TRAPS) {
  instanceKlassHandle nh;
  if (!UseSharedSpaces || !UseAppCDS || _unregistered_buckets == NULL ||
      _unregistered_bucket_count <= 0 || cfs == NULL || class_loader.is_null()) {
    return nh;
  }
  if (is_ext_class_loader(class_loader) || is_app_class_loader(class_loader)) {
    return nh;
  }

  Symbol* target_name = class_name;
  if (target_name == NULL) {
    target_name = peek_class_name_from_stream(cfs);
    if (target_name == NULL) {
      return nh;
    }
  }

  int stream_len = cfs->length();
  unsigned int b_idx = utf8_hash(target_name) % (unsigned int)_unregistered_bucket_count;

  bool crc_computed = false;
  jint stream_crc = 0;

  ClassLoaderData* loader_data = ClassLoaderData::class_loader_data_or_null(class_loader());

  for (UnregisteredClassArchiveEntry* e = _unregistered_buckets[b_idx]; e != NULL; e = e->_next) {
    if (e->_claimed != 0 || e->_clsfile_size != stream_len || e->_name != target_name) {
      continue;
    }
    if (!crc_computed) {
      stream_crc = ClassLoader::crc32(0, (const char*)cfs->buffer(), stream_len);
      crc_computed = true;
    }
    if (e->_clsfile_crc32 != stream_crc) {
      continue;
    }
    if (Atomic::cmpxchg(1, &e->_claimed, 0) != 0) {
      continue;
    }

    // If this custom loader ALREADY defined target_name, unclaim and let standard path throw LinkageError
    if (loader_data != NULL) {
      MutexLocker mu(SystemDictionary_lock, THREAD);
      unsigned int d_hash = dictionary()->compute_hash(target_name, loader_data);
      int d_index = dictionary()->hash_to_index(d_hash);
      if (find_class(d_index, d_hash, target_name, loader_data) != NULL) {
        OrderAccess::release_store(&e->_claimed, 0);
        return nh;
      }
    }

    instanceKlassHandle ik(THREAD, e->_ik);
    instanceKlassHandle loaded = load_shared_class(ik, class_loader, protection_domain, THREAD);
    if (HAS_PENDING_EXCEPTION) {
      if (ik->class_loader_data() == NULL) {
        OrderAccess::release_store(&e->_claimed, 0);
      }
      return nh;
    }
    if (loaded.is_null()) {
      // Superclass or interface mismatch at runtime; unclaim if untouched and fall back to parser
      if (ik->class_loader_data() == NULL) {
        OrderAccess::release_store(&e->_claimed, 0);
      }
      return nh;
    }

    if (is_parallelCapable(class_loader)) {
      loaded = find_or_define_instance_class(target_name, class_loader, loaded, CHECK_(nh));
    } else {
      define_instance_class(loaded, CHECK_(nh));
    }

    record_defined_from_stream(loaded(), class_loader, cfs);
    return loaded;
  }

  return nh;
}

void SystemDictionaryShared::record_boot_class_load(InstanceKlass* ik) {
  if (!should_record_extended_classlist() || ik == NULL || _recorder_lock == NULL) {
    return;
  }
  MutexLockerEx ml(_recorder_lock, Mutex::_no_safepoint_check_flag);
  if (!ensure_exit_recorder_initialized_locked()) {
    return;
  }
  record_builtin_recursive_locked(ik);
}

void SystemDictionaryShared::record_shared_class_load(InstanceKlass* ik,
                                                      ClassLoaderData* loader_data) {
  if (!should_record_extended_classlist() || ik == NULL || _recorder_lock == NULL) {
    return;
  }
  oop loader = (loader_data == NULL) ? (oop)NULL : loader_data->class_loader();
  if (!is_builtin_loader_oop(loader)) {
    return;
  }
  MutexLockerEx ml(_recorder_lock, Mutex::_no_safepoint_check_flag);
  if (!ensure_exit_recorder_initialized_locked()) {
    return;
  }
  record_builtin_recursive_locked(ik);
}

void SystemDictionaryShared::record_defined_from_stream(InstanceKlass* ik,
                                                        Handle class_loader,
                                                        const ClassFileStream* cfs) {
  if (!should_record_extended_classlist() || ik == NULL || cfs == NULL || _recorder_lock == NULL) {
    return;
  }
  if (ik->is_anonymous()) {
    return;
  }
  // Never archive java/* in non-boot loaders or synthetic reflection/JFR proxy classes
  ResourceMark rm;
  const char* cname = ik->name()->as_C_string();
  if (strncmp(cname, "sun/reflect/Generated", 21) == 0 ||
      strncmp(cname, "com/sun/proxy/$Proxy", 20) == 0) {
    return;
  }

  oop loader = class_loader();
  if (loader == NULL) {
    // e.g. JfrEventHandlerProxy defined via resolve_from_stream with NULL loader
    return;
  }

  MutexLockerEx ml(_recorder_lock, Mutex::_no_safepoint_check_flag);
  if (!ensure_exit_recorder_initialized_locked()) {
    return;
  }
  if (find_recorded_locked(ik) != NULL) {
    return;
  }

  if (is_builtin_loader_oop(loader)) {
    // Built-in ExtClassLoader or AppClassLoader: only record if loaded from a regular JAR/ZIP file
    char local_path[JVM_MAXPATHLEN];
    if (!extract_local_path_from_source(cfs->source(), local_path, sizeof(local_path))) {
      return;
    }
    struct stat st;
    if (os::stat(local_path, &st) != 0 || (st.st_mode & S_IFREG) != S_IFREG) {
      return;
    }
    record_builtin_recursive_locked(ik);
    return;
  }

  // Custom ClassLoader (UNREGISTERED): ensure super and all local interfaces are already recorded
  if (strncmp(cname, "java/", 5) == 0) {
    return;
  }
  InstanceKlass* sup = ik->java_super();
  if (sup == NULL) {
    return;
  }
  RecordedKlassEntry* sup_rec = find_recorded_locked(sup);
  if (sup_rec == NULL) {
    sup_rec = record_builtin_recursive_locked(sup);
    if (sup_rec == NULL) {
      return;
    }
  }

  Array<Klass*>* ifaces = ik->local_interfaces();
  int num_ifaces = (ifaces == NULL) ? 0 : ifaces->length();
  int iface_ids[256];
  if (num_ifaces > 256) {
    return;
  }
  for (int i = 0; i < num_ifaces; i++) {
    InstanceKlass* ifk = InstanceKlass::cast(ifaces->at(i));
    RecordedKlassEntry* if_rec = find_recorded_locked(ifk);
    if (if_rec == NULL) {
      if_rec = record_builtin_recursive_locked(ifk);
      if (if_rec == NULL) {
        return;
      }
    }
    iface_ids[i] = if_rec->_id;
  }

  char source_spec[JVM_MAXPATHLEN];
  bool have_source = false;

  if (SharedClassUtil::should_dump_archive_at_exit()) {
    if (!_exit_custom_dir_made) {
#ifdef _WINDOWS
      _mkdir(_exit_custom_dir);
#else
      ::mkdir(_exit_custom_dir, 0700);
#endif
      _exit_custom_dir_made = true;
    }
    int file_idx = ++_exit_custom_files;
    jio_snprintf(source_spec, sizeof(source_spec),
                 "%s%scls_%d.class", _exit_custom_dir, os::file_separator(), file_idx);
    FILE* cfp = fopen(source_spec, "wb");
    if (cfp != NULL) {
      size_t nw = fwrite(cfs->buffer(), 1, (size_t)cfs->length(), cfp);
      fclose(cfp);
      if (nw == (size_t)cfs->length()) {
        have_source = true;
      } else {
        ::unlink(source_spec);
      }
    }
  } else {
    if (extract_local_path_from_source(cfs->source(), source_spec, sizeof(source_spec))) {
      struct stat st;
      if (os::stat(source_spec, &st) == 0) {
        have_source = true;
      }
    }
  }

  if (!have_source) {
    return;
  }

  int id = ++_next_recorded_id;
  RecordedKlassEntry* rec = new RecordedKlassEntry(ik, id, true);
  _recorded_klasses->append(rec);

  char line[4096];
  int pos = jio_snprintf(line, sizeof(line), "%s id: %d super: %d", cname, id, sup_rec->_id);
  if (pos < 0 || pos >= (int)sizeof(line)) {
    return;
  }
  if (num_ifaces > 0) {
    int n = jio_snprintf(line + pos, sizeof(line) - (size_t)pos, " interfaces:");
    if (n < 0) return;
    pos += n;
    for (int i = 0; i < num_ifaces; i++) {
      n = jio_snprintf(line + pos, sizeof(line) - (size_t)pos, " %d", iface_ids[i]);
      if (n < 0 || pos + n >= (int)sizeof(line)) return;
      pos += n;
    }
  }
  int n = jio_snprintf(line + pos, sizeof(line) - (size_t)pos, " source: %s", source_spec);
  if (n < 0 || pos + n >= (int)sizeof(line)) {
    return;
  }
  emit_classlist_line_locked(line);
}

void SystemDictionaryShared::dump_archive_at_exit() {
  if (!SharedClassUtil::should_dump_archive_at_exit()) {
    return;
  }
  const char* target_jsa = SharedClassUtil::archive_at_exit_path();
  if (target_jsa == NULL || target_jsa[0] == '\0') {
    return;
  }

  if (_recorder_lock != NULL) {
    MutexLockerEx ml(_recorder_lock, Mutex::_no_safepoint_check_flag);
    if (_exit_classlist_fp != NULL) {
      fclose(_exit_classlist_fp);
      _exit_classlist_fp = NULL;
    }
  }

  if (_next_recorded_id <= 0 || _exit_classlist_path[0] == '\0') {
    return;
  }

#ifndef _WINDOWS
  char java_bin[JVM_MAXPATHLEN];
  jio_snprintf(java_bin, sizeof(java_bin), "%s%sbin%sjava",
               Arguments::get_java_home(), os::file_separator(), os::file_separator());
  struct stat jst;
  if (os::stat(java_bin, &jst) != 0) {
    jio_snprintf(java_bin, sizeof(java_bin), "%s%s..%sbin%sjava",
                 Arguments::get_java_home(), os::file_separator(),
                 os::file_separator(), os::file_separator());
  }

  int pid = os::current_process_id();
  char tmp_jsa[JVM_MAXPATHLEN];
  jio_snprintf(tmp_jsa, sizeof(tmp_jsa), "%s.tmp.%d", target_jsa, pid);

  ResourceMark rm;
  GrowableArray<char*> argv(32);
  argv.append(java_bin);
  argv.append((char*)"-Xshare:dump");
  argv.append((char*)"-XX:+UseAppCDS");
  if (IgnoreAppCDSDirCheck) {
    argv.append((char*)"-XX:+IgnoreAppCDSDirCheck");
  }
  argv.append((char*)(AppCDSVerifyJarCRC32 ? "-XX:+AppCDSVerifyJarCRC32" : "-XX:-AppCDSVerifyJarCRC32"));
  argv.append((char*)(UseCompressedOops ? "-XX:+UseCompressedOops" : "-XX:-UseCompressedOops"));
  argv.append((char*)(UseCompressedClassPointers ? "-XX:+UseCompressedClassPointers" : "-XX:-UseCompressedClassPointers"));
  if (!FLAG_IS_DEFAULT(IgnoreUnverifiableClassesDuringDump)) {
    argv.append((char*)"-XX:+UnlockDiagnosticVMOptions");
    argv.append((char*)(IgnoreUnverifiableClassesDuringDump ? "-XX:+IgnoreUnverifiableClassesDuringDump" : "-XX:-IgnoreUnverifiableClassesDuringDump"));
  }

  char obj_align_arg[64];
  jio_snprintf(obj_align_arg, sizeof(obj_align_arg), "-XX:ObjectAlignmentInBytes=%d", (int)ObjectAlignmentInBytes);
  argv.append(obj_align_arg);

  char ccs_arg[64];
  jio_snprintf(ccs_arg, sizeof(ccs_arg), "-XX:CompressedClassSpaceSize=" UINTX_FORMAT, CompressedClassSpaceSize);
  argv.append(ccs_arg);

  char ro_arg[64], rw_arg[64], md_arg[64], mc_arg[64];
  if (!FLAG_IS_DEFAULT(SharedReadOnlySize)) {
    jio_snprintf(ro_arg, sizeof(ro_arg), "-XX:SharedReadOnlySize=" UINTX_FORMAT, SharedReadOnlySize);
    argv.append(ro_arg);
  }
  if (!FLAG_IS_DEFAULT(SharedReadWriteSize)) {
    jio_snprintf(rw_arg, sizeof(rw_arg), "-XX:SharedReadWriteSize=" UINTX_FORMAT, SharedReadWriteSize);
    argv.append(rw_arg);
  }
  if (!FLAG_IS_DEFAULT(SharedMiscDataSize)) {
    jio_snprintf(md_arg, sizeof(md_arg), "-XX:SharedMiscDataSize=" UINTX_FORMAT, SharedMiscDataSize);
    argv.append(md_arg);
  }
  if (!FLAG_IS_DEFAULT(SharedMiscCodeSize)) {
    jio_snprintf(mc_arg, sizeof(mc_arg), "-XX:SharedMiscCodeSize=" UINTX_FORMAT, SharedMiscCodeSize);
    argv.append(mc_arg);
  }

  const char* sys_cp = Arguments::get_sysclasspath();
  char* bcp_arg = NULL;
  if (sys_cp != NULL && sys_cp[0] != '\0') {
    size_t blen = strlen("-Xbootclasspath:") + strlen(sys_cp) + 1;
    bcp_arg = NEW_RESOURCE_ARRAY(char, blen);
    jio_snprintf(bcp_arg, blen, "-Xbootclasspath:%s", sys_cp);
    argv.append(bcp_arg);
  }

  const char* ext_dirs = Arguments::get_ext_dirs();
  char* ext_arg = NULL;
  if (ext_dirs != NULL) {
    size_t elen = strlen("-Djava.ext.dirs=") + strlen(ext_dirs) + 1;
    ext_arg = NEW_RESOURCE_ARRAY(char, elen);
    jio_snprintf(ext_arg, elen, "-Djava.ext.dirs=%s", ext_dirs);
    argv.append(ext_arg);
  }

  const char* end_dirs = Arguments::get_endorsed_dir();
  char* end_arg = NULL;
  if (end_dirs != NULL) {
    size_t dlen = strlen("-Djava.endorsed.dirs=") + strlen(end_dirs) + 1;
    end_arg = NEW_RESOURCE_ARRAY(char, dlen);
    jio_snprintf(end_arg, dlen, "-Djava.endorsed.dirs=%s", end_dirs);
    argv.append(end_arg);
  }

  const char* app_cp = Arguments::get_appclasspath();
  char* cp_arg = NULL;
  if (app_cp != NULL) {
    size_t clen = strlen("-Djava.class.path=") + strlen(app_cp) + 1;
    cp_arg = NEW_RESOURCE_ARRAY(char, clen);
    jio_snprintf(cp_arg, clen, "-Djava.class.path=%s", app_cp);
    argv.append(cp_arg);
  }

  char clist_arg[JVM_MAXPATHLEN + 64];
  jio_snprintf(clist_arg, sizeof(clist_arg), "-XX:SharedClassListFile=%s", _exit_classlist_path);
  argv.append(clist_arg);

  char jsa_arg[JVM_MAXPATHLEN + 64];
  jio_snprintf(jsa_arg, sizeof(jsa_arg), "-XX:SharedArchiveFile=%s", tmp_jsa);
  argv.append(jsa_arg);
  argv.append(NULL);

  if (PrintSharedSpaces || Verbose) {
    tty->print_cr("[AppCDS: Dumping shared archive at exit to %s (%d classes)]",
                  target_jsa, _next_recorded_id);
  }

  pid_t child = ::fork();
  if (child == 0) {
    if (!PrintSharedSpaces && !Verbose) {
      int devnull = ::open("/dev/null", O_WRONLY);
      if (devnull >= 0) {
        ::dup2(devnull, STDOUT_FILENO);
        ::close(devnull);
      }
    }
    ::execv(java_bin, argv.adr_at(0));
    ::_exit(127);
  } else if (child > 0) {
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
      struct stat out_st;
      if (os::stat(tmp_jsa, &out_st) == 0 && out_st.st_size > 0) {
        if (::rename(tmp_jsa, target_jsa) != 0) {
          ::unlink(tmp_jsa);
          warning("AppCDS: Failed to rename temporary archive %s to %s", tmp_jsa, target_jsa);
        } else if (PrintSharedSpaces || Verbose) {
          tty->print_cr("[AppCDS: Successfully wrote shared archive %s (" INT64_FORMAT " bytes)]",
                        target_jsa, (int64_t)out_st.st_size);
        }
      } else {
        ::unlink(tmp_jsa);
      }
    } else {
      ::unlink(tmp_jsa);
      warning("AppCDS: Archive generation at exit failed (status=%d) for %s",
              WIFEXITED(status) ? WEXITSTATUS(status) : -1, target_jsa);
    }
  }

  // Cleanup temporary classlist and captured custom class files
  ::unlink(_exit_classlist_path);
  if (_exit_custom_dir_made) {
    for (int i = 1; i <= _exit_custom_files; i++) {
      char cfile[JVM_MAXPATHLEN];
      jio_snprintf(cfile, sizeof(cfile), "%s%scls_%d.class",
                   _exit_custom_dir, os::file_separator(), i);
      ::unlink(cfile);
    }
    ::rmdir(_exit_custom_dir);
  }
#endif // !_WINDOWS
}

#endif // INCLUDE_CDS
