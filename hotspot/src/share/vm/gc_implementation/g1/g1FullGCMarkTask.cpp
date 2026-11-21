/*
 * Copyright (c) 2017, Oracle and/or its affiliates. All rights reserved.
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
#include "gc_implementation/g1/g1FullCollector.hpp"
#include "gc_implementation/g1/g1FullGCMarker.inline.hpp"
#include "gc_implementation/g1/g1FullGCMarkTask.hpp"
#include "gc_implementation/g1/g1RootProcessor.hpp"
#include "memory/resourceArea.hpp"

G1FullGCMarkTask::G1FullGCMarkTask(G1FullCollector* collector,
                                   G1RootProcessor* root_processor) :
  G1FullGCTask("G1 Full GC Mark Task", collector),
  _root_processor(root_processor),
  _terminator(collector->num_workers(), collector->oop_queue_set()),
  _array_terminator(collector->array_queue_set()) {
}

void G1FullGCMarkTask::work(uint worker_id) {
  ResourceMark rm;
  G1FullGCMarker* marker = _collector->marker(worker_id);
  MarkingCodeBlobClosure mark_code(marker->mark_closure(), !CodeBlobToOopClosure::FixRelocations);

  if (ClassUnloading) {
    _root_processor->process_strong_roots(marker->mark_closure(),
                                          marker->cld_closure(),
                                          &mark_code,
                                          worker_id);
  } else {
    _root_processor->process_all_roots_no_string_table(marker->mark_closure(),
                                                       marker->cld_closure(),
                                                       &mark_code,
                                                       worker_id);
  }

  marker->complete_marking(&_terminator, &_array_terminator);
}
