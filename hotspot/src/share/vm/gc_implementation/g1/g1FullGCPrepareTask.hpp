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

#ifndef SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCPREPARETASK_HPP
#define SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCPREPARETASK_HPP

#include "gc_implementation/g1/g1FullGCTask.hpp"
#include "utilities/growableArray.hpp"

class G1FullGCHeapRegionClaimer;
class HeapRegion;

class G1FullGCPrepareTask : public G1FullGCTask {
 private:
  G1FullGCHeapRegionClaimer*   _claimer;
  uint                         _num_workers;
  GrowableArray<HeapRegion*>** _dead_humongous_regions;

 public:
  G1FullGCPrepareTask(G1FullCollector* collector,
                      G1FullGCHeapRegionClaimer* claimer,
                      uint num_workers);
  ~G1FullGCPrepareTask();

  virtual void work(uint worker_id);

  GrowableArray<HeapRegion*>* dead_humongous_regions(uint worker_id) const {
    assert(worker_id < _num_workers, "worker_id out of range");
    return _dead_humongous_regions[worker_id];
  }
};

#endif // SHARE_VM_GC_IMPLEMENTATION_G1_G1FULLGCPREPARETASK_HPP
