/*
 * Copyright (c) 2019, Oracle and/or its affiliates. All rights reserved.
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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1NUMASTATS_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1NUMASTATS_HPP

#include "memory/allocation.hpp"
#include "utilities/globalDefinitions.hpp"

class outputStream;

// Tracks NUMA locality statistics for G1 region allocation and object
// evacuation (copy to survivor). Thread-local counters are accumulated
// without locks and flushed into G1NUMAStats via atomic updates.
class G1NUMAStats : public CHeapObj<mtGC> {
 public:
  enum NodeDataItems {
    // Statistics of a newly allocated region (Eden or Survivor).
    NewRegionAlloc,
    // Statistics of object evacuation to Survivor during copy_to_survivor_space.
    LocalObjProcessAtCopyToSurv,
    NodeDataItemsSentinel
  };

 private:
  struct NodeDataArray : public CHeapObj<mtGC> {
    uint    _num_nodes;
    size_t* _hit;
    size_t* _requested;

    NodeDataArray(uint num_nodes);
    ~NodeDataArray();

    void create_hit_rate(size_t* hit, size_t* requested, double* rate) const;
    size_t hit(uint node_index) const;
    size_t requested(uint node_index) const;
    void update(uint requested_node_index, uint allocated_node_index);
    void add(uint requested_node_index, size_t requested, size_t hit);
    void clear();
  };

  const int* _node_ids;
  uint _num_node_ids;
  NodeDataArray* _node_data[NodeDataItemsSentinel];

  void print_phase_stats(NodeDataItems phase, const char* title, outputStream* st) const;

 public:
  G1NUMAStats(const int* node_ids, uint num_node_ids);
  ~G1NUMAStats();

  void clear(NodeDataItems phase);
  void update(NodeDataItems phase, uint requested_node_index, uint allocated_node_index);
  void copy(NodeDataItems phase, uint requested_node_index, size_t requested, size_t hit);
  void print_statistics(outputStream* st = NULL) const;
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1NUMASTATS_HPP
