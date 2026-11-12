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

#ifndef SHARE_VM_CLASSFILE_SYSTEMDICTIONARYSHARED_HPP
#define SHARE_VM_CLASSFILE_SYSTEMDICTIONARYSHARED_HPP

#include "classfile/classFileStream.hpp"
#include "classfile/dictionary.hpp"
#include "classfile/systemDictionary.hpp"
#include "utilities/array.hpp"
#include "utilities/globalDefinitions.hpp"

class SharedDictionaryEntry : public DictionaryEntry {
public:
  Array<Symbol*>* _verifier_constraints;
  jint            _id;
  jint            _clsfile_size;
  jint            _clsfile_crc32;
  volatile jint   _claimed;
};

struct UnregisteredClassArchiveEntry {
  Symbol*                        _name;
  InstanceKlass*                 _ik;
  Array<Symbol*>*                _verifier_constraints;
  UnregisteredClassArchiveEntry* _next;
  jint                           _id;
  jint                           _clsfile_size;
  jint                           _clsfile_crc32;
  volatile jint                  _claimed;
};

class SystemDictionaryShared: public SystemDictionary {
private:
#if INCLUDE_CDS
  enum {
    UNREGISTERED_TABLE_SIZE = 257,
    UNREGISTERED_MAGIC      = 0x554E5247 // 'UNRG'
  };

  static oop _shared_protection_domains;
  static oop _shared_jar_urls;
  static oop _shared_jar_manifests;

  static UnregisteredClassArchiveEntry** _unregistered_buckets;
  static int                             _unregistered_bucket_count;

  static bool is_app_class_loader(Handle class_loader);
  static Handle get_class_loading_lock(Handle class_loader, Symbol* class_name, TRAPS);
  static Handle get_shared_jar_url(int shared_path_index, TRAPS);
  static Handle get_shared_jar_manifest(int shared_path_index, TRAPS);
  static Handle get_shared_protection_domain(Handle class_loader,
                                             int shared_path_index,
                                             Handle url,
                                             TRAPS);
  static void define_shared_package(Symbol* class_name,
                                    Handle class_loader,
                                    Handle manifest,
                                    Handle url,
                                    TRAPS);
  static Array<Symbol*>* find_verifier_constraints(Klass* k);
  static Symbol* peek_class_name_from_stream(const ClassFileStream* cfs);
  static unsigned int utf8_hash(const Symbol* sym);
#endif

public:
  static void initialize(TRAPS) CDS_ONLY(;) NOT_CDS_RETURN;

  static instanceKlassHandle find_or_load_shared_class(Symbol* class_name,
                                                       Handle class_loader,
                                                       TRAPS)
#if INCLUDE_CDS
  ;
#else
  { return instanceKlassHandle(); }
#endif

  static instanceKlassHandle lookup_from_stream(Symbol* class_name,
                                                Handle class_loader,
                                                Handle protection_domain,
                                                const ClassFileStream* cfs,
                                                bool verify,
                                                TRAPS)
#if INCLUDE_CDS
  ;
#else
  { return instanceKlassHandle(); }
#endif

  static void roots_oops_do(OopClosure* blk) CDS_ONLY(;) NOT_CDS_RETURN;
  static void oops_do(OopClosure* f) CDS_ONLY(;) NOT_CDS_RETURN;

  static bool is_sharing_possible(ClassLoaderData* loader_data) {
    oop class_loader = loader_data->class_loader();
    if (class_loader == NULL) {
      return true;
    }
    if (UseAppCDS) {
      return true;
    }
    return false;
  }

  static size_t dictionary_entry_size() {
#if INCLUDE_CDS
    return (size_t)align_size_up((intptr_t)sizeof(SharedDictionaryEntry), (intptr_t)sizeof(intptr_t));
#else
    return sizeof(DictionaryEntry);
#endif
  }

  static void init_shared_dictionary_entry(Klass* k, DictionaryEntry* entry) CDS_ONLY(;) NOT_CDS_RETURN;

  // Dump-time metadata & unregistered custom class support
  static bool has_dumptime_unregistered_classes()
#if INCLUDE_CDS
  ;
#else
  { return false; }
#endif

  static void record_dumptime_class_file_info(InstanceKlass* ik, int clsfile_size, int clsfile_crc32) CDS_ONLY(;) NOT_CDS_RETURN;
  static void record_dumptime_class_id(InstanceKlass* ik, int id) CDS_ONLY(;) NOT_CDS_RETURN;
  static void add_dumptime_unregistered_class(InstanceKlass* ik, int id, int clsfile_size, int clsfile_crc32) CDS_ONLY(;) NOT_CDS_RETURN;

  static void dumptime_classes_do(void f(Klass*)) CDS_ONLY(;) NOT_CDS_RETURN;
  static void dumptime_classes_do(void f(Klass*, TRAPS), TRAPS) CDS_ONLY(;) NOT_CDS_RETURN;
  static void remove_dumptime_classes_in_error_state() CDS_ONLY(;) NOT_CDS_RETURN;

  static Klass* resolve_for_dump_verification(instanceKlassHandle current_klass,
                                              Symbol* name,
                                              TRAPS)
#if INCLUDE_CDS
  ;
#else
  {
    return SystemDictionary::resolve_or_fail(name,
                                             Handle(THREAD, current_klass->class_loader()),
                                             Handle(THREAD, current_klass->protection_domain()),
                                             true, THREAD);
  }
#endif

  static void write_extra_archive_data(char** top, char* end) CDS_ONLY(;) NOT_CDS_RETURN;
  static char* read_extra_archive_data(char* buffer)
#if INCLUDE_CDS
  ;
#else
  { return buffer; }
#endif

  // Split-verifier dependency recording and runtime verification
  static void add_verification_dependency(Klass* k, Symbol* accessor_clsname,
                                          Symbol* target_clsname) CDS_ONLY(;) NOT_CDS_RETURN;
  static void finalize_verification_dependencies() CDS_ONLY(;) NOT_CDS_RETURN;
  static bool check_verification_dependencies(Klass* k, Handle class_loader,
                                              Handle protection_domain,
                                              char** message_buffer, TRAPS)
#if INCLUDE_CDS
  ;
#else
  { return true; }
#endif

  // Topological classlist recording & single-step ArchiveClassesAtExit / AutoCreateSharedArchive
  static void record_boot_class_load(InstanceKlass* ik) CDS_ONLY(;) NOT_CDS_RETURN;
  static void record_shared_class_load(InstanceKlass* ik, ClassLoaderData* loader_data) CDS_ONLY(;) NOT_CDS_RETURN;
  static void record_defined_from_stream(InstanceKlass* ik, Handle class_loader, const ClassFileStream* cfs) CDS_ONLY(;) NOT_CDS_RETURN;
  static void dump_archive_at_exit() CDS_ONLY(;) NOT_CDS_RETURN;
};

#endif // SHARE_VM_CLASSFILE_SYSTEMDICTIONARYSHARED_HPP
