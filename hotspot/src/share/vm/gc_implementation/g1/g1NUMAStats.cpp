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
#include "gc_implementation/g1/g1NUMAStats.hpp"
#include "memory/allocation.inline.hpp"
#include "runtime/atomic.inline.hpp"
#include "utilities/ostream.hpp"

G1NUMAStats::NodeDataArray::NodeDataArray(uint num_nodes) :
  _num_nodes(num_nodes),
  _hit(NULL),
  _requested(NULL) {
  assert(_num_nodes > 0, "Number of nodes must be positive");
  _hit = NEW_C_HEAP_ARRAY(size_t, _num_nodes, mtGC);
  _requested = NEW_C_HEAP_ARRAY(size_t, _num_nodes, mtGC);
  clear();
}

G1NUMAStats::NodeDataArray::~NodeDataArray() {
  FREE_C_HEAP_ARRAY(size_t, _hit, mtGC);
  FREE_C_HEAP_ARRAY(size_t, _requested, mtGC);
}

void G1NUMAStats::NodeDataArray::clear() {
  for (uint i = 0; i < _num_nodes; i++) {
    _hit[i] = 0;
    _requested[i] = 0;
  }
}

void G1NUMAStats::NodeDataArray::update(uint requested_node_index, uint allocated_node_index) {
  if (requested_node_index < _num_nodes) {
    Atomic::add_ptr((intptr_t)1, (volatile intptr_t*)&_requested[requested_node_index]);
    if (requested_node_index == allocated_node_index) {
      Atomic::add_ptr((intptr_t)1, (volatile intptr_t*)&_hit[requested_node_index]);
    }
  }
}

void G1NUMAStats::NodeDataArray::add(uint requested_node_index, size_t requested, size_t hit) {
  if (requested_node_index < _num_nodes) {
    if (requested > 0) {
      Atomic::add_ptr((intptr_t)requested, (volatile intptr_t*)&_requested[requested_node_index]);
    }
    if (hit > 0) {
      Atomic::add_ptr((intptr_t)hit, (volatile intptr_t*)&_hit[requested_node_index]);
    }
  }
}

size_t G1NUMAStats::NodeDataArray::hit(uint node_index) const {
  return node_index < _num_nodes ? _hit[node_index] : 0;
}

size_t G1NUMAStats::NodeDataArray::requested(uint node_index) const {
  return node_index < _num_nodes ? _requested[node_index] : 0;
}

void G1NUMAStats::NodeDataArray::create_hit_rate(size_t* hit_total, size_t* req_total, double* rate) const {
  size_t hits = 0;
  size_t reqs = 0;
  for (uint i = 0; i < _num_nodes; i++) {
    hits += _hit[i];
    reqs += _requested[i];
  }
  *hit_total = hits;
  *req_total = reqs;
  *rate = (reqs > 0) ? ((double)hits / (double)reqs) * 100.0 : 0.0;
}

G1NUMAStats::G1NUMAStats(const int* node_ids, uint num_node_ids) :
  _node_ids(node_ids),
  _num_node_ids(num_node_ids) {
  for (int i = 0; i < NodeDataItemsSentinel; i++) {
    _node_data[i] = new NodeDataArray(_num_node_ids);
  }
}

G1NUMAStats::~G1NUMAStats() {
  for (int i = 0; i < NodeDataItemsSentinel; i++) {
    delete _node_data[i];
  }
}

void G1NUMAStats::clear(NodeDataItems phase) {
  assert(phase >= 0 && phase < NodeDataItemsSentinel, "Invalid phase");
  _node_data[phase]->clear();
}

void G1NUMAStats::update(NodeDataItems phase, uint requested_node_index, uint allocated_node_index) {
  assert(phase >= 0 && phase < NodeDataItemsSentinel, "Invalid phase");
  _node_data[phase]->update(requested_node_index, allocated_node_index);
}

void G1NUMAStats::copy(NodeDataItems phase, uint requested_node_index, size_t requested, size_t hit) {
  assert(phase >= 0 && phase < NodeDataItemsSentinel, "Invalid phase");
  _node_data[phase]->add(requested_node_index, requested, hit);
}

void G1NUMAStats::print_phase_stats(NodeDataItems phase, const char* title, outputStream* st) const {
  NodeDataArray* data = _node_data[phase];
  size_t total_hits = 0;
  size_t total_reqs = 0;
  double total_rate = 0.0;
  data->create_hit_rate(&total_hits, &total_reqs, &total_rate);

  st->print("   [NUMA %s: Total: " SIZE_FORMAT "/" SIZE_FORMAT " (%.1f%%)",
            title, total_hits, total_reqs, total_rate);
  for (uint i = 0; i < _num_node_ids; i++) {
    size_t h = data->hit(i);
    size_t r = data->requested(i);
    double pct = (r > 0) ? ((double)h / (double)r) * 100.0 : 0.0;
    st->print(", %d: " SIZE_FORMAT "/" SIZE_FORMAT " (%.1f%%)",
              _node_ids[i], h, r, pct);
  }
  st->print_cr("]");
}

void G1NUMAStats::print_statistics(outputStream* st) const {
  outputStream* out = (st != NULL) ? st : gclog_or_tty;
  print_phase_stats(NewRegionAlloc, "New Region Alloc", out);
  print_phase_stats(LocalObjProcessAtCopyToSurv, "Copy to Survivor", out);
}
