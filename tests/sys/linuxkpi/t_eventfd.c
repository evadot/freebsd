/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * DRM_IOCTL_SYNCOBJ_EVENTFD: an eventfd that becomes readable when a point
 * of a syncobj is signaled (the Wayland explicit sync of the compositors).
 */

#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/types.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "dmabuftest.h"

#define	NEEDSO(timeline) do {						\
	char why_[96];							\
	if (need_syncobj((timeline), why_, sizeof(why_)) == -1)		\
		return (t_skip("%s", why_));				\
} while (0)

static int
new_eventfd(void)
{

	return (eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
}

static bool
readable(int fd, int ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };

	return (poll(&p, 1, ms) == 1 && (p.revents & POLLIN) != 0);
}

static int
t_signaled(void)
{
	uint64_t v;
	uint32_t h;
	int efd;

	NEEDSO(true);
	efd = new_eventfd();
	CHECK(efd >= 0, "eventfd failed: %s", strerror(errno));
	CHECK(so_create(0, &h) == 0 && so_tl_signal(h, 3) == 0, "setup "
	    "failed: %s", strerror(errno));
	CHECK(so_eventfd(h, 3, 0, efd) == 0, "SYNCOBJ_EVENTFD on a signaled "
	    "point failed: %s", strerror(errno));
	CHECK(readable(efd, 100), "the eventfd of a signaled point is not "
	    "readable");
	CHECK(read(efd, &v, sizeof(v)) == (ssize_t)sizeof(v) && v == 1,
	    "the eventfd counts %ju, expected 1", (uintmax_t)v);
	CHECK(!readable(efd, 0), "the eventfd is still readable after the "
	    "read");
	/* A point below the signaled one counts as signaled too. */
	CHECK(so_eventfd(h, 2, 0, efd) == 0, "SYNCOBJ_EVENTFD on point 2 "
	    "failed: %s", strerror(errno));
	CHECK(readable(efd, 100), "the eventfd of point 2 (below the "
	    "signaled 3) is not readable");
	close(efd);
	so_destroy(h);
	return (t_pass("readable at once, once, below the last point too"));
}

static int
t_future(void)
{
	struct delayed d;
	uint64_t v;
	uint32_t h;
	void *th;
	int efd1, efd2, efd3, n;

	NEEDSO(true);
	efd1 = new_eventfd();
	efd2 = new_eventfd();
	efd3 = new_eventfd();
	CHECK(efd1 >= 0 && efd2 >= 0 && efd3 >= 0, "eventfd failed: %s",
	    strerror(errno));
	CHECK(so_create(0, &h) == 0 && so_tl_signal(h, 1) == 0, "setup "
	    "failed: %s", strerror(errno));
	CHECK(so_eventfd(h, 5, 0, efd1) == 0 && so_eventfd(h, 5, 0, efd2) == 0,
	    "SYNCOBJ_EVENTFD on the future point 5 failed: %s",
	    strerror(errno));
	CHECK(!readable(efd1, 30), "the eventfd of point 5 is readable "
	    "before the signal");
	d.handle = h;
	d.point = 5;
	d.delay_ms = 60;
	CHECK(signal_later(&d, &th) == 0, "cannot start a thread");
	CHECK(readable(efd1, 3000), "the eventfd (poll) did not fire after "
	    "the signal of point 5");
	n = kq_ready(efd2, 3000);
	signal_join(th);
	CHECK(n == 1, "the eventfd (kqueue) did not fire after the signal "
	    "of point 5 (%d, errno %d)", n, errno);
	CHECK(read(efd1, &v, sizeof(v)) == (ssize_t)sizeof(v) && v == 1,
	    "the eventfd counts %ju, expected 1", (uintmax_t)v);
	/* WAIT_AVAILABLE on a point that is already there fires at once. */
	CHECK(so_eventfd(h, 5, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE, efd3) ==
	    0, "SYNCOBJ_EVENTFD with WAIT_AVAILABLE failed: %s",
	    strerror(errno));
	CHECK(readable(efd3, 100), "WAIT_AVAILABLE on an available point did "
	    "not fire");
	close(efd1);
	close(efd2);
	close(efd3);
	so_destroy(h);
	return (t_pass("fired by poll and by kqueue after the signal"));
}

static int
t_errors(void)
{
	struct drm_syncobj_eventfd e;
	uint32_t h;
	int efd, other;

	NEEDSO(true);
	efd = new_eventfd();
	CHECK(efd >= 0, "eventfd failed: %s", strerror(errno));
	CHECK(so_create(0, &h) == 0 && so_tl_signal(h, 1) == 0, "setup "
	    "failed: %s", strerror(errno));
	CHECK(so_eventfd(h, 1, 0x10, efd) == -1 && errno == EINVAL, "an "
	    "unknown flag gave errno %d (%s), expected EINVAL", errno,
	    strerror(errno));
	CHECK(so_eventfd(0xdeadbeefu, 1, 0, efd) == -1 &&
	    errno == ENOENT, "an unknown handle gave errno %d (%s), expected "
	    "ENOENT", errno, strerror(errno));
	other = open("/dev/null", O_RDWR);
	CHECK(so_eventfd(h, 1, 0, other) == -1 && errno_is(errno, EINVAL,
	    EBADF, 0), "a file that is not an eventfd gave errno %d (%s), "
	    "expected EINVAL", errno, strerror(errno));
	close(other);
	CHECK(so_eventfd(h, 1, 0, -1) == -1 && errno_is(errno, EBADF, EINVAL,
	    0), "fd -1 gave errno %d (%s), expected EBADF", errno,
	    strerror(errno));
	memset(&e, 0, sizeof(e));
	e.handle = h;
	e.point = 1;
	e.fd = efd;
	e.pad = 1;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_EVENTFD, &e) == -1 &&
	    errno == EINVAL, "a non-zero pad gave errno %d (%s), expected "
	    "EINVAL", errno, strerror(errno));
	close(efd);
	so_destroy(h);
	return (t_pass("unknown flag, handle, fd and pad refused"));
}

const struct test eventfd_tests[] = {
	{ "syncobj-eventfd-signaled", t_signaled, NULL, NULL, NULL },
	{ "syncobj-eventfd-future", t_future, NULL, NULL, NULL },
	{ "syncobj-eventfd-errors", t_errors, NULL, NULL, NULL },
	{ NULL, NULL, NULL, NULL, NULL }
};
