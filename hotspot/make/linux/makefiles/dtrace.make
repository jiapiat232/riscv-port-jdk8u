#
# Copyright (c) 2005, 2012, Oracle and/or its affiliates. All rights reserved.
# Copyright (c) 2012 Red Hat, Inc.
# DO NOT ALTER OR REMOVE COPYRIGHT NOTICES OR THIS FILE HEADER.
#
# This code is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License version 2 only, as
# published by the Free Software Foundation.
#
# This code is distributed in the hope that it will be useful, but WITHOUT
# ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
# FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
# version 2 for more details (a copy is included in the LICENSE file that
# accompanied this code).
#
# You should have received a copy of the GNU General Public License version
# 2 along with this work; if not, write to the Free Software Foundation,
# Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301 USA.
#
# Please contact Oracle, 500 Oracle Parkway, Redwood Shores, CA 94065 USA
# or visit www.oracle.com if you need additional information or have any
# questions.
#  
#

# Linux does not build jvm_db
LIBJVM_DB =

# Only OPENJDK builds test and support SDT probes currently.
ifndef OPENJDK
REASON = "This JDK does not support SDT probes"
else

# We need a recent GCC for the default (4.4 or later)
ifeq "$(shell expr \( \( $(CC_VER_MAJOR) = 4 \) \& \( $(CC_VER_MINOR) \>= 4 \) \) \| \( $(CC_VER_MAJOR) \>= 5 \) )" "0"
REASON = "gcc version is too old"
else

# But it does have a SystemTap dtrace compatible sys/sdt.h
ifneq ($(ALT_SDT_H),)
  SDT_H_FILE = $(ALT_SDT_H)
  DTRACE_ENABLED = $(shell test -f "$(SDT_H_FILE)" && echo "$(SDT_H_FILE)")
  REASON = "$(SDT_H_FILE) not found"
  ifneq ($(DTRACE_ENABLED),)
    ifneq ($(filter %/sys/sdt.h,$(SDT_H_FILE)),)
      SDT_H_INC = $(patsubst %/sys/sdt.h,%,$(SDT_H_FILE))
      ifneq ($(filter-out /usr/include /usr/$(CROSS_COMPILE_ARCH)-linux-gnu/include,$(SDT_H_INC)),)
        CFLAGS += -idirafter $(SDT_H_INC)
      endif
    endif
  endif
else
  SDT_ARCH := $(if $(OPENJDK_TARGET_CPU),$(OPENJDK_TARGET_CPU),$(CROSS_COMPILE_ARCH))
  SDT_SYSROOT := $(patsubst --sysroot=%,%,$(subst ",,$(filter --sysroot=%,$(SYSROOT_CFLAGS) $(EXTRA_CFLAGS))))
  ifneq ($(filter-out /,$(SDT_SYSROOT)),)
    SDT_H_CANDIDATES := \
      $(SDT_SYSROOT)/usr/include/$(SDT_ARCH)-linux-gnu/sys/sdt.h \
      $(SDT_SYSROOT)/usr/include/sys/sdt.h
  else ifneq ($(CROSS_COMPILE_ARCH),)
    SDT_H_CANDIDATES := \
      /usr/$(SDT_ARCH)-linux-gnu/include/sys/sdt.h \
      /usr/include/$(SDT_ARCH)-linux-gnu/sys/sdt.h
  else
    SDT_H_CANDIDATES := /usr/include/sys/sdt.h
  endif
  SDT_H_FILE := $(firstword $(wildcard $(SDT_H_CANDIDATES)))
  ifeq ($(SDT_H_FILE),)
    DTRACE_ENABLED =
    REASON = "sys/sdt.h not found in $(strip $(SDT_H_CANDIDATES))"
  else
    DTRACE_ENABLED = $(SDT_H_FILE)
    REASON = "$(SDT_H_FILE) not found"
  endif
endif

ifneq ($(DTRACE_ENABLED),)
  CFLAGS += -DDTRACE_ENABLED
endif

endif
endif

# Phony target used in vm.make build target to check whether enabled.
.PHONY: dtraceCheck
ifeq ($(DTRACE_ENABLED),)
dtraceCheck:
	$(QUIETLY) echo "**NOTICE** Dtrace support disabled: $(REASON)"
else
dtraceCheck:
endif

# It doesn't support HAVE_DTRACE_H though.

