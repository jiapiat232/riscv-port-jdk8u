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

#ifndef SHARE_VM_CLASSFILE_CLASSLOADEREXT_HPP
#define SHARE_VM_CLASSFILE_CLASSLOADEREXT_HPP

#include "classfile/classLoader.hpp"
#include "utilities/growableArray.hpp"

class ClassLoaderExt: public ClassLoader { // AllStatic
private:
  static int _boot_classpath_end;
  static int _ext_classpath_end;
  static int _app_classpath_end;
  static int _max_used_path_index;

  static void setup_ext_search_path();
  static void setup_app_search_path();
  static void parse_manifest_classpath(const char* jar_path,
                                       const char* manifest_buf,
                                       jint manifest_len,
                                       GrowableArray<const char*>* out_paths);
  static void append_jar_with_manifest_deps(const char* raw_path,
                                            GrowableArray<const char*>* out_paths);

public:
  class Context {
    const char* _class_name;
    const char* _file_name;
    int         _stream_size;
    int         _stream_crc32;
  public:
    Context(const char* class_name, const char* file_name, TRAPS)
      : _class_name(class_name),
        _file_name(file_name),
        _stream_size(0),
        _stream_crc32(0) {}

    bool check(ClassFileStream* stream, const int classpath_index);

    bool should_verify(int classpath_index) {
      return UseAppCDS && (classpath_index >= _boot_classpath_end);
    }

    instanceKlassHandle record_result(const int classpath_index,
                                      ClassPathEntry* e,
                                      instanceKlassHandle result,
                                      TRAPS);
  };

  static int boot_classpath_end()   { return _boot_classpath_end; }
  static int ext_classpath_end()    { return _ext_classpath_end; }
  static int app_classpath_end()    { return _app_classpath_end; }
  static int max_used_path_index()  { return _max_used_path_index; }

  static void record_used_path_index(int index) {
    if (index > _max_used_path_index) {
      _max_used_path_index = index;
    }
  }

  static void add_class_path_entry(const char* path, bool check_for_duplicates,
                                   ClassPathEntry* new_entry) {
    ClassLoader::add_to_list(new_entry);
  }
  static void append_boot_classpath(ClassPathEntry* new_entry) {
    ClassLoader::add_to_list(new_entry);
  }

  static void setup_search_paths();
  static void collect_runtime_app_classpath(GrowableArray<const char*>* out_paths);
  static void validate_used_classpath_directories();

  static void init_lookup_cache(TRAPS) {}
  static void copy_lookup_cache_to_archive(char** top, char* end);
  static char* restore_lookup_cache_from_archive(char* buffer);
  static inline bool is_lookup_cache_enabled() { return false; }

  static bool known_to_not_exist(JNIEnv *env, jobject loader, const char *classname, TRAPS) { return false; }
  static jobjectArray get_lookup_cache_urls(JNIEnv *env, jobject loader, TRAPS) { return NULL; }
  static jintArray get_lookup_cache(JNIEnv *env, jobject loader, const char *pkgname, TRAPS) { return NULL; }
};

#endif // SHARE_VM_CLASSFILE_CLASSLOADEREXT_HPP
