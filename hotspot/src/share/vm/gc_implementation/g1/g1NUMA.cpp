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

#include "precompiled.hpp"
#include "gc_implementation/g1/g1NUMA.inline.hpp"
#include "gc_implementation/g1/heapRegion.hpp"
#include "memory/allocation.inline.hpp"
#include "runtime/atomic.inline.hpp"
#include "runtime/os.hpp"
#include "runtime/thread.inline.hpp"
#include "utilities/ostream.hpp"

G1NUMA* G1NUMA::_numa = NULL;

G1NUMA::G1NUMA() :
  _node_id_to_index_map(NULL),
  _len_node_id_to_index_map(0),
  _node_ids(NULL),
  _num_active_node_ids(1),
  _region_size(HeapRegion::GrainBytes),
  _page_size((size_t)os::vm_page_size()),
  _next_node_index(0),
  _stats(NULL) {
}

G1NUMA::~G1NUMA() {
  delete _stats;
  FREE_C_HEAP_ARRAY(int, _node_ids, mtGC);
  if (_node_id_to_index_map != NULL) {
    FREE_C_HEAP_ARRAY(uint, _node_id_to_index_map, mtGC);
  }
}

G1NUMA* G1NUMA::create() {
  guarantee(_numa == NULL, "G1NUMA already created");
  _numa = new G1NUMA();
  _numa->initialize(UseNUMA);
  return _numa;
}

void G1NUMA::initialize_without_numa(bool create_stats) {
  _num_active_node_ids = 1;
  _node_ids = NEW_C_HEAP_ARRAY(int, 1, mtGC);
  _node_ids[0] = 0;
  _node_id_to_index_map = NULL;
  _len_node_id_to_index_map = 0;
  if (create_stats) {
    _stats = new G1NUMAStats(_node_ids, _num_active_node_ids);
  }
}

void G1NUMA::initialize(bool use_numa) {
  if (!use_numa) {
    initialize_without_numa(false);
    return;
  }

  size_t num_node_ids = os::numa_get_groups_num();
  if (num_node_ids == 0 || (int)num_node_ids <= 1) {
    // Single-node or ForceNUMA fallback without multi-node hardware.
    initialize_without_numa(true);
    return;
  }

  int* node_ids = NEW_C_HEAP_ARRAY(int, num_node_ids, mtGC);
  size_t num_active = os::numa_get_leaf_groups(node_ids, num_node_ids);
  if (num_active <= 1 || num_active > num_node_ids) {
    FREE_C_HEAP_ARRAY(int, node_ids, mtGC);
    initialize_without_numa(true);
    return;
  }

  int max_node_id = 0;
  for (size_t i = 0; i < num_active; i++) {
    if (node_ids[i] < 0) {
      FREE_C_HEAP_ARRAY(int, node_ids, mtGC);
      initialize_without_numa(true);
      return;
    }
    max_node_id = MAX2(max_node_id, node_ids[i]);
  }

  _num_active_node_ids = (uint)num_active;
  _len_node_id_to_index_map = max_node_id + 1;
  _node_ids = NEW_C_HEAP_ARRAY(int, _num_active_node_ids, mtGC);
  _node_id_to_index_map = NEW_C_HEAP_ARRAY(uint, _len_node_id_to_index_map, mtGC);

  for (int i = 0; i < _len_node_id_to_index_map; i++) {
    _node_id_to_index_map[i] = G1NodeIndex::InvalidNodeIndex;
  }
  for (uint i = 0; i < _num_active_node_ids; i++) {
    _node_ids[i] = node_ids[i];
    _node_id_to_index_map[node_ids[i]] = i;
  }
  FREE_C_HEAP_ARRAY(int, node_ids, mtGC);

  _stats = new G1NUMAStats(_node_ids, _num_active_node_ids);
}

void G1NUMA::set_region_info(size_t region_size, size_t page_size) {
  assert(region_size > 0 && is_power_of_2(region_size), "region_size must be power of 2");
  assert(page_size > 0 && is_power_of_2(page_size), "page_size must be power of 2");
  _region_size = region_size;
  _page_size = page_size;
}

uint G1NUMA::index_of_current_thread() const {
  if (!is_enabled()) {
    return 0;
  }
  Thread* t = Thread::current();
  int lgrp_id = t->lgrp_id();
  if (lgrp_id == -1 || !os::numa_has_group_homing()) {
    lgrp_id = os::numa_get_group_id();
    t->set_lgrp_id(lgrp_id);
  }
  uint idx = index_of_node_id(lgrp_id);
  return is_valid_node_index(idx) ? idx : 0;
}

uint G1NUMA::index_of_address(HeapWord* addr) const {
  if (!is_enabled()) {
    return 0;
  }
  int numa_id = os::numa_get_group_id((void*)addr);
  if (numa_id == -1) {
    return G1NodeIndex::UnknownNodeIndex;
  }
  uint idx = index_of_node_id(numa_id);
  return is_valid_node_index(idx) ? idx : G1NodeIndex::UnknownNodeIndex;
}

uint G1NUMA::preferred_node_index_for_index(uint region_index) const {
  if (!is_enabled()) {
    return 0;
  }
  if (_region_size >= _page_size) {
    return region_index % _num_active_node_ids;
  }
  uint regions_per_page = (uint)(_page_size / _region_size);
  return (region_index / regions_per_page) % _num_active_node_ids;
}

uint G1NUMA::next_node_index() {
  if (!is_enabled()) {
    return 0;
  }
  uint cur;
  uint next;
  do {
    cur = _next_node_index;
    next = (cur + 1 == _num_active_node_ids) ? 0 : (cur + 1);
  } while (Atomic::cmpxchg(next, &_next_node_index, cur) != cur);
  return cur;
}

void G1NUMA::request_memory_on_node(void* aligned_address, size_t size_in_bytes, uint node_index) {
  if (!is_enabled() || size_in_bytes == 0) {
    return;
  }
  assert(is_ptr_aligned(aligned_address, _page_size),
         err_msg("address " PTR_FORMAT " is not aligned to page size " SIZE_FORMAT,
                 p2i(aligned_address), _page_size));
  assert(is_size_aligned(size_in_bytes, _page_size),
         err_msg("size " SIZE_FORMAT " is not aligned to page size " SIZE_FORMAT,
                 size_in_bytes, _page_size));

  if (node_index == G1NodeIndex::AnyNodeIndex) {
    os::numa_make_global((char*)aligned_address, size_in_bytes);
  } else {
    assert(is_valid_node_index(node_index),
           err_msg("invalid node_index: %u", node_index));
    os::numa_make_local((char*)aligned_address, size_in_bytes, _node_ids[node_index]);
  }
}

void G1NUMA::update_statistics(G1NUMAStats::NodeDataItems phase,
                               uint requested_node_index,
                               uint allocated_node_index) {
  if (_stats != NULL) {
    _stats->update(phase, requested_node_index, allocated_node_index);
  }
}

void G1NUMA::copy_statistics(G1NUMAStats::NodeDataItems phase,
                             uint requested_node_index,
                             size_t requested,
                             size_t hit) {
  if (_stats != NULL) {
    _stats->copy(phase, requested_node_index, requested, hit);
  }
}

void G1NUMA::print_statistics(outputStream* st) const {
  if (_stats != NULL) {
    _stats->print_statistics(st);
  }
}

void G1NUMA::print_on(outputStream* st) const {
  st->print("  NUMA active nodes (%u):", _num_active_node_ids);
  for (uint i = 0; i < _num_active_node_ids; i++) {
    st->print(" %d", _node_ids[i]);
  }
  st->cr();
  if (_stats != NULL) {
    _stats->print_statistics(st);
  }
}
