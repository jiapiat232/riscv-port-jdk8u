/*
 * Copyright (c) 2015, 2026, Oracle and/or its affiliates. All rights reserved.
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
#include "classfile/classFileParser.hpp"
#include "classfile/classFileStream.hpp"
#include "classfile/classListParser.hpp"
#include "classfile/classLoader.hpp"
#include "classfile/sharedClassUtil.hpp"
#include "classfile/symbolTable.hpp"
#include "classfile/systemDictionary.hpp"
#include "classfile/systemDictionaryShared.hpp"
#include "classfile/vmSymbols.hpp"
#include "memory/metaspaceShared.hpp"
#include "memory/resourceArea.hpp"
#include "runtime/os.hpp"

#include <sys/stat.h>

ClassListParser* ClassListParser::_instance = NULL;
Thread* ClassListParser::_parsing_thread = NULL;

ClassListParser::ClassListParser(const char* path)
  : _classlist_path(path),
    _line_no(0),
    _class_name(NULL),
    _id(UNSPECIFIED_ID),
    _super_id(UNSPECIFIED_ID),
    _interfaces(NULL),
    _source(NULL),
    _loading_unregistered(false),
    _id_to_klass(NULL) {
  _file = fopen(path, "r");
  if (_file != NULL) {
    _interfaces  = new (ResourceObj::C_HEAP, mtClass) GrowableArray<int>(8, true, mtClass);
    _id_to_klass = new (ResourceObj::C_HEAP, mtClass) GrowableArray<InstanceKlass*>(256, true, mtClass);
    _instance = this;
    _parsing_thread = Thread::current();
  }
}

ClassListParser::~ClassListParser() {
  if (_instance == this) {
    _instance = NULL;
    _parsing_thread = NULL;
  }
  if (_interfaces != NULL) {
    delete _interfaces;
    _interfaces = NULL;
  }
  if (_id_to_klass != NULL) {
    delete _id_to_klass;
    _id_to_klass = NULL;
  }
  if (_file != NULL) {
    fclose(_file);
    _file = NULL;
  }
}

void ClassListParser::record_id(int id, InstanceKlass* ik) {
  if (id < 0 || ik == NULL) {
    return;
  }
  while (_id_to_klass->length() <= id) {
    _id_to_klass->append(NULL);
  }
  _id_to_klass->at_put(id, ik);
}

InstanceKlass* ClassListParser::lookup_id(int id) const {
  if (id < 0 || id >= _id_to_klass->length()) {
    return NULL;
  }
  return _id_to_klass->at(id);
}

static char* next_ws_token(char** cursor) {
  char* p = *cursor;
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
    p++;
  }
  if (*p == '\0') {
    *cursor = p;
    return NULL;
  }
  char* start = p;
  while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
    p++;
  }
  if (*p != '\0') {
    *p = '\0';
    p++;
  }
  *cursor = p;
  return start;
}

bool ClassListParser::parse_line() {
  _class_name = NULL;
  _id = UNSPECIFIED_ID;
  _super_id = UNSPECIFIED_ID;
  _interfaces->clear();
  _source = NULL;

  char* cursor = _line;
  char* first = next_ws_token(&cursor);
  if (first == NULL || first[0] == '#' || first[0] == '@') {
    // Empty, comment, or JEP 310 @lambda-form-invoker directive (skip cleanly)
    return false;
  }

  // Strip optional legacy ".class" suffix if present in standard classlists
  size_t flen = strlen(first);
  if (flen > 6 && strcmp(first + flen - 6, ".class") == 0) {
    first[flen - 6] = '\0';
  }
  _class_name = first;

  char* tok = next_ws_token(&cursor);
  while (tok != NULL) {
    if (tok[0] == '#') {
      break;
    } else if (strcmp(tok, "id:") == 0) {
      char* val = next_ws_token(&cursor);
      if (val != NULL) {
        _id = atoi(val);
      }
      tok = next_ws_token(&cursor);
    } else if (strcmp(tok, "super:") == 0) {
      char* val = next_ws_token(&cursor);
      if (val != NULL) {
        _super_id = atoi(val);
      }
      tok = next_ws_token(&cursor);
    } else if (strcmp(tok, "interfaces:") == 0) {
      tok = next_ws_token(&cursor);
      while (tok != NULL && tok[0] >= '0' && tok[0] <= '9') {
        _interfaces->append(atoi(tok));
        tok = next_ws_token(&cursor);
      }
    } else if (strcmp(tok, "source:") == 0) {
      // Source path may be the remainder of the token (or rest of trimmed line)
      while (*cursor == ' ' || *cursor == '\t') {
        cursor++;
      }
      char* end = cursor + strlen(cursor);
      while (end > cursor && (end[-1] == '\r' || end[-1] == '\n' || end[-1] == ' ' || end[-1] == '\t')) {
        *--end = '\0';
      }
      if (*cursor != '\0') {
        _source = cursor;
      }
      break;
    } else {
      // Ignore unknown future attributes cleanly
      tok = next_ws_token(&cursor);
    }
  }
  return true;
}

Klass* ClassListParser::lookup_super_or_interface(Symbol* child_name,
                                                  Symbol* super_or_iface_name,
                                                  bool is_superclass,
                                                  TRAPS) {
  if (is_superclass) {
    if (_super_id != UNSPECIFIED_ID) {
      InstanceKlass* sup = lookup_id(_super_id);
      if (sup != NULL && sup->name() == super_or_iface_name) {
        return sup;
      }
    }
  } else {
    for (int i = 0; i < _interfaces->length(); i++) {
      InstanceKlass* iface = lookup_id(_interfaces->at(i));
      if (iface != NULL && iface->name() == super_or_iface_name) {
        return iface;
      }
    }
  }
  // Fallback to SystemDictionary (e.g. java/lang/Object or Boot/App super/interface)
  Klass* k = SystemDictionary::resolve_or_null(super_or_iface_name, THREAD);
  if (HAS_PENDING_EXCEPTION || k == NULL) {
    CLEAR_PENDING_EXCEPTION;
    THROW_MSG_NULL(vmSymbols::java_lang_NoClassDefFoundError(),
                   super_or_iface_name->as_C_string());
  }
  return k;
}

InstanceKlass* ClassListParser::load_unregistered_class(TRAPS) {
  if (_source == NULL || !UseAppCDS) {
    return NULL;
  }
  ResourceMark rm(THREAD);
  char file_rel[JVM_MAXPATHLEN];
  if (jio_snprintf(file_rel, sizeof(file_rel), "%s.class", _class_name) == -1) {
    return NULL;
  }

  struct stat st;
  if (os::stat(_source, &st) != 0) {
    if (PrintSharedSpaces || Verbose) {
      tty->print_cr("Preload Warning: Cannot stat custom class source %s for %s", _source, _class_name);
    }
    return NULL;
  }

  u1* cls_bytes = NULL;
  jint cls_len = 0;

  if ((st.st_mode & S_IFREG) == S_IFREG) {
    size_t src_len = strlen(_source);
    if (src_len > 6 && strcmp(_source + src_len - 6, ".class") == 0 && st.st_size > 0) {
      int fd = os::open(_source, 0, 0);
      if (fd >= 0) {
        cls_len = (jint)st.st_size;
        cls_bytes = NEW_RESOURCE_ARRAY(u1, cls_len);
        size_t nread = os::read(fd, (char*)cls_bytes, (size_t)cls_len);
        os::close(fd);
        if (nread != (size_t)cls_len) {
          cls_bytes = NULL;
        }
      }
    } else {
      ClassPathZipEntry* zip = ClassLoader::create_class_path_zip_entry(_source);
      if (zip != NULL) {
        cls_bytes = zip->open_entry(file_rel, &cls_len, false, THREAD);
        if (HAS_PENDING_EXCEPTION) {
          CLEAR_PENDING_EXCEPTION;
          cls_bytes = NULL;
        }
        delete zip;
      }
    }
  } else {
    char full_path[JVM_MAXPATHLEN];
    if (jio_snprintf(full_path, sizeof(full_path), "%s%s%s", _source, os::file_separator(), file_rel) != -1) {
      struct stat fst;
      if (os::stat(full_path, &fst) == 0 && (fst.st_mode & S_IFREG) == S_IFREG && fst.st_size > 0) {
        int fd = os::open(full_path, 0, 0);
        if (fd >= 0) {
          cls_len = (jint)fst.st_size;
          cls_bytes = NEW_RESOURCE_ARRAY(u1, cls_len);
          size_t nread = os::read(fd, (char*)cls_bytes, (size_t)cls_len);
          os::close(fd);
          if (nread != (size_t)cls_len) {
            cls_bytes = NULL;
          }
        }
      }
    }
  }

  if (cls_bytes == NULL || cls_len <= 0) {
    if (PrintSharedSpaces || Verbose) {
      tty->print_cr("Preload Warning: Cannot read %s from %s", file_rel, _source);
    }
    return NULL;
  }

  jint crc = ClassLoader::crc32(0, (const char*)cls_bytes, cls_len);
  TempNewSymbol class_name_symbol = SymbolTable::new_permanent_symbol(_class_name, THREAD);
  if (HAS_PENDING_EXCEPTION) {
    CLEAR_PENDING_EXCEPTION;
    return NULL;
  }

  // Prohibit custom java/* classes
  if (strncmp(_class_name, "java/", 5) == 0) {
    return NULL;
  }

  ClassFileStream cfs(cls_bytes, cls_len, (char*)_source);
  ClassFileParser parser(&cfs);
  ClassLoaderData* loader_data = ClassLoaderData::the_null_class_loader_data();
  Handle protection_domain;
  TempNewSymbol parsed_name = NULL;

  _loading_unregistered = true;
  instanceKlassHandle result = parser.parseClassFile(class_name_symbol,
                                                     loader_data,
                                                     protection_domain,
                                                     parsed_name,
                                                     true /* verify */,
                                                     THREAD);
  _loading_unregistered = false;

  if (HAS_PENDING_EXCEPTION || result.is_null()) {
    CLEAR_PENDING_EXCEPTION;
    if (PrintSharedSpaces || Verbose) {
      tty->print_cr("Preload Warning: Failed to parse custom class %s from %s", _class_name, _source);
    }
    return NULL;
  }

  result->set_shared_classpath_index(UNREGISTERED_INDEX);
  SystemDictionaryShared::add_dumptime_unregistered_class(result(), _id, cls_len, crc);
  return result();
}

int ClassListParser::parse_all(GrowableArray<Klass*>* class_promote_order, TRAPS) {
  int class_count = 0;
  while (fgets(_line, sizeof(_line), _file) != NULL) {
    _line_no++;
    if (!parse_line() || _class_name == NULL) {
      continue;
    }

    InstanceKlass* ik = NULL;
    if (_source != NULL) {
      ik = load_unregistered_class(THREAD);
      CLEAR_PENDING_EXCEPTION;
    } else {
      TempNewSymbol class_name_symbol = SymbolTable::new_permanent_symbol(_class_name, THREAD);
      guarantee(!HAS_PENDING_EXCEPTION, "Exception creating a symbol.");
      Klass* klass = SystemDictionary::resolve_or_null(class_name_symbol, THREAD);
      CLEAR_PENDING_EXCEPTION;
      if (klass != NULL && klass->oop_is_instance()) {
        ik = InstanceKlass::cast(klass);
      }
    }

    if (ik != NULL) {
      if (_id != UNSPECIFIED_ID) {
        record_id(_id, ik);
        SystemDictionaryShared::record_dumptime_class_id(ik, _id);
      }
      if (PrintSharedSpaces && Verbose && WizardMode) {
        tty->print_cr("Shared spaces preloaded: %s", _class_name);
      }
      class_promote_order->append_if_missing(ik);
      MetaspaceShared::try_link_class(ik, THREAD);
      guarantee(!HAS_PENDING_EXCEPTION, "exception in link_class");
      class_count++;
    }
  }
  return class_count;
}
