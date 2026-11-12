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

#ifndef SHARE_VM_CLASSFILE_CLASSLISTPARSER_HPP
#define SHARE_VM_CLASSFILE_CLASSLISTPARSER_HPP

#include "memory/allocation.hpp"
#include "oops/instanceKlass.hpp"
#include "utilities/exceptions.hpp"
#include "utilities/growableArray.hpp"

class ClassListParser : public StackObj {
private:
  enum {
    MAX_LINE_LEN = 4096,
    UNSPECIFIED_ID = -1
  };

  static ClassListParser* _instance;
  static Thread*          _parsing_thread;

  FILE*                   _file;
  const char*             _classlist_path;
  int                     _line_no;
  char                    _line[MAX_LINE_LEN];

  // Current line parsed attributes
  const char*             _class_name;
  int                     _id;
  int                     _super_id;
  GrowableArray<int>*     _interfaces;
  const char*             _source;
  bool                    _loading_unregistered;

  // id -> InstanceKlass* table for JEP 310 extended classlist format
  GrowableArray<InstanceKlass*>* _id_to_klass;

  bool parse_line();
  void record_id(int id, InstanceKlass* ik);
  InstanceKlass* lookup_id(int id) const;
  InstanceKlass* load_unregistered_class(TRAPS);

public:
  ClassListParser(const char* path);
  ~ClassListParser();

  bool is_open() const { return _file != NULL; }
  bool is_loading_unregistered_class() const { return _loading_unregistered; }

  static bool is_parsing_thread() {
    return _instance != NULL && Thread::current() == _parsing_thread;
  }
  static ClassListParser* instance() { return _instance; }

  int parse_all(GrowableArray<Klass*>* class_promote_order, TRAPS);

  Klass* lookup_super_or_interface(Symbol* child_name,
                                   Symbol* super_or_iface_name,
                                   bool is_superclass,
                                   TRAPS);
};

#endif // SHARE_VM_CLASSFILE_CLASSLISTPARSER_HPP
