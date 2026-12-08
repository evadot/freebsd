/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef DMABUFTEST_H
#define	DMABUFTEST_H

#include <sys/cdefs.h>
#include <sys/types.h>

#include <stdbool.h>
#include <stdint.h>

#include "uapi.h"

/* What a test returns. */
#define	T_PASS	0
#define	T_FAIL	1
#define	T_SKIP	4

struct test {
	const char	*name;
	int		(*fn)(void);
	const char	*known;		/* a known failure: why, else NULL */
	const char	*unsafe;	/* panics the kernel: why, else NULL */
	const char	*unsafe_on;	/* the DRM driver it panics, or "*" */
};

extern int drm_fd;		/* the DRM node, opened for each test */
extern bool verbose;

/* Report: the line printed after the name, and the status to return. */
int	t_pass(const char *fmt, ...) __printflike(1, 2);
int	t_fail(const char *fmt, ...) __printflike(1, 2);
int	t_skip(const char *fmt, ...) __printflike(1, 2);
void	t_note(const char *fmt, ...) __printflike(1, 2);

#define	CHECK(cond, ...) do {						\
	if (!(cond))							\
		return (t_fail(__VA_ARGS__));				\
} while (0)

/* The tables of the test files, each ends with a NULL name. */
extern const struct test dmabuf_tests[];
extern const struct test syncfile_tests[];
extern const struct test syncobj_tests[];
extern const struct test eventfd_tests[];
extern const struct test swsync_tests[];

/* dmabuftest.c */
uint64_t	now_ns(void);
int64_t		deadline_ns(int ms);		/* absolute, for the syncobj waits */
bool		errno_is(int e, ...);		/* e is one of the following, 0 ends */
int		kq_ready(int fd, int ms);	/* 1 ready, 0 not, -1 error (errno) */

/* drm.c */
struct dumb {
	uint32_t	handle;
	uint64_t	size;
	int		dmabuf;			/* -1 until exported */
};

int	drm_open_node(const char *path);
void	drm_driver_name(int fd, char *buf, size_t len);
int	drm_cap(uint64_t cap, uint64_t *value);
int	dumb_new(struct dumb *d, uint32_t bytes);
int	dumb_export(struct dumb *d);
int	dumb_map_offset(const struct dumb *d, uint64_t *offset);
void	dumb_free(struct dumb *d);
int	prime_import(int dmabuf, uint32_t *handle);
int	prime_import_fd(int drmfd, int dmabuf, uint32_t *handle);
int	gem_close(uint32_t handle);
int	need_syncobj(bool timeline, char *why, size_t len);
int	so_create(uint32_t flags, uint32_t *handle);
int	so_destroy(uint32_t handle);
int	so_signal(uint32_t handle);
int	so_reset(uint32_t handle);
int	so_tl_signal(uint32_t handle, uint64_t point);
int	so_query(uint32_t handle, uint64_t *point, uint32_t flags);
int	so_wait(uint32_t handle, uint32_t flags, int ms);
int	so_wait_abs(uint32_t handle, uint32_t flags, int64_t abs_ns);
int	so_tl_wait(uint32_t handle, uint64_t point, uint32_t flags, int ms);
int	so_export_fd(uint32_t handle, uint32_t flags);
int	so_import_fd(int fd, uint32_t flags, uint32_t *handle);
int	so_eventfd(uint32_t handle, uint64_t point, uint32_t flags, int efd);

/* sync_file helpers (drm.c) */
struct sfinfo {
	int32_t			status;		/* of the whole file */
	uint32_t		nfences;
	struct sync_fence_info	fence[32];
};
int	sf_export(int dmabuf, uint32_t flags);		/* DMA_BUF_IOCTL_EXPORT_SYNC_FILE */
int	sf_import(int dmabuf, uint32_t flags, int syncfile);
int	sf_info(int fd, struct sfinfo *out);
int	sf_info_n(int fd, uint32_t room, struct sfinfo *out);	/* with num_fences = room */
int	sf_merge_fds(int a, int b);			/* SYNC_IOC_MERGE: the new fd, -1 */
bool	sf_ready(int fd, int ms);			/* poll(POLLIN) within ms */

/* The test fence source /dev/sw_sync (kldload sw_sync.ko), see sw_sync/. */
int	sw_open(void);				/* a timeline, -1 without the device */
int	sw_fence(int timeline, uint32_t value);	/* sync_file fd of a fence at value */
int	sw_inc(int timeline, uint32_t n);
int	so_import_point(int syncfile, uint32_t syncobj, uint64_t point, bool timeline);
int	so_wait_multi(const uint32_t *handles, uint32_t n, uint32_t flags, int ms,
	    uint32_t *first);

/* Signal a syncobj point from another thread after delay_ms. */
struct delayed {
	uint32_t	handle;
	uint64_t	point;		/* 0: a binary signal */
	int		delay_ms;
};
int	signal_later(const struct delayed *d, void **thread);
void	signal_join(void *thread);

#endif /* DMABUFTEST_H */
