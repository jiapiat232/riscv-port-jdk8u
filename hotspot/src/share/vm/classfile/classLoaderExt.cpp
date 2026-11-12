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
#include "memory/resourceArea.hpp"
#include "runtime/arguments.hpp"
#include "runtime/os.hpp"

#include <sys/stat.h>

int ClassLoaderExt::_boot_classpath_end  = INT_MAX;
int ClassLoaderExt::_ext_classpath_end   = INT_MAX;
int ClassLoaderExt::_app_classpath_end   = INT_MAX;
int ClassLoaderExt::_max_used_path_index = -1;

static int compare_cstr_ptrs(const char** a, const char** b) {
  return strcmp(*a, *b);
}

static bool contains_path_str(GrowableArray<const char*>* list, const char* path) {
  for (int i = 0; i < list->length(); i++) {
    if (strcmp(list->at(i), path) == 0) {
      return true;
    }
  }
  return false;
}

static int hex_digit_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static void decode_percent_escapes_in_place(char* s) {
  char* r = s;
  char* w = s;
  while (*r != '\0') {
    if (r[0] == '%' && r[1] != '\0' && r[2] != '\0') {
      int hi = hex_digit_val(r[1]);
      int lo = hex_digit_val(r[2]);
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

void ClassLoaderExt::parse_manifest_classpath(const char* jar_path,
                                              const char* manifest_buf,
                                              jint manifest_len,
                                              GrowableArray<const char*>* out_paths) {
  if (manifest_buf == NULL || manifest_len <= 0) {
    return;
  }

  // First unwrap JAR manifest continuation lines ("\r\n ", "\n ", "\r ")
  char* unwrapped = NEW_RESOURCE_ARRAY(char, manifest_len + 1);
  int w = 0;
  for (int i = 0; i < manifest_len; i++) {
    char c = manifest_buf[i];
    if (c == '\r') {
      if (i + 1 < manifest_len && manifest_buf[i + 1] == '\n') {
        i++;
      }
      if (i + 1 < manifest_len && manifest_buf[i + 1] == ' ') {
        i++; // skip continuation space
        continue;
      }
      unwrapped[w++] = '\n';
    } else if (c == '\n') {
      if (i + 1 < manifest_len && manifest_buf[i + 1] == ' ') {
        i++; // skip continuation space
        continue;
      }
      unwrapped[w++] = '\n';
    } else {
      unwrapped[w++] = c;
    }
  }
  unwrapped[w] = '\0';

  // Determine parent directory of jar_path
  char jar_dir[JVM_MAXPATHLEN];
  const char* last_sep = strrchr(jar_path, os::file_separator()[0]);
  if (last_sep != NULL) {
    size_t dlen = (size_t)(last_sep - jar_path + 1);
    if (dlen >= sizeof(jar_dir)) dlen = sizeof(jar_dir) - 1;
    memcpy(jar_dir, jar_path, dlen);
    jar_dir[dlen] = '\0';
  } else {
    jar_dir[0] = '\0';
  }

  // Scan main section attributes (up to first blank line)
  const char* line = unwrapped;
  const size_t key_len = strlen("Class-Path:");
  while (*line != '\0') {
    const char* eol = strchr(line, '\n');
    size_t len = (eol != NULL) ? (size_t)(eol - line) : strlen(line);
    if (len == 0) {
      // End of main section
      break;
    }
    if (len >= key_len && strncasecmp(line, "Class-Path:", key_len) == 0) {
      const char* p = line + key_len;
      const char* end = line + len;
      while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (p >= end) break;
        const char* tok_start = p;
        while (p < end && *p != ' ' && *p != '\t') p++;
        size_t tok_len = (size_t)(p - tok_start);
        if (tok_len > 0 && tok_len < JVM_MAXPATHLEN) {
          char rel[JVM_MAXPATHLEN];
          memcpy(rel, tok_start, tok_len);
          rel[tok_len] = '\0';
          decode_percent_escapes_in_place(rel);

          const char* clean_rel = rel;
          if (strncmp(clean_rel, "file:", 5) == 0) {
            clean_rel += 5;
          }
          char combined[JVM_MAXPATHLEN];
          if (clean_rel[0] == os::file_separator()[0]) {
            jio_snprintf(combined, sizeof(combined), "%s", clean_rel);
          } else {
            jio_snprintf(combined, sizeof(combined), "%s%s", jar_dir, clean_rel);
          }
          append_jar_with_manifest_deps(combined, out_paths);
        }
      }
    }
    if (eol == NULL) break;
    line = eol + 1;
  }
}

void ClassLoaderExt::append_jar_with_manifest_deps(const char* raw_path,
                                                   GrowableArray<const char*>* out_paths) {
  if (raw_path == NULL || raw_path[0] == '\0') {
    return;
  }
  struct stat st;
  if (os::stat(raw_path, &st) != 0) {
    return;
  }
  char canon[JVM_MAXPATHLEN];
  const char* final_path = raw_path;
  if (ClassLoader::get_canonical_path(raw_path, canon, sizeof(canon))) {
    final_path = canon;
  }
  if (contains_path_str(out_paths, final_path)) {
    return;
  }
  char* dup = NEW_RESOURCE_ARRAY(char, strlen(final_path) + 1);
  strcpy(dup, final_path);
  out_paths->append(dup);

  if ((st.st_mode & S_IFREG) == S_IFREG) {
    ClassPathZipEntry* zip = ClassLoader::create_class_path_zip_entry(dup);
    if (zip != NULL) {
      Thread* THREAD = Thread::current();
      jint manifest_len = 0;
      u1* manifest_buf = zip->open_entry("META-INF/MANIFEST.MF", &manifest_len, true, THREAD);
      if (HAS_PENDING_EXCEPTION) {
        CLEAR_PENDING_EXCEPTION;
        manifest_buf = NULL;
      }
      if (manifest_buf != NULL && manifest_len > 0) {
        parse_manifest_classpath(dup, (const char*)manifest_buf, manifest_len, out_paths);
      }
      delete zip;
    }
  }
}

void ClassLoaderExt::collect_runtime_app_classpath(GrowableArray<const char*>* out_paths) {
  const char* app_cp = Arguments::get_appclasspath();
  if (app_cp == NULL || app_cp[0] == '\0') {
    return;
  }
  const char sep = os::path_separator()[0];
  int len = (int)strlen(app_cp);
  int end = 0;
  for (int start = 0; start < len; start = end) {
    while (app_cp[end] != '\0' && app_cp[end] != sep) {
      end++;
    }
    if (end > start) {
      char* elem = NEW_RESOURCE_ARRAY(char, end - start + 1);
      memcpy(elem, &app_cp[start], (size_t)(end - start));
      elem[end - start] = '\0';
      append_jar_with_manifest_deps(elem, out_paths);
    }
    while (app_cp[end] == sep) {
      end++;
    }
  }
}

void ClassLoaderExt::setup_ext_search_path() {
  const char* ext_dirs = Arguments::get_ext_dirs();
  if (ext_dirs == NULL || ext_dirs[0] == '\0') {
    return;
  }
  ResourceMark rm;
  const char sep = os::path_separator()[0];
  int len = (int)strlen(ext_dirs);
  int end = 0;
  for (int start = 0; start < len; start = end) {
    while (ext_dirs[end] != '\0' && ext_dirs[end] != sep) {
      end++;
    }
    if (end > start) {
      char* dir_path = NEW_RESOURCE_ARRAY(char, end - start + 1);
      memcpy(dir_path, &ext_dirs[start], (size_t)(end - start));
      dir_path[end - start] = '\0';
      DIR* dir = os::opendir(dir_path);
      if (dir != NULL) {
        GrowableArray<const char*> jar_files(16);
        struct dirent* entry;
        while ((entry = os::readdir(dir)) != NULL) {
          const char* name = entry->d_name;
          size_t nlen = strlen(name);
          if (nlen > 4 &&
              (os::file_name_strcmp(name + nlen - 4, ".jar") == 0 ||
               os::file_name_strcmp(name + nlen - 4, ".zip") == 0)) {
            char full[JVM_MAXPATHLEN];
            if (jio_snprintf(full, sizeof(full), "%s%s%s", dir_path, os::file_separator(), name) != -1) {
              struct stat st;
              if (os::stat(full, &st) == 0 && (st.st_mode & S_IFREG) == S_IFREG) {
                char canon[JVM_MAXPATHLEN];
                const char* p = ClassLoader::get_canonical_path(full, canon, sizeof(canon)) ? canon : full;
                char* copy = NEW_RESOURCE_ARRAY(char, strlen(p) + 1);
                strcpy(copy, p);
                jar_files.append(copy);
              }
            }
          }
        }
        os::closedir(dir);
        jar_files.sort(compare_cstr_ptrs);
        for (int i = 0; i < jar_files.length(); i++) {
          ClassLoader::update_class_path_entry_list(jar_files.at(i), true, false);
        }
      }
    }
    while (ext_dirs[end] == sep) {
      end++;
    }
  }
}

void ClassLoaderExt::setup_app_search_path() {
  ResourceMark rm;
  GrowableArray<const char*> app_paths(16);
  collect_runtime_app_classpath(&app_paths);
  for (int i = 0; i < app_paths.length(); i++) {
    ClassLoader::update_class_path_entry_list(app_paths.at(i), true, false);
  }
}

void ClassLoaderExt::setup_search_paths() {
  _boot_classpath_end = ClassLoader::num_classpath_entries();
  _max_used_path_index = -1;
  if (!UseAppCDS) {
    _ext_classpath_end = _boot_classpath_end;
    _app_classpath_end = _boot_classpath_end;
    return;
  }
  setup_ext_search_path();
  _ext_classpath_end = ClassLoader::num_classpath_entries();
  setup_app_search_path();
  _app_classpath_end = ClassLoader::num_classpath_entries();
}

void ClassLoaderExt::validate_used_classpath_directories() {
  if (!DumpSharedSpaces || !UseAppCDS) {
    return;
  }
  int count = FileMapInfo::get_number_of_share_classpaths();
  int check_end = MIN2(count, MAX2(_boot_classpath_end, _max_used_path_index + 1));
  for (int i = 0; i < check_end; i++) {
    AppCDSSharedClassPathEntry* ent = SharedClassUtil::shared_classpath(i);
    if (ent->is_dir() && ent->_has_non_empty_dir) {
      if (i < _boot_classpath_end || !IgnoreAppCDSDirCheck) {
        tty->print_cr("Error: non-empty directory '%s'", ent->_name);
        ClassLoader::exit_with_path_failure("Cannot have non-empty directory in archived classpaths", ent->_name);
      }
    }
  }
}

bool ClassLoaderExt::Context::check(ClassFileStream* stream, const int classpath_index) {
  if (stream != NULL && DumpSharedSpaces) {
    _stream_size  = stream->length();
    _stream_crc32 = ClassLoader::crc32(0, (const char*)stream->buffer(), stream->length());
    if (UseAppCDS) {
      AppCDSSharedClassPathEntry* ent = SharedClassUtil::shared_classpath(classpath_index);
      if (ent->is_dir()) {
        if (!IgnoreAppCDSDirCheck) {
          ClassLoader::exit_with_path_failure("Cannot have non-empty directory in archived classpaths", ent->_name);
        }
        if (TraceClassPaths || Verbose) {
          tty->print_cr("[AppCDS: skipping class %s found in directory %s]", _class_name, ent->_name);
        }
        return false;
      }
      if (ent->_is_signed) {
        if (TraceClassPaths || Verbose) {
          tty->print_cr("[AppCDS: skipping class %s from signed JAR %s]", _class_name, ent->_name);
        }
        return false;
      }
    }
  }
  return true;
}

instanceKlassHandle ClassLoaderExt::Context::record_result(const int classpath_index,
                                                           ClassPathEntry* e,
                                                           instanceKlassHandle result,
                                                           TRAPS) {
  if (!UseAppCDS || classpath_index < _boot_classpath_end) {
    if (!ClassLoader::add_package(_file_name, classpath_index, THREAD)) {
      return instanceKlassHandle();
    }
  }
  if (DumpSharedSpaces) {
    result->set_shared_classpath_index(classpath_index);
    record_used_path_index(classpath_index);
    SystemDictionaryShared::record_dumptime_class_file_info(result(), _stream_size, _stream_crc32);
  }
  return result;
}

void ClassLoaderExt::copy_lookup_cache_to_archive(char** top, char* end) {
  SystemDictionaryShared::write_extra_archive_data(top, end);
}

char* ClassLoaderExt::restore_lookup_cache_from_archive(char* buffer) {
  return SystemDictionaryShared::read_extra_archive_data(buffer);
}
