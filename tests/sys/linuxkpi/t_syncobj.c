/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * DRM syncobjs, binary and timeline, through the ioctls.  The fences here
 * are signaled from the CPU (a stub fence that is already signaled): they
 * test the lookup, the waits and the wake-ups, not a fence that a GPU
 * signals later.
 */

#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/types.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "dmabuftest.h"

#define	NEEDSO(timeline) do {						\
	char why_[96];							\
	if (need_syncobj((timeline), why_, sizeof(why_)) == -1)		\
		return (t_skip("%s", why_));				\
} while (0)

#define	BADHANDLE	0xdeadbeefu

static int
t_caps(void)
{
	uint64_t prime, so, tl;

	if (drm_cap(DRM_CAP_SYNCOBJ, &so) == -1)
		so = 0;
	if (drm_cap(DRM_CAP_SYNCOBJ_TIMELINE, &tl) == -1)
		tl = 0;
	if (drm_cap(DRM_CAP_PRIME, &prime) == -1)
		prime = 0;
	if (so == 0)
		return (t_skip("the driver has no syncobj support"));
	return (t_pass("syncobj %ju, timeline %ju, prime import %ju export %ju",
	    (uintmax_t)so, (uintmax_t)tl, (uintmax_t)(prime &
	    DRM_PRIME_CAP_IMPORT), (uintmax_t)((prime &
	    DRM_PRIME_CAP_EXPORT) != 0)));
}

static int
t_create_destroy(void)
{
	struct drm_syncobj_destroy d;
	uint32_t h, hs;

	NEEDSO(false);
	CHECK(so_create(0, &h) == 0, "SYNCOBJ_CREATE failed: %s",
	    strerror(errno));
	CHECK(h != 0, "handle 0");
	CHECK(so_destroy(h) == 0, "SYNCOBJ_DESTROY failed: %s",
	    strerror(errno));
	CHECK(so_create(DRM_SYNCOBJ_CREATE_SIGNALED, &hs) == 0, "create "
	    "signaled failed: %s", strerror(errno));
	CHECK(so_wait(hs, 0, 10) == 0, "a syncobj created signaled does not "
	    "wait as signaled: %s", strerror(errno));
	CHECK(so_create(0x80, &h) == -1 && errno == EINVAL, "create with an "
	    "unknown flag gave errno %d (%s), expected EINVAL", errno,
	    strerror(errno));
	memset(&d, 0, sizeof(d));
	d.handle = hs;
	d.pad = 1;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_DESTROY, &d) == -1 &&
	    errno == EINVAL, "destroy with a non-zero pad gave errno %d (%s), "
	    "expected EINVAL", errno, strerror(errno));
	so_destroy(hs);
	return (t_pass("create, destroy, signaled, bad flag and pad"));
}

/* Linux answers EINVAL; LinuxKPI idr_remove() panics when the id is not allocated. */
static int
t_destroy_twice(void)
{
	uint32_t h;

	NEEDSO(false);
	CHECK(so_create(0, &h) == 0, "SYNCOBJ_CREATE failed: %s",
	    strerror(errno));
	CHECK(so_destroy(h) == 0, "SYNCOBJ_DESTROY failed: %s",
	    strerror(errno));
	CHECK(so_destroy(h) == -1 && errno == EINVAL, "destroying a handle "
	    "twice gave errno %d (%s), expected EINVAL", errno,
	    strerror(errno));
	CHECK(so_destroy(BADHANDLE) == -1 && errno == EINVAL, "destroying an "
	    "unknown handle gave errno %d (%s), expected EINVAL", errno,
	    strerror(errno));
	return (t_pass("EINVAL for a destroyed and for an unknown handle"));
}

static int
t_fd_roundtrip(void)
{
	uint32_t h, h2;
	int fd;

	NEEDSO(false);
	h2 = 0;
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	fd = so_export_fd(h, 0);
	CHECK(fd >= 0, "SYNCOBJ_HANDLE_TO_FD failed: %s", strerror(errno));
	CHECK(so_import_fd(fd, 0, &h2) == 0, "SYNCOBJ_FD_TO_HANDLE failed: "
	    "%s", strerror(errno));
	so_destroy(h);
	/* The syncobj lives on through the fd and the second handle. */
	CHECK(so_signal(h2) == 0, "signal through the imported handle: %s",
	    strerror(errno));
	CHECK(so_wait(h2, 0, 10) == 0, "wait through the imported handle: %s",
	    strerror(errno));
	close(fd);
	so_destroy(h2);
	return (t_pass("exported as an fd, imported, signaled and waited"));
}

static int
t_binary_wait(void)
{
	uint32_t h;

	NEEDSO(false);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	/* Nothing was ever submitted: a wait that does not wait for it is an error. */
	CHECK(so_wait(h, 0, 10) == -1 && errno == EINVAL, "wait on an empty "
	    "syncobj gave errno %d (%s), expected EINVAL", errno,
	    strerror(errno));
	CHECK(so_wait(h, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, 20) == -1 &&
	    errno_is(errno, ETIMEDOUT, 0), "wait for submit on an empty "
	    "syncobj gave errno %d (%s), expected ETIMEDOUT", errno,
	    strerror(errno));
	CHECK(so_signal(h) == 0, "signal failed: %s", strerror(errno));
	CHECK(so_wait(h, 0, 10) == 0, "wait after the signal failed: %s",
	    strerror(errno));
	CHECK(so_reset(h) == 0, "reset failed: %s", strerror(errno));
	CHECK(so_wait(h, 0, 10) == -1 && errno == EINVAL, "wait after the "
	    "reset gave errno %d (%s), expected EINVAL", errno,
	    strerror(errno));
	so_destroy(h);
	return (t_pass("empty, signaled, reset"));
}

static int
t_wait_for_submit(void)
{
	struct delayed d;
	uint64_t t0;
	uint32_t h;
	void *th;
	int r, ms;

	NEEDSO(false);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	d.handle = h;
	d.point = 0;
	d.delay_ms = 80;
	CHECK(signal_later(&d, &th) == 0, "cannot start a thread");
	t0 = now_ns();
	r = so_wait(h, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT |
	    DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 3000);
	ms = (int)((now_ns() - t0) / 1000000);
	signal_join(th);
	CHECK(r == 0, "the wait for submit did not return 0 (errno %d, %s) "
	    "after %d ms", errno, strerror(errno), ms);
	CHECK(ms >= 50 && ms < 1500, "the wait ended after %d ms, the signal "
	    "came at 80 ms", ms);
	so_destroy(h);
	return (t_pass("woken by the signal after %d ms", ms));
}

static int
t_timeline(void)
{
	struct delayed d;
	uint64_t p;
	uint32_t h;
	void *th;
	int r;

	NEEDSO(true);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	CHECK(so_tl_signal(h, 1) == 0 && so_tl_signal(h, 2) == 0 &&
	    so_tl_signal(h, 5) == 0, "TIMELINE_SIGNAL failed: %s",
	    strerror(errno));
	p = 0;
	CHECK(so_query(h, &p, 0) == 0, "QUERY failed: %s", strerror(errno));
	CHECK(p == 5, "the last signaled point is %ju, expected 5",
	    (uintmax_t)p);
	p = 0;
	CHECK(so_query(h, &p, DRM_SYNCOBJ_QUERY_FLAGS_LAST_SUBMITTED) == 0,
	    "QUERY last submitted failed: %s", strerror(errno));
	CHECK(p == 5, "the last submitted point is %ju, expected 5",
	    (uintmax_t)p);
	CHECK(so_tl_wait(h, 3, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 10) == 0,
	    "point 3 (below the last, never signaled itself) is not "
	    "signaled: %s", strerror(errno));
	CHECK(so_tl_wait(h, 5, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 10) == 0,
	    "point 5 is not signaled: %s", strerror(errno));
	CHECK(so_tl_wait(h, 6, 0, 10) == -1 && errno == EINVAL, "wait for "
	    "the unsubmitted point 6 gave errno %d (%s), expected EINVAL",
	    errno, strerror(errno));
	CHECK(so_tl_wait(h, 6, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, 30) ==
	    -1 && errno_is(errno, ETIMEDOUT, 0), "wait for submit of point 6 "
	    "gave errno %d (%s), expected ETIMEDOUT", errno, strerror(errno));
	d.handle = h;
	d.point = 6;
	d.delay_ms = 60;
	CHECK(signal_later(&d, &th) == 0, "cannot start a thread");
	r = so_tl_wait(h, 6, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT |
	    DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 3000);
	signal_join(th);
	CHECK(r == 0, "the wait for point 6 did not return 0 (errno %d, %s)",
	    errno, strerror(errno));
	p = 0;
	CHECK(so_query(h, &p, 0) == 0 && p == 6, "after the wait the last "
	    "point is %ju, expected 6", (uintmax_t)p);
	so_destroy(h);
	return (t_pass("points 1, 2, 5 then 6 from a thread"));
}

static int
t_transfer(void)
{
	struct drm_syncobj_transfer t;
	uint64_t p;
	uint32_t a, b, c;

	NEEDSO(true);
	CHECK(so_create(0, &a) == 0 && so_create(0, &b) == 0 &&
	    so_create(0, &c) == 0, "create failed: %s", strerror(errno));
	CHECK(so_tl_signal(a, 1) == 0 && so_tl_signal(a, 2) == 0,
	    "TIMELINE_SIGNAL failed: %s", strerror(errno));
	memset(&t, 0, sizeof(t));
	t.src_handle = a;
	t.dst_handle = b;
	t.src_point = 2;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TRANSFER, &t) == 0,
	    "transfer of point 2 to a binary syncobj failed: %s",
	    strerror(errno));
	CHECK(so_wait(b, 0, 10) == 0, "the binary syncobj is not signaled "
	    "after the transfer: %s", strerror(errno));
	t.dst_handle = c;
	t.dst_point = 7;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TRANSFER, &t) == 0,
	    "transfer of point 2 to point 7 of a timeline failed: %s",
	    strerror(errno));
	p = 0;
	CHECK(so_query(c, &p, 0) == 0 && p == 7, "the timeline is at %ju "
	    "after the transfer, expected 7", (uintmax_t)p);
	memset(&t, 0, sizeof(t));
	t.src_handle = a;
	t.dst_handle = b;
	t.src_point = 9;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TRANSFER, &t) == -1 &&
	    errno == EINVAL, "transfer of the unsubmitted point 9 gave errno "
	    "%d (%s), expected EINVAL", errno, strerror(errno));
	so_destroy(a);
	so_destroy(b);
	so_destroy(c);
	return (t_pass("timeline to binary, timeline to timeline, unsubmitted "
	    "point refused"));
}

static void
on_alarm(int sig)
{

	(void)sig;
}

/* A signal must end a wait that has nothing to wait for. */
static int
t_wait_eintr(void)
{
	struct itimerval it;
	struct sigaction sa;
	uint64_t t0;
	uint32_t h;
	int err, ms, r;

	NEEDSO(false);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_alarm;		/* no SA_RESTART */
	sigemptyset(&sa.sa_mask);
	sigaction(SIGALRM, &sa, NULL);
	memset(&it, 0, sizeof(it));
	it.it_value.tv_usec = 100000;
	setitimer(ITIMER_REAL, &it, NULL);
	t0 = now_ns();
	r = so_wait(h, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, 5000);
	err = errno;
	ms = (int)((now_ns() - t0) / 1000000);
	CHECK(r == -1 && err == EINTR, "the wait returned %d, errno %d (%s) "
	    "after %d ms: a signal at 100 ms did not interrupt it with "
	    "EINTR", r, err, strerror(err), ms);
	CHECK(ms >= 80 && ms < 2000, "interrupted after %d ms, the signal "
	    "came at 100 ms", ms);
	so_destroy(h);
	return (t_pass("EINTR after %d ms", ms));
}

static int
t_wait_timeout(void)
{
	uint64_t t0;
	uint32_t h, hs;
	int ms;

	NEEDSO(false);
	CHECK(so_create(0, &h) == 0 && so_create(DRM_SYNCOBJ_CREATE_SIGNALED,
	    &hs) == 0, "create failed: %s", strerror(errno));
	t0 = now_ns();
	CHECK(so_wait(h, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, 30) == -1 &&
	    errno_is(errno, ETIMEDOUT, 0), "the 30 ms wait gave errno %d (%s)",
	    errno, strerror(errno));
	ms = (int)((now_ns() - t0) / 1000000);
	CHECK(ms >= 30 && ms < 150, "a 30 ms wait took %d ms", ms);
	t0 = now_ns();
	CHECK(so_wait_abs(h, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT,
	    (int64_t)now_ns() - 1000000000) == -1 && errno_is(errno,
	    ETIMEDOUT, 0), "a deadline in the past gave errno %d (%s), "
	    "expected ETIMEDOUT", errno, strerror(errno));
	CHECK((now_ns() - t0) / 1000000 < 50, "a deadline in the past took "
	    "%ju ms", (uintmax_t)((now_ns() - t0) / 1000000));
	t0 = now_ns();
	CHECK(so_wait_abs(hs, 0, INT64_MAX) == 0, "wait with the largest "
	    "deadline on a signaled syncobj gave errno %d (%s)", errno,
	    strerror(errno));
	CHECK((now_ns() - t0) / 1000000 < 100, "a signaled wait with the "
	    "largest deadline took %ju ms", (uintmax_t)((now_ns() - t0) /
	    1000000));
	so_destroy(h);
	so_destroy(hs);
	return (t_pass("30 ms wait took %d ms, past and largest deadlines", ms));
}

static int
t_errors(void)
{
	struct drm_syncobj_array a;
	struct drm_syncobj_transfer t;
	struct drm_syncobj_wait w;
	uint32_t h, valid;
	uint64_t p;

	NEEDSO(true);
	CHECK(so_create(0, &valid) == 0, "create failed: %s", strerror(errno));
	h = BADHANDLE;
	/* An unknown handle is ENOENT (drm_syncobj_find), not EINVAL. */
	CHECK(so_signal(h) == -1 && errno == ENOENT, "signal of an unknown "
	    "handle: errno %d (%s), expected ENOENT", errno, strerror(errno));
	CHECK(so_reset(h) == -1 && errno == ENOENT, "reset of an unknown "
	    "handle: errno %d (%s), expected ENOENT", errno, strerror(errno));
	CHECK(so_wait(h, 0, 10) == -1 && errno == ENOENT, "wait on an "
	    "unknown handle: errno %d (%s), expected ENOENT", errno,
	    strerror(errno));
	CHECK(so_query(h, &p, 0) == -1 && errno == ENOENT, "query of an "
	    "unknown handle: errno %d (%s), expected ENOENT", errno,
	    strerror(errno));
	CHECK(so_tl_signal(h, 1) == -1 && errno == ENOENT, "timeline signal "
	    "of an unknown handle: errno %d (%s), expected ENOENT", errno,
	    strerror(errno));
	memset(&a, 0, sizeof(a));
	a.handles = (uintptr_t)&valid;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_SIGNAL, &a) == -1 &&
	    errno == EINVAL, "signal of 0 handles: errno %d (%s), expected "
	    "EINVAL", errno, strerror(errno));
	a.count_handles = 1;
	a.pad = 1;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_SIGNAL, &a) == -1 &&
	    errno == EINVAL, "signal with a non-zero pad: errno %d (%s), "
	    "expected EINVAL", errno, strerror(errno));
	a.pad = 0;
	a.handles = 0;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_SIGNAL, &a) == -1 &&
	    errno == EFAULT, "signal with a NULL handle array: errno %d (%s), "
	    "expected EFAULT", errno, strerror(errno));
	memset(&w, 0, sizeof(w));
	w.handles = (uintptr_t)&valid;
	w.count_handles = 1;
	w.timeout_nsec = deadline_ns(10);
	w.flags = 0x100;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_WAIT, &w) == -1 &&
	    errno == EINVAL, "wait with an unknown flag: errno %d (%s), "
	    "expected EINVAL", errno, strerror(errno));
	memset(&t, 0, sizeof(t));
	t.src_handle = BADHANDLE;
	t.dst_handle = valid;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TRANSFER, &t) == -1 &&
	    errno == ENOENT, "transfer from an unknown handle: errno %d (%s), "
	    "expected ENOENT", errno, strerror(errno));
	so_destroy(valid);
	return (t_pass("unknown handles, empty and bad arrays, bad flags"));
}

static int
t_syncfile_roundtrip(void)
{
	struct pollfd pfd;
	uint32_t a, b, c;
	int fd;

	NEEDSO(false);
	CHECK(so_create(DRM_SYNCOBJ_CREATE_SIGNALED, &a) == 0, "create "
	    "failed: %s", strerror(errno));
	fd = so_export_fd(a, DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE);
	CHECK(fd >= 0, "export as a sync_file failed: %s", strerror(errno));
	pfd.fd = fd;
	pfd.events = POLLIN;
	pfd.revents = 0;
	CHECK(poll(&pfd, 1, 0) == 1 && pfd.revents == POLLIN, "the sync_file "
	    "of a signaled syncobj is not readable (revents 0x%x)",
	    (unsigned)pfd.revents);
	CHECK(so_create(0, &b) == 0, "create failed: %s", strerror(errno));
	CHECK(so_import_fd(fd, DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE,
	    &b) == 0, "import of the sync_file into an existing syncobj "
	    "failed: %s", strerror(errno));
	CHECK(so_wait(b, 0, 10) == 0, "the syncobj imported from a signaled "
	    "sync_file does not wait as signaled: %s", strerror(errno));
	close(fd);
	/* Nothing to export from a syncobj without a fence. */
	CHECK(so_create(0, &c) == 0, "create failed: %s", strerror(errno));
	fd = so_export_fd(c, DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE);
	CHECK(fd == -1 && errno == EINVAL, "exporting a sync_file from an "
	    "empty syncobj gave fd %d errno %d (%s), expected EINVAL", fd,
	    errno, strerror(errno));
	so_destroy(a);
	so_destroy(b);
	so_destroy(c);
	return (t_pass("signaled out and back, empty refused"));
}

/*
 * Importing a fd that is not a sync_file must fail with EINVAL (Linux:
 * sync_file_get_fence() returns NULL).
 */
static int
t_import_notsyncfile(void)
{
	uint32_t h;
	int other;

	NEEDSO(false);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	other = open("/dev/null", O_RDWR);
	CHECK(other >= 0, "open /dev/null: %s", strerror(errno));
	CHECK(so_import_fd(other, DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE,
	    &h) == -1 && errno == EINVAL, "importing /dev/null as a sync_file "
	    "gave errno %d (%s), expected EINVAL", errno, strerror(errno));
	close(other);
	CHECK(so_import_fd(9999, DRM_SYNCOBJ_FD_TO_HANDLE_FLAGS_IMPORT_SYNC_FILE,
	    &h) == -1 && errno == EINVAL, "importing a closed fd as a "
	    "sync_file gave errno %d (%s), expected EINVAL", errno,
	    strerror(errno));
	so_destroy(h);
	return (t_pass("a file that is not a sync_file and a closed fd are "
	    "EINVAL"));
}

const struct test syncobj_tests[] = {
	{ "syncobj-caps", t_caps, NULL, NULL, NULL },
	{ "syncobj-create-destroy", t_create_destroy, NULL, NULL, NULL },
	{ "syncobj-destroy-twice", t_destroy_twice, NULL, NULL, NULL },
	{ "syncobj-fd-roundtrip", t_fd_roundtrip, NULL, NULL, NULL },
	{ "syncobj-binary-wait", t_binary_wait, NULL, NULL, NULL },
	{ "syncobj-wait-for-submit", t_wait_for_submit, NULL, NULL, NULL },
	{ "syncobj-timeline", t_timeline, NULL, NULL, NULL },
	{ "syncobj-transfer", t_transfer, NULL, NULL, NULL },
	{ "syncobj-wait-eintr", t_wait_eintr, NULL, NULL, NULL },
	{ "syncobj-wait-timeout", t_wait_timeout, NULL, NULL, NULL },
	{ "syncobj-errors", t_errors, NULL, NULL, NULL },
	{ "syncobj-syncfile-roundtrip", t_syncfile_roundtrip, NULL, NULL, NULL },
	{ "syncobj-import-notsyncfile", t_import_notsyncfile, NULL, NULL, NULL },
	{ NULL, NULL, NULL, NULL, NULL }
};
