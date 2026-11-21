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
#include "gc_implementation/g1/g1CollectedHeap.inline.hpp"
#include "gc_implementation/g1/g1FullGCCompactionPoint.hpp"
#include "gc_implementation/g1/g1FullGCPreservedMarks.inline.hpp"
#include "gc_implementation/g1/heapRegion.hpp"
#include "oops/oop.inline.hpp"

G1FullGCCompactionPoint::G1FullGCCompactionPoint(G1FullGCPreservedMarks* preserved_marks) :
  _g1h(G1CollectedHeap::heap()),
  _preserved_marks(preserved_marks),
  _current_region(NULL),
  _current_region_index(0),
  _compaction_top(NULL) {
  _compaction_regions = new (ResourceObj::C_HEAP, mtGC) GrowableArray<HeapRegion*>(16, true, mtGC);
}

G1FullGCCompactionPoint::~G1FullGCCompactionPoint() {
  delete _compaction_regions;
}

void G1FullGCCompactionPoint::initialize_values(HeapRegion* hr) {
  _current_region = hr;
  _current_region_index = 0;
  _compaction_top = hr->bottom();
}

void G1FullGCCompactionPoint::add(HeapRegion* hr) {
  assert(!hr->isHumongous(), "must not add humongous region to compaction point");
  _compaction_regions->append(hr);
  if (_current_region == NULL) {
    initialize_values(hr);
  }
}

bool G1FullGCCompactionPoint::object_will_fit(size_t size) const {
  return pointer_delta(_current_region->end(), _compaction_top) >= size;
}

HeapRegion* G1FullGCCompactionPoint::next_region() {
  _current_region_index++;
  assert(_current_region_index < _compaction_regions->length(), "must have next region");
  return _compaction_regions->at(_current_region_index);
}

void G1FullGCCompactionPoint::switch_region() {
  // Save compaction_top on retired destination region.
  _current_region->set_compaction_top(_compaction_top);
  _current_region = next_region();
  _compaction_top = _current_region->bottom();
}

HeapWord* G1FullGCCompactionPoint::forward(oop object, size_t size) {
  assert(_current_region != NULL, "must have been initialized");
  while (!object_will_fit(size)) {
    switch_region();
  }

  HeapWord* dst = _compaction_top;
  _compaction_top += size;

  if (dst != (HeapWord*)object) {
    _preserved_marks->push_if_necessary(object, object->mark());
    object->forward_to(oop(dst));
  }
  return dst;
}

void G1FullGCCompactionPoint::update() {
  if (_current_region == NULL) {
    assert(_compaction_regions->is_empty(), "sanity");
    return;
  }

  _current_region->set_compaction_top(_compaction_top);
  for (int i = _current_region_index + 1; i < _compaction_regions->length(); i++) {
    HeapRegion* r = _compaction_regions->at(i);
    r->set_compaction_top(r->bottom());
  }

  // Phase 10.3 invariant: clear card table on the unused tail of every compaction region.
  G1SATBCardTableLoggingModRefBS* mrbs = _g1h->g1_barrier_set();
  for (int i = 0; i < _compaction_regions->length(); i++) {
    HeapRegion* r = _compaction_regions->at(i);
    if (r->compaction_top() < r->end()) {
      mrbs->clear(MemRegion(r->compaction_top(), r->end()));
    }
  }
}
