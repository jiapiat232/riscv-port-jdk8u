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
#include "classfile/classLoader.hpp"
#include "classfile/classLoaderExt.hpp"
#include "classfile/sharedClassUtil.hpp"
#include "classfile/systemDictionaryShared.hpp"
#include "memory/filemap.hpp"
#include "memory/metadataFactory.hpp"
#include "runtime/arguments.hpp"
#include "runtime/os.hpp"

#include <sys/stat.h>

const char** SharedClassUtil::_runtime_classpath_names = NULL;
int SharedClassUtil::_runtime_classpath_count = 0;
GrowableArray<const char*>* SharedClassUtil::_runtime_non_empty_dirs = NULL;
bool SharedClassUtil::_auto_create_archive_on_exit = false;

void AppCDSFileMapHeader::populate(FileMapInfo* info, size_t alignment) {
  FileMapInfo::FileMapHeader::populate(info, alignment);
  if (UseAppCDS) {
    _appcds_magic = APPCDS_HEADER_MAGIC;
    _boot_cp_end = ClassLoaderExt::boot_classpath_end();
    _ext_cp_end  = ClassLoaderExt::ext_classpath_end();
    _app_cp_end  = ClassLoaderExt::app_classpath_end();
    _max_used_cp_index = ClassLoaderExt::max_used_path_index();
    _has_app_or_custom_classes = (_max_used_cp_index >= _boot_cp_end) ||
                                 SystemDictionaryShared::has_dumptime_unregistered_classes();
    _verify_jar_crc32 = AppCDSVerifyJarCRC32;
  } else {
    _appcds_magic = 0;
    _boot_cp_end = _classpath_entry_table_size;
    _ext_cp_end  = _classpath_entry_table_size;
    _app_cp_end  = _classpath_entry_table_size;
    _max_used_cp_index = _classpath_entry_table_size - 1;
    _has_app_or_custom_classes = false;
    _verify_jar_crc32 = false;
  }
}

bool AppCDSFileMapHeader::validate() {
  if (!FileMapInfo::FileMapHeader::validate()) {
    return false;
  }
  if (_appcds_magic != 0 && _appcds_magic != APPCDS_HEADER_MAGIC) {
    FileMapInfo::fail_continue("The shared archive file has a bad AppCDS header magic.");
    return false;
  }
  if (_appcds_magic == APPCDS_HEADER_MAGIC && _has_app_or_custom_classes) {
    if (!UseAppCDS) {
      if (FLAG_IS_DEFAULT(UseAppCDS)) {
        FLAG_SET_ERGO(bool, UseAppCDS, true);
      } else {
        // User explicitly disabled -XX:-UseAppCDS: still allow Boot classes to share,
        // while find_or_load_shared_class / lookup_from_stream check UseAppCDS.
      }
    }
  }
  return true;
}

bool AppCDSSharedPathsMiscInfo::check(jint type, const char* path) {
  return SharedPathsMiscInfo::check(type, path);
}

int SharedClassUtil::boot_classpath_end() {
  if (DumpSharedSpaces) {
    return ClassLoaderExt::boot_classpath_end();
  }
  AppCDSFileMapHeader* hdr = header();
  if (hdr != NULL && hdr->_appcds_magic == APPCDS_HEADER_MAGIC) {
    return hdr->_boot_cp_end;
  }
  return FileMapInfo::get_number_of_share_classpaths();
}

int SharedClassUtil::ext_classpath_end() {
  if (DumpSharedSpaces) {
    return ClassLoaderExt::ext_classpath_end();
  }
  AppCDSFileMapHeader* hdr = header();
  if (hdr != NULL && hdr->_appcds_magic == APPCDS_HEADER_MAGIC) {
    return hdr->_ext_cp_end;
  }
  return FileMapInfo::get_number_of_share_classpaths();
}

int SharedClassUtil::app_classpath_end() {
  if (DumpSharedSpaces) {
    return ClassLoaderExt::app_classpath_end();
  }
  AppCDSFileMapHeader* hdr = header();
  if (hdr != NULL && hdr->_appcds_magic == APPCDS_HEADER_MAGIC) {
    return hdr->_app_cp_end;
  }
  return FileMapInfo::get_number_of_share_classpaths();
}

bool SharedClassUtil::compute_file_crc32(const char* path, jint* crc_out) {
  int fd = os::open(path, 0, 0);
  if (fd < 0) {
    return false;
  }
  char buf[65536];
  jint crc = 0;
  for (;;) {
    ssize_t n = os::read(fd, buf, sizeof(buf));
    if (n < 0) {
      os::close(fd);
      return false;
    }
    if (n == 0) {
      break;
    }
    crc = ClassLoader::crc32(crc, buf, (jint)n);
  }
  os::close(fd);
  *crc_out = crc;
  return true;
}

struct SignedJarScanContext {
  bool is_signed;
};

static bool ends_with_ignore_case(const char* str, const char* suffix) {
  size_t slen = strlen(str);
  size_t suflen = strlen(suffix);
  if (slen < suflen) {
    return false;
  }
  const char* p = str + (slen - suflen);
  for (size_t i = 0; i < suflen; i++) {
    char c1 = p[i];
    char c2 = suffix[i];
    if (c1 >= 'a' && c1 <= 'z') c1 = (char)(c1 - 'a' + 'A');
    if (c2 >= 'a' && c2 <= 'z') c2 = (char)(c2 - 'a' + 'A');
    if (c1 != c2) return false;
  }
  return true;
}

static void check_signed_jar_entry(const char* name, void* ctx_ptr) {
  SignedJarScanContext* ctx = (SignedJarScanContext*)ctx_ptr;
  if (ctx->is_signed || name == NULL) {
    return;
  }
  if (strncmp(name, "META-INF/", 9) == 0 && strchr(name + 9, '/') == NULL) {
    if (ends_with_ignore_case(name, ".SF") ||
        ends_with_ignore_case(name, ".DSA") ||
        ends_with_ignore_case(name, ".RSA") ||
        ends_with_ignore_case(name, ".EC") ||
        strncmp(name + 9, "SIG-", 4) == 0) {
      ctx->is_signed = true;
    }
  }
}

void SharedClassUtil::update_shared_classpath(ClassPathEntry* cpe,
                                              SharedClassPathEntry* base_ent,
                                              time_t timestamp,
                                              long filesize, TRAPS) {
  AppCDSSharedClassPathEntry* ent = (AppCDSSharedClassPathEntry*)base_ent;
  ent->_timestamp = timestamp;
  ent->_filesize  = filesize;
  ent->_crc32     = 0;
  ent->_is_signed = false;
  ent->_has_non_empty_dir = false;
  ent->_manifest  = NULL;

  if (cpe != NULL && cpe->is_jar_file()) {
    if (UseAppCDS) {
      jint crc = 0;
      if (compute_file_crc32(cpe->name(), &crc)) {
        ent->_crc32 = crc;
      }
      ClassPathEntry* resolved = cpe;
      if (cpe->is_lazy()) {
        resolved = ((LazyClassPathEntry*)cpe)->resolve_entry(THREAD);
        if (HAS_PENDING_EXCEPTION) {
          CLEAR_PENDING_EXCEPTION;
          resolved = NULL;
        }
      }
      if (resolved != NULL && resolved->is_jar_file() && !resolved->is_lazy()) {
        ClassPathZipEntry* zip_entry = (ClassPathZipEntry*)resolved;
        SignedJarScanContext scan_ctx;
        scan_ctx.is_signed = false;
        zip_entry->contents_do(check_signed_jar_entry, &scan_ctx);
        ent->_is_signed = scan_ctx.is_signed;

        ResourceMark rm(THREAD);
        jint manifest_size = 0;
        u1* manifest_buf = zip_entry->open_entry("META-INF/MANIFEST.MF", &manifest_size, false, THREAD);
        if (HAS_PENDING_EXCEPTION) {
          CLEAR_PENDING_EXCEPTION;
          manifest_buf = NULL;
        }
        if (manifest_buf != NULL && manifest_size > 0) {
          ClassLoaderData* loader_data = ClassLoaderData::the_null_class_loader_data();
          Array<u1>* arr = MetadataFactory::new_array<u1>(loader_data, manifest_size, THREAD);
          if (!HAS_PENDING_EXCEPTION && arr != NULL) {
            memcpy(arr->data(), manifest_buf, (size_t)manifest_size);
            ent->_manifest = arr;
          } else {
            CLEAR_PENDING_EXCEPTION;
          }
        }
      }
    }
  }
}

void SharedClassUtil::initialize(TRAPS) {
  // Runtime initialization handled lazily or in SystemDictionaryShared::initialize.
}

void SharedClassUtil::init_runtime_classpath_table(int count) {
  if (_runtime_classpath_names != NULL) {
    for (int i = 0; i < _runtime_classpath_count; i++) {
      if (_runtime_classpath_names[i] != NULL) {
        os::free((void*)_runtime_classpath_names[i], mtClass);
      }
    }
    FREE_C_HEAP_ARRAY(const char*, _runtime_classpath_names, mtClass);
  }
  _runtime_classpath_count = count;
  if (count > 0) {
    _runtime_classpath_names = NEW_C_HEAP_ARRAY(const char*, count, mtClass);
    for (int i = 0; i < count; i++) {
      _runtime_classpath_names[i] = NULL;
    }
  } else {
    _runtime_classpath_names = NULL;
  }
}

void SharedClassUtil::set_runtime_classpath_name(int index, const char* path) {
  if (_runtime_classpath_names != NULL && index >= 0 && index < _runtime_classpath_count) {
    if (_runtime_classpath_names[index] != NULL) {
      os::free((void*)_runtime_classpath_names[index], mtClass);
    }
    _runtime_classpath_names[index] = (path != NULL) ? os::strdup(path, mtClass) : NULL;
  }
}

const char* SharedClassUtil::runtime_classpath_name(int index) {
  if (_runtime_classpath_names != NULL && index >= 0 && index < _runtime_classpath_count &&
      _runtime_classpath_names[index] != NULL) {
    return _runtime_classpath_names[index];
  }
  return FileMapInfo::shared_classpath_name(index);
}

void SharedClassUtil::record_runtime_non_empty_dir(const char* dir_path) {
  if (dir_path == NULL || dir_path[0] == '\0') {
    return;
  }
  if (_runtime_non_empty_dirs == NULL) {
    _runtime_non_empty_dirs = new (ResourceObj::C_HEAP, mtClass) GrowableArray<const char*>(8, true, mtClass);
  }
  for (int i = 0; i < _runtime_non_empty_dirs->length(); i++) {
    if (strcmp(_runtime_non_empty_dirs->at(i), dir_path) == 0) {
      return;
    }
  }
  _runtime_non_empty_dirs->append(os::strdup(dir_path, mtClass));
}

bool SharedClassUtil::is_shadowed_by_runtime_dir(Symbol* class_name) {
  if (_runtime_non_empty_dirs == NULL || _runtime_non_empty_dirs->length() == 0 || class_name == NULL) {
    return false;
  }
  ResourceMark rm;
  const char* cname = class_name->as_C_string();
  char path[JVM_MAXPATHLEN];
  struct stat st;
  for (int i = 0; i < _runtime_non_empty_dirs->length(); i++) {
    const char* dir = _runtime_non_empty_dirs->at(i);
    if (jio_snprintf(path, sizeof(path), "%s%s%s.class", dir, os::file_separator(), cname) != -1) {
      if (os::stat(path, &st) == 0 && (st.st_mode & S_IFREG) == S_IFREG) {
        if (TraceClassLoading || TraceClassPaths) {
          tty->print_cr("[AppCDS: skipping archived %s because shadowed by %s]", cname, path);
        }
        return true;
      }
    }
  }
  return false;
}
