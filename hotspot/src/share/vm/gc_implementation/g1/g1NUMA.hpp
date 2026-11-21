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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1NUMA_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1NUMA_HPP

#include "gc_implementation/g1/g1NUMAStats.hpp"
#include "memory/allocation.hpp"
#include "utilities/globalDefinitions.hpp"

class outputStream;

struct G1NodeIndex {
  // Valid active node indices lie in [0, num_active_nodes() - 1].
  static const uint InvalidNodeIndex = UINT_MAX;
  static const uint AnyNodeIndex     = InvalidNodeIndex - 1;
  static const uint UnknownNodeIndex = InvalidNodeIndex - 2;
};

// Manages NUMA node mappings, thread/address queries, region-to-node preference,
// OS memory binding requests, and optional G1NUMAStats for JEP 345.
class G1NUMA : public CHeapObj<mtGC> {
  static G1NUMA* _numa;

  // Mapping from OS NUMA node ID -> compact G1 node index.
  uint* _node_id_to_index_map;
  int   _len_node_id_to_index_map;

  // Mapping from compact G1 node index -> OS NUMA node ID.
  int*  _node_ids;
  uint  _num_active_node_ids;

  size_t _region_size;
  size_t _page_size;

  volatile uint _next_node_index;

  G1NUMAStats* _stats;

  G1NUMA();
  void initialize(bool use_numa);
  void initialize_without_numa(bool create_stats);

  inline uint index_of_node_id(int numa_id) const;

 public:
  static G1NUMA* numa() { return _numa; }
  static G1NUMA* create();

  ~G1NUMA();

  // Enabled when multi-node NUMA topology is active (> 1 node).
  bool is_enabled() const { return _num_active_node_ids > 1; }

  // Must be called before heap expansion so region/page granularity is exact.
  void set_region_info(size_t region_size, size_t page_size);

  size_t page_size() const {
    assert(_page_size > 0, "page_size not initialized");
    return _page_size;
  }

  uint num_active_nodes() const { return _num_active_node_ids; }
  const int* numa_ids() const { return _node_ids; }

  inline bool is_valid_node_index(uint node_index) const;
  inline int  node_id_of_index(uint node_index) const;

  // Returns valid active node index [0, num_active_nodes() - 1] for current thread.
  uint index_of_current_thread() const;

  // Returns valid active node index or UnknownNodeIndex for unfaulted/unmapped addr.
  uint index_of_address(HeapWord* addr) const;

  // Returns preferred active node index for a heap region index.
  uint preferred_node_index_for_index(uint region_index) const;

  // Round-robin active node index (lock-free).
  uint next_node_index();

  // Bind virtual memory range [aligned_address, aligned_address + size_in_bytes)
  // to node_index via MPOL_PREFERRED (or interleave if AnyNodeIndex).
  void request_memory_on_node(void* aligned_address, size_t size_in_bytes, uint node_index);

  // NUMA statistics helpers
  bool has_stats() const { return _stats != NULL; }
  void update_statistics(G1NUMAStats::NodeDataItems phase,
                         uint requested_node_index,
                         uint allocated_node_index);
  void copy_statistics(G1NUMAStats::NodeDataItems phase,
                       uint requested_node_index,
                       size_t requested,
                       size_t hit);
  void print_statistics(outputStream* st = NULL) const;
  void print_on(outputStream* st) const;
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1NUMA_HPP
