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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCCOMPACTIONPOINT_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCCOMPACTIONPOINT_HPP

#include "memory/allocation.hpp"
#include "oops/oop.hpp"
#include "utilities/growableArray.hpp"

class G1CollectedHeap;
class G1FullGCPreservedMarks;
class HeapRegion;

class G1FullGCCompactionPoint : public CHeapObj<mtGC> {
 private:
  G1CollectedHeap*           _g1h;
  G1FullGCPreservedMarks*    _preserved_marks;
  GrowableArray<HeapRegion*>* _compaction_regions;
  HeapRegion*                _current_region;
  int                        _current_region_index;
  HeapWord*                  _compaction_top;

  void initialize_values(HeapRegion* hr);
  bool object_will_fit(size_t size) const;
  void switch_region();
  HeapRegion* next_region();

 public:
  G1FullGCCompactionPoint(G1FullGCPreservedMarks* preserved_marks);
  ~G1FullGCCompactionPoint();

  bool has_regions() const { return !_compaction_regions->is_empty(); }
  GrowableArray<HeapRegion*>* regions() const { return _compaction_regions; }
  G1FullGCPreservedMarks* preserved_marks() const { return _preserved_marks; }

  void add(HeapRegion* hr);
  HeapWord* forward(oop object, size_t size);
  void update();
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCCOMPACTIONPOINT_HPP
