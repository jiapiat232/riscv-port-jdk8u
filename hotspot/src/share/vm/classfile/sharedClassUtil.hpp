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

#ifndef SHARE_VM_CLASSFILE_SHAREDCLASSUTIL_HPP
#define SHARE_VM_CLASSFILE_SHAREDCLASSUTIL_HPP

#include "classfile/classLoader.hpp"
#include "classfile/classLoaderExt.hpp"
#include "classfile/sharedPathsMiscInfo.hpp"
#include "memory/filemap.hpp"
#include "oops/klass.hpp"
#include "utilities/array.hpp"

#define APPCDS_HEADER_MAGIC 0x41434453 // 'ACDS'
#define UNREGISTERED_INDEX  (-9999)

class AppCDSSharedClassPathEntry : public SharedClassPathEntry {
public:
  jint       _crc32;            // Whole-JAR CRC32 for mtime-resilient validation
  bool       _is_signed;        // True if META-INF/*.SF|*.DSA|*.RSA|*.EC exists
  bool       _has_non_empty_dir;// True if dump-time dir was non-empty (IgnoreAppCDSDirCheck)
  Array<u1>* _manifest;         // Raw META-INF/MANIFEST.MF bytes in RO metaspace (or NULL)

  bool is_jar() const {
    return _filesize >= 0;
  }
  int manifest_size() const {
    return (_manifest == NULL) ? 0 : _manifest->length();
  }
  const u1* manifest_data() const {
    return (_manifest == NULL) ? NULL : _manifest->data();
  }
};

struct AppCDSFileMapHeader : public FileMapInfo::FileMapHeader {
  int  _appcds_magic;
  int  _boot_cp_end;
  int  _ext_cp_end;
  int  _app_cp_end;
  int  _max_used_cp_index;
  bool _has_app_or_custom_classes;
  bool _verify_jar_crc32;

  virtual void populate(FileMapInfo* info, size_t alignment);
  virtual bool validate();
};

class AppCDSSharedPathsMiscInfo : public SharedPathsMiscInfo {
protected:
  virtual bool check(jint type, const char* path);
public:
  AppCDSSharedPathsMiscInfo() : SharedPathsMiscInfo() {}
  AppCDSSharedPathsMiscInfo(char* buf, int size) : SharedPathsMiscInfo(buf, size) {}
};

class SharedClassUtil : AllStatic {
private:
  static const char** _runtime_classpath_names;
  static int          _runtime_classpath_count;
  static GrowableArray<const char*>* _runtime_non_empty_dirs;
  static bool         _auto_create_archive_on_exit;

public:
  static SharedPathsMiscInfo* allocate_shared_paths_misc_info() {
    return new AppCDSSharedPathsMiscInfo();
  }

  static SharedPathsMiscInfo* allocate_shared_paths_misc_info(char* buf, int size) {
    return new AppCDSSharedPathsMiscInfo(buf, size);
  }

  static FileMapInfo::FileMapHeader* allocate_file_map_header() {
    return new AppCDSFileMapHeader();
  }

  static size_t file_map_header_size() {
    return sizeof(AppCDSFileMapHeader);
  }

  static size_t shared_class_path_entry_size() {
    return sizeof(AppCDSSharedClassPathEntry);
  }

  static AppCDSSharedClassPathEntry* shared_classpath(int index) {
    return (AppCDSSharedClassPathEntry*)FileMapInfo::shared_classpath(index);
  }

  static AppCDSFileMapHeader* header() {
    FileMapInfo* mapinfo = FileMapInfo::current_info();
    return (mapinfo == NULL) ? NULL : (AppCDSFileMapHeader*)mapinfo->header();
  }

  static int boot_classpath_end();
  static int ext_classpath_end();
  static int app_classpath_end();

  static void update_shared_classpath(ClassPathEntry* cpe,
                                      SharedClassPathEntry* ent,
                                      time_t timestamp,
                                      long filesize, TRAPS);

  static void initialize(TRAPS);

  static bool compute_file_crc32(const char* path, jint* crc_out);

  static void init_runtime_classpath_table(int count);
  static void set_runtime_classpath_name(int index, const char* path);
  static const char* runtime_classpath_name(int index);

  static void record_runtime_non_empty_dir(const char* dir_path);
  static bool is_shadowed_by_runtime_dir(Symbol* class_name);

  static void set_auto_create_archive_on_exit(bool v) { _auto_create_archive_on_exit = v; }
  static bool should_dump_archive_at_exit() {
    return (ArchiveClassesAtExit != NULL) || _auto_create_archive_on_exit;
  }
  static const char* archive_at_exit_path() {
    if (ArchiveClassesAtExit != NULL) {
      return ArchiveClassesAtExit;
    }
    if (_auto_create_archive_on_exit) {
      return Arguments::GetSharedArchivePath();
    }
    return NULL;
  }

  inline static bool is_shared_boot_class(Klass* klass) {
    int idx = klass->shared_classpath_index();
    return (idx >= 0 && idx < boot_classpath_end());
  }

  inline static bool is_shared_ext_class(Klass* klass) {
    int idx = klass->shared_classpath_index();
    return (idx >= boot_classpath_end() && idx < ext_classpath_end());
  }

  inline static bool is_shared_app_class(Klass* klass) {
    int idx = klass->shared_classpath_index();
    return (idx >= ext_classpath_end() && idx < app_classpath_end());
  }

  inline static bool is_shared_unregistered_class(Klass* klass) {
    return (klass->shared_classpath_index() == UNREGISTERED_INDEX);
  }
};

#endif // SHARE_VM_CLASSFILE_SHAREDCLASSUTIL_HPP
