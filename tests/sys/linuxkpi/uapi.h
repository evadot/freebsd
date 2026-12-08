/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * The part of the Linux DRM, dma-buf and sync_file userspace API that
 * dmabuftest uses.  The layouts and the ioctl numbers are the stable
 * kernel ABI, copied from the headers of libdrm (drm.h, drm_mode.h) and of
 * drm-kmod (uapi/linux/dma-buf.h, uapi/linux/sync_file.h), so that the test
 * needs no libdrm and no Linux header to build.  `make check-uapi` compares
 * the DRM part with the libdrm headers when they are installed.
 */

#ifndef DMABUFTEST_UAPI_H
#define	DMABUFTEST_UAPI_H

#include <sys/ioccom.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>

/* drm.h */
#define	DRM_IOCTL_BASE		'd'
#define	DRM_IOWR(nr, type)	_IOWR(DRM_IOCTL_BASE, nr, type)
#define	DRM_IOW(nr, type)	_IOW(DRM_IOCTL_BASE, nr, type)

struct drm_version {
	int	version_major;
	int	version_minor;
	int	version_patchlevel;
	size_t	name_len;
	char	*name;
	size_t	date_len;
	char	*date;
	size_t	desc_len;
	char	*desc;
};

struct drm_gem_close {
	uint32_t handle;
	uint32_t pad;
};

struct drm_get_cap {
	uint64_t capability;
	uint64_t value;
};

struct drm_prime_handle {
	uint32_t handle;
	uint32_t flags;
	int32_t	fd;
};

struct drm_syncobj_create {
	uint32_t handle;
	uint32_t flags;
};

struct drm_syncobj_destroy {
	uint32_t handle;
	uint32_t pad;
};

struct drm_syncobj_handle {
	uint32_t handle;
	uint32_t flags;
	int32_t	fd;
	uint32_t pad;
	uint64_t point;
};

struct drm_syncobj_transfer {
	uint32_t src_handle;
	uint32_t dst_handle;
	uint64_t src_point;
	uint64_t dst_point;
	uint32_t flags;
	uint32_t pad;
};

struct drm_syncobj_wait {
	uint64_t handles;
	int64_t	timeout_nsec;		/* absolute, CLOCK_MONOTONIC */
	uint32_t count_handles;
	uint32_t flags;
	uint32_t first_signaled;
	uint32_t pad;
	uint64_t deadline_nsec;
};

struct drm_syncobj_timeline_wait {
	uint64_t handles;
	uint64_t points;
	int64_t	timeout_nsec;		/* absolute, CLOCK_MONOTONIC */
	uint32_t count_handles;
	uint32_t flags;
	uint32_t first_signaled;
	uint32_t pad;
	uint64_t deadline_nsec;
};

struct drm_syncobj_eventfd {
	uint32_t handle;
	uint32_t flags;
	uint64_t point;
	int32_t	fd;
	uint32_t pad;
};

struct drm_syncobj_array {
	uint64_t handles;
	uint32_t count_handles;
	uint32_t pad;
};

struct drm_syncobj_timeline_array {
	uint64_t handles;
	uint64_t points;
	uint32_t count_handles;
	uint32_t flags;
};

#define	DRM_IOCTL_VERSION		DRM_IOWR(0x00, struct drm_version)
#define	DRM_IOCTL_GEM_CLOSE		DRM_IOW(0x09, struct drm_gem_close)
#define	DRM_IOCTL_GET_CAP		DRM_IOWR(0x0c, struct drm_get_cap)
#define	DRM_IOCTL_PRIME_HANDLE_TO_FD	DRM_IOWR(0x2d, struct drm_prime_handle)
#define	DRM_IOCTL_PRIME_FD_TO_HANDLE	DRM_IOWR(0x2e, struct drm_prime_handle)
#define	DRM_IOCTL_SYNCOBJ_CREATE	DRM_IOWR(0xBF, struct drm_syncobj_create)
#define	DRM_IOCTL_SYNCOBJ_DESTROY	DRM_IOWR(0xC0, struct drm_syncobj_destroy)
#define	DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD	DRM_IOWR(0xC1, struct drm_syncobj_handle)
#define	DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE	DRM_IOWR(0xC2, struct drm_syncobj_handle)
#define	DRM_IOCTL_SYNCOBJ_WAIT		DRM_IOWR(0xC3, struct drm_syncobj_wait)
#define	DRM_IOCTL_SYNCOBJ_RESET		DRM_IOWR(0xC4, struct drm_syncobj_array)
#define	DRM_IOCTL_SYNCOBJ_SIGNAL	DRM_IOWR(0xC5, struct drm_syncobj_array)
#define	DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT	DRM_IOWR(0xCA, struct drm_syncobj_timeline_wait)
#define	DRM_IOCTL_SYNCOBJ_QUERY		DRM_IOWR(0xCB, struct drm_syncobj_timeline_array)
#define	DRM_IOCTL_SYNCOBJ_TRANSFER	DRM_IOWR(0xCC, struct drm_syncobj_transfer)
#define	DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL DRM_IOWR(0xCD, struct drm_syncobj_timeline_array)
#define	DRM_IOCTL_SYNCOBJ_EVENTFD	DRM_IOWR(0xCF, struct drm_syncobj_eventfd)

#define	DRM_CAP_PRIME			0x5
#define	DRM_PRIME_CAP_IMPORT		0x1
#define	DRM_PRIME_CAP_EXPORT		0x2
#define	DRM_CAP_SYNCOBJ			0x13
#define	DRM_CAP_SYNCOBJ_TIMELINE	0x14

#define	DRM_RDWR			O_RDWR
#define	DRM_CLOEXEC			O_CLOEXEC

#define	DRM_SYNCOBJ_CREATE_SIGNALED	(1 << 0)
#define	DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE	(1 << 0)
#define	DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE	(1 << 0)
#define	DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL		(1 << 0)
#define	DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT	(1 << 1)
#define	DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE	(1 << 2)
#define	DRM_SYNCOBJ_QUERY_FLAGS_LAST_SUBMITTED	(1 << 0)

/* drm_mode.h: dumb buffers, the exporter the test uses */
struct drm_mode_create_dumb {
	uint32_t height;
	uint32_t width;
	uint32_t bpp;
	uint32_t flags;
	uint32_t handle;
	uint32_t pitch;
	uint64_t size;
};

struct drm_mode_map_dumb {
	uint32_t handle;
	uint32_t pad;
	uint64_t offset;
};

struct drm_mode_destroy_dumb {
	uint32_t handle;
};

#define	DRM_IOCTL_MODE_CREATE_DUMB	DRM_IOWR(0xB2, struct drm_mode_create_dumb)
#define	DRM_IOCTL_MODE_MAP_DUMB		DRM_IOWR(0xB3, struct drm_mode_map_dumb)
#define	DRM_IOCTL_MODE_DESTROY_DUMB	DRM_IOWR(0xB4, struct drm_mode_destroy_dumb)

/* linux/dma-buf.h */
#define	DMA_BUF_BASE			'b'

struct dma_buf_sync {
	uint64_t flags;
};

#define	DMA_BUF_SYNC_READ		(1 << 0)
#define	DMA_BUF_SYNC_WRITE		(2 << 0)
#define	DMA_BUF_SYNC_RW			(DMA_BUF_SYNC_READ | DMA_BUF_SYNC_WRITE)
#define	DMA_BUF_SYNC_START		(0 << 2)
#define	DMA_BUF_SYNC_END		(1 << 2)

struct dma_buf_export_sync_file {
	uint32_t flags;
	int32_t	fd;
};

struct dma_buf_import_sync_file {
	uint32_t flags;
	int32_t	fd;
};

#define	DMA_BUF_IOCTL_SYNC		_IOW(DMA_BUF_BASE, 0, struct dma_buf_sync)
#define	DMA_BUF_IOCTL_EXPORT_SYNC_FILE	_IOWR(DMA_BUF_BASE, 2, struct dma_buf_export_sync_file)
#define	DMA_BUF_IOCTL_IMPORT_SYNC_FILE	_IOW(DMA_BUF_BASE, 3, struct dma_buf_import_sync_file)

/* linux/sync_file.h */
struct sync_merge_data {
	char	name[32];
	int32_t	fd2;
	int32_t	fence;
	uint32_t flags;
	uint32_t pad;
};

struct sync_fence_info {
	char	obj_name[32];
	char	driver_name[32];
	int32_t	status;
	uint32_t flags;
	uint64_t timestamp_ns;
};

struct sync_file_info {
	char	name[32];
	int32_t	status;
	uint32_t flags;
	uint32_t num_fences;
	uint32_t pad;
	uint64_t sync_fence_info;
};

#define	SYNC_IOC_MAGIC			'>'
#define	SYNC_IOC_MERGE			_IOWR(SYNC_IOC_MAGIC, 3, struct sync_merge_data)
#define	SYNC_IOC_FILE_INFO		_IOWR(SYNC_IOC_MAGIC, 4, struct sync_file_info)

/* linux/sw_sync.h: the fence source of the test device sw_sync (sw_sync/) */
struct sw_sync_create_fence_data {
	uint32_t value;
	char	name[32];
	int32_t	fence;
};

#define	SW_SYNC_IOC_MAGIC		'W'
#define	SW_SYNC_IOC_CREATE_FENCE	_IOWR(SW_SYNC_IOC_MAGIC, 0, struct sw_sync_create_fence_data)
#define	SW_SYNC_IOC_INC			_IOW(SW_SYNC_IOC_MAGIC, 1, uint32_t)

#endif /* DMABUFTEST_UAPI_H */
