#!/bin/sh
#
# Tests of linuxkpi_dmabuf (dma-buf, sync_file, DRM syncobj) through the
# userspace API of a DRM driver.  They need a DRM device node, and the
# swsync tests need the sw_sync module: without them the tests are skipped.
#
# SPDX-License-Identifier: BSD-2-Clause

dir=$(dirname "$0")

# Best effort, the swsync tests skip themselves without the device.
if [ ! -c /dev/sw_sync ]; then
	kldload -n sw_sync >/dev/null 2>&1
fi

exec "${dir}/dmabuf_helper" -T
