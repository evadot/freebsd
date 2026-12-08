/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/* The DRM side: the node, dumb buffers and PRIME, syncobjs, by ioctl. */

#include <sys/ioctl.h>
#include <sys/types.h>

#include <errno.h>
#include <poll.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dmabuftest.h"

int
drm_open_node(const char *path)
{
	char name[32];
	int fd, i;

	if (path != NULL)
		return (open(path, O_RDWR | O_CLOEXEC));
	fd = -1;
	for (i = 0; i < 4 && fd == -1; i++) {
		snprintf(name, sizeof(name), "/dev/dri/card%d", i);
		fd = open(name, O_RDWR | O_CLOEXEC);
	}
	return (fd);
}

/* The name of the DRM driver behind fd ("i915", "amdgpu"), "?" when unknown. */
void
drm_driver_name(int fd, char *buf, size_t len)
{
	struct drm_version v;

	memset(&v, 0, sizeof(v));
	snprintf(buf, len, "?");
	v.name = buf;
	v.name_len = len - 1;
	if (ioctl(fd, DRM_IOCTL_VERSION, &v) == -1) {
		snprintf(buf, len, "?");
		return;
	}
	buf[v.name_len < len - 1 ? v.name_len : len - 1] = '\0';
}

int
drm_cap(uint64_t cap, uint64_t *value)
{
	struct drm_get_cap c = { .capability = cap };

	if (ioctl(drm_fd, DRM_IOCTL_GET_CAP, &c) == -1)
		return (-1);
	*value = c.value;
	return (0);
}

/* A dumb buffer of bytes (a multiple of 1024): 256 pixels of 32 bits per row. */
int
dumb_new(struct dumb *d, uint32_t bytes)
{
	struct drm_mode_create_dumb c = {
		.width = 256,
		.height = bytes / 1024,
		.bpp = 32,
	};

	d->dmabuf = -1;
	if (ioctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) == -1)
		return (-1);
	d->handle = c.handle;
	d->size = c.size;
	return (0);
}

int
dumb_export(struct dumb *d)
{
	struct drm_prime_handle p = {
		.handle = d->handle,
		.flags = DRM_CLOEXEC | DRM_RDWR,
		.fd = -1,
	};

	if (ioctl(drm_fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p) == -1)
		return (-1);
	d->dmabuf = p.fd;
	return (0);
}

int
dumb_map_offset(const struct dumb *d, uint64_t *offset)
{
	struct drm_mode_map_dumb m = { .handle = d->handle };

	if (ioctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &m) == -1)
		return (-1);
	*offset = m.offset;
	return (0);
}

void
dumb_free(struct dumb *d)
{
	struct drm_mode_destroy_dumb c = { .handle = d->handle };

	if (d->dmabuf != -1)
		close(d->dmabuf);
	d->dmabuf = -1;
	ioctl(drm_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &c);
}

int
prime_import_fd(int drmfd, int dmabuf, uint32_t *handle)
{
	struct drm_prime_handle p = { .fd = dmabuf };

	if (ioctl(drmfd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &p) == -1)
		return (-1);
	*handle = p.handle;
	return (0);
}

int
prime_import(int dmabuf, uint32_t *handle)
{

	return (prime_import_fd(drm_fd, dmabuf, handle));
}

int
gem_close(uint32_t handle)
{
	struct drm_gem_close c = { .handle = handle };

	return (ioctl(drm_fd, DRM_IOCTL_GEM_CLOSE, &c));
}

/* 0 when the driver has syncobjs (and timelines), else -1 with the reason. */
int
need_syncobj(bool timeline, char *why, size_t len)
{
	uint64_t v;

	if (drm_cap(DRM_CAP_SYNCOBJ, &v) == -1 || v == 0) {
		snprintf(why, len, "the driver has no syncobj support");
		return (-1);
	}
	if (timeline && (drm_cap(DRM_CAP_SYNCOBJ_TIMELINE, &v) == -1 ||
	    v == 0)) {
		snprintf(why, len, "the driver has no timeline syncobj "
		    "support");
		return (-1);
	}
	return (0);
}

int
so_create(uint32_t flags, uint32_t *handle)
{
	struct drm_syncobj_create c = { .flags = flags };

	if (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_CREATE, &c) == -1)
		return (-1);
	*handle = c.handle;
	return (0);
}

int
so_destroy(uint32_t handle)
{
	struct drm_syncobj_destroy d = { .handle = handle };

	return (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_DESTROY, &d));
}

static int
so_array(unsigned long cmd, uint32_t handle)
{
	struct drm_syncobj_array a = {
		.handles = (uintptr_t)&handle,
		.count_handles = 1,
	};

	return (ioctl(drm_fd, cmd, &a));
}

int
so_signal(uint32_t handle)
{

	return (so_array(DRM_IOCTL_SYNCOBJ_SIGNAL, handle));
}

int
so_reset(uint32_t handle)
{

	return (so_array(DRM_IOCTL_SYNCOBJ_RESET, handle));
}

int
so_tl_signal(uint32_t handle, uint64_t point)
{
	struct drm_syncobj_timeline_array a = {
		.handles = (uintptr_t)&handle,
		.points = (uintptr_t)&point,
		.count_handles = 1,
	};

	return (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL, &a));
}

int
so_query(uint32_t handle, uint64_t *point, uint32_t flags)
{
	struct drm_syncobj_timeline_array a = {
		.handles = (uintptr_t)&handle,
		.points = (uintptr_t)point,
		.count_handles = 1,
		.flags = flags,
	};

	return (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_QUERY, &a));
}

/* The ioctl takes an absolute CLOCK_MONOTONIC time. */
int
so_wait_abs(uint32_t handle, uint32_t flags, int64_t abs_ns)
{
	struct drm_syncobj_wait w = {
		.handles = (uintptr_t)&handle,
		.timeout_nsec = abs_ns,
		.count_handles = 1,
		.flags = flags,
	};

	return (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_WAIT, &w));
}

/* The timeout of so_wait() is relative, in ms. */
int
so_wait(uint32_t handle, uint32_t flags, int ms)
{

	return (so_wait_abs(handle, flags, deadline_ns(ms)));
}

int
so_tl_wait(uint32_t handle, uint64_t point, uint32_t flags, int ms)
{
	struct drm_syncobj_timeline_wait w = {
		.handles = (uintptr_t)&handle,
		.points = (uintptr_t)&point,
		.timeout_nsec = deadline_ns(ms),
		.count_handles = 1,
		.flags = flags,
	};

	return (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT, &w));
}

int
so_export_fd(uint32_t handle, uint32_t flags)
{
	struct drm_syncobj_handle h = { .handle = handle, .flags = flags,
	    .fd = -1 };

	if (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD, &h) == -1)
		return (-1);
	return (h.fd);
}

/*
 * Without IMPORT_SYNC_FILE the handle is returned in *handle; with it *handle
 * is an existing syncobj that takes the fence of the sync_file.
 */
int
so_import_fd(int fd, uint32_t flags, uint32_t *handle)
{
	struct drm_syncobj_handle h = { .flags = flags, .fd = fd,
	    .handle = (flags & DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE)
	    != 0 ? *handle : 0 };

	if (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &h) == -1)
		return (-1);
	*handle = h.handle;
	return (0);
}

int
so_eventfd(uint32_t handle, uint64_t point, uint32_t flags, int efd)
{
	struct drm_syncobj_eventfd e = {
		.handle = handle,
		.flags = flags,
		.point = point,
		.fd = efd,
	};

	return (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_EVENTFD, &e));
}

/* A thread that signals a syncobj after a delay, for the wait tests. */
static void *
signal_thread(void *arg)
{
	struct delayed *d = arg;

	usleep((useconds_t)d->delay_ms * 1000);
	if (d->point == 0)
		so_signal(d->handle);
	else
		so_tl_signal(d->handle, d->point);
	return (d);
}

int
signal_later(const struct delayed *d, void **thread)
{
	struct delayed *copy;
	pthread_t *th;

	copy = malloc(sizeof(*copy));
	th = malloc(sizeof(*th));
	if (copy == NULL || th == NULL)
		return (-1);
	*copy = *d;
	if (pthread_create(th, NULL, signal_thread, copy) != 0)
		return (-1);
	*thread = th;
	return (0);
}

void
signal_join(void *thread)
{
	pthread_t *th = thread;
	void *copy;

	pthread_join(*th, &copy);
	free(copy);
	free(th);
}

/* sync_file helpers */

int
sf_export(int dmabuf, uint32_t flags)
{
	struct dma_buf_export_sync_file e = { .flags = flags, .fd = -1 };

	if (ioctl(dmabuf, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &e) == -1)
		return (-1);
	return (e.fd);
}

int
sf_import(int dmabuf, uint32_t flags, int syncfile)
{
	struct dma_buf_import_sync_file i = { .flags = flags, .fd = syncfile };

	return (ioctl(dmabuf, DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &i));
}

/* SYNC_IOC_FILE_INFO with room entries for the fences (0: only the count). */
int
sf_info_n(int fd, uint32_t room, struct sfinfo *out)
{
	struct sync_file_info i;

	memset(&i, 0, sizeof(i));
	memset(out, 0, sizeof(*out));
	i.num_fences = room;
	if (room != 0)
		i.sync_fence_info = (uintptr_t)out->fence;
	if (ioctl(fd, SYNC_IOC_FILE_INFO, &i) == -1)
		return (-1);
	out->status = i.status;
	out->nfences = i.num_fences;
	return (0);
}

/* The way userspace does it: ask the count, then the fences. */
int
sf_info(int fd, struct sfinfo *out)
{
	uint32_t n;

	if (sf_info_n(fd, 0, out) == -1)
		return (-1);
	n = out->nfences;
	if (n == 0 || n > 32)
		return (0);
	return (sf_info_n(fd, n, out));
}

int
sf_merge_fds(int a, int b)
{
	struct sync_merge_data m;

	memset(&m, 0, sizeof(m));
	snprintf(m.name, sizeof(m.name), "dmabuftest");
	m.fd2 = b;
	if (ioctl(a, SYNC_IOC_MERGE, &m) == -1)
		return (-1);
	return (m.fence);
}

bool
sf_ready(int fd, int ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };

	return (poll(&p, 1, ms) == 1 && (p.revents & POLLIN) != 0);
}

/* The software fence source. */

int
sw_open(void)
{

	return (open("/dev/sw_sync", O_RDWR | O_CLOEXEC));
}

int
sw_fence(int timeline, uint32_t value)
{
	struct sw_sync_create_fence_data d;

	memset(&d, 0, sizeof(d));
	d.value = value;
	snprintf(d.name, sizeof(d.name), "dmabuftest");
	if (ioctl(timeline, SW_SYNC_IOC_CREATE_FENCE, &d) == -1)
		return (-1);
	return (d.fence);
}

int
sw_inc(int timeline, uint32_t n)
{

	return (ioctl(timeline, SW_SYNC_IOC_INC, &n));
}

/*
 * Give the fence of a sync_file to a syncobj (an existing handle): as its
 * binary fence, or as its point of a timeline syncobj.  The kernel has no
 * "import into a point" (the TIMELINE flags of the fd ioctls are newer than
 * the drm-kmod branches), so a timeline point goes through a temporary
 * binary syncobj and SYNCOBJ_TRANSFER, which is what Mesa does.
 */
int
so_import_point(int syncfile, uint32_t syncobj, uint64_t point, bool timeline)
{
	struct drm_syncobj_handle h = {
		.handle = syncobj,
		.flags = DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE,
		.fd = syncfile,
	};
	struct drm_syncobj_transfer t;
	uint32_t tmp;
	int r, e;

	if (!timeline)
		return (ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &h));
	if (so_create(0, &tmp) == -1)
		return (-1);
	h.handle = tmp;
	r = ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &h);
	if (r == 0) {
		memset(&t, 0, sizeof(t));
		t.src_handle = tmp;
		t.dst_handle = syncobj;
		t.dst_point = point;
		r = ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TRANSFER, &t);
	}
	e = errno;
	so_destroy(tmp);
	errno = e;
	return (r);
}

int
so_wait_multi(const uint32_t *handles, uint32_t n, uint32_t flags, int ms,
    uint32_t *first)
{
	struct drm_syncobj_wait w = {
		.handles = (uintptr_t)handles,
		.timeout_nsec = deadline_ns(ms),
		.count_handles = n,
		.flags = flags,
	};
	int r;

	r = ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_WAIT, &w);
	if (first != NULL)
		*first = w.first_signaled;
	return (r);
}
