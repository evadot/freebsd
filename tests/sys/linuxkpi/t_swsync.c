/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * Tests with fences that stay pending until the test signals them, from the
 * software fence source /dev/sw_sync (sw_sync/, kldload sw_sync.ko): the
 * states of a sync_file, the merge of sync_files (dma_fence_unwrap, dma_fence_array),
 * the fences of a dma-buf (dma_resv), and what the syncobj code does with a
 * fence that is not signaled.  Every test skips without the device.
 */

#include <sys/ioctl.h>
#include <sys/eventfd.h>
#include <sys/types.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dmabuftest.h"

#define	NEEDSW(tl) do {							\
	(tl) = sw_open();						\
	if ((tl) < 0)							\
		return (t_skip("no /dev/sw_sync: kldload sw_sync.ko (%s)", \
		    strerror(errno)));					\
} while (0)

#define	NEEDSO(timeline) do {						\
	char why_[96];							\
	if (need_syncobj((timeline), why_, sizeof(why_)) == -1)		\
		return (t_skip("%s", why_));				\
} while (0)

#define	GOODFD(fd, what) CHECK((fd) >= 0, "%s failed: %s", (what), strerror(errno))

static int
t_pending_poll(void)
{
	struct sfinfo si;
	int fd, tl;

	NEEDSW(tl);
	fd = sw_fence(tl, 1);
	GOODFD(fd, "SW_SYNC_IOC_CREATE_FENCE");
	CHECK(!sf_ready(fd, 0), "a pending sync_file is readable (poll)");
	CHECK(sf_info(fd, &si) == 0 && si.nfences == 1 && si.status == 0,
	    "pending: %u fences, status %d, expected 1 and 0 (active)",
	    si.nfences, si.status);
	CHECK(sw_inc(tl, 1) == 0, "SW_SYNC_IOC_INC failed: %s", strerror(errno));
	CHECK(sf_ready(fd, 100), "the sync_file is not readable after the "
	    "timeline reached its value");
	CHECK(sf_info(fd, &si) == 0 && si.status == 1, "signaled: status %d, "
	    "expected 1", si.status);
	return (t_pass("pending, then signaled by the timeline"));
}

static int
t_info_pending(void)
{
	struct sfinfo si;
	int fd, tl;

	NEEDSW(tl);
	fd = sw_fence(tl, 3);
	GOODFD(fd, "create fence");
	CHECK(sf_info(fd, &si) == 0 && si.nfences == 1, "FILE_INFO failed");
	CHECK(strcmp(si.fence[0].driver_name, "sw_sync") == 0, "driver name "
	    "'%.32s', expected sw_sync", si.fence[0].driver_name);
	CHECK(si.fence[0].obj_name[0] != '\0', "empty timeline name");
	CHECK(si.fence[0].status == 0, "pending fence status %d, expected 0",
	    si.fence[0].status);
	CHECK(si.fence[0].timestamp_ns == 0, "a pending fence has a timestamp");
	CHECK(sw_inc(tl, 2) == 0, "inc failed");
	CHECK(sf_info(fd, &si) == 0 && si.fence[0].status == 0 && si.status == 0,
	    "after 2 of 3: status %d, expected still 0", si.status);
	CHECK(sw_inc(tl, 1) == 0, "inc failed");
	CHECK(sf_info(fd, &si) == 0 && si.fence[0].status == 1 &&
	    si.status == 1, "after 3 of 3: status %d, expected 1", si.status);
	CHECK(si.fence[0].timestamp_ns != 0, "a signaled fence has no "
	    "timestamp");
	t_note("timeline '%.32s', timestamp %ju ns", si.fence[0].obj_name,
	    (uintmax_t)si.fence[0].timestamp_ns);
	return (t_pass("driver sw_sync, status 0 then 1, timestamp set at the signal"));
}

static int
t_already_signaled(void)
{
	struct sfinfo si;
	int a, b, tl;

	NEEDSW(tl);
	a = sw_fence(tl, 0);			/* the timeline is at 0 */
	GOODFD(a, "create fence at the current value");
	CHECK(sf_ready(a, 0), "a fence at the current value is not signaled");
	CHECK(sw_inc(tl, 5) == 0, "inc failed");
	b = sw_fence(tl, 2);			/* below the value */
	GOODFD(b, "create fence below the value");
	CHECK(sf_ready(b, 0), "a fence below the value is not signaled");
	CHECK(sf_info(b, &si) == 0 && si.status == 1, "status %d", si.status);
	return (t_pass("created signaled when the timeline is already there"));
}

static int
t_kqueue(void)
{
	int fd, tl;

	NEEDSW(tl);
	fd = sw_fence(tl, 1);
	GOODFD(fd, "create fence");
	CHECK(kq_ready(fd, 50) == 0, "EVFILT_READ fired on a pending "
	    "sync_file");
	CHECK(sw_inc(tl, 1) == 0, "inc failed");
	CHECK(kq_ready(fd, 200) == 1, "EVFILT_READ did not fire after the "
	    "signal");
	return (t_pass("not ready, then ready"));
}

struct waiter {
	int	fd;
	bool	kqueue;
	int	result;
	int	ms;
};

static void *
waiter_fn(void *arg)
{
	struct waiter *w = arg;
	uint64_t t0;

	t0 = now_ns();
	if (w->kqueue)
		w->result = kq_ready(w->fd, 5000);
	else
		w->result = sf_ready(w->fd, 5000) ? 1 : 0;
	w->ms = (int)((now_ns() - t0) / 1000000);
	return (NULL);
}

/* A thread blocked in poll() and one in kqueue wake up when the timeline moves. */
static int
t_wake(void)
{
	struct waiter wp = { .kqueue = false }, wk = { .kqueue = true };
	pthread_t tp, tk;
	int fd, tl;

	NEEDSW(tl);
	fd = sw_fence(tl, 1);
	GOODFD(fd, "create fence");
	wp.fd = wk.fd = fd;
	CHECK(pthread_create(&tp, NULL, waiter_fn, &wp) == 0 &&
	    pthread_create(&tk, NULL, waiter_fn, &wk) == 0, "no thread");
	usleep(100000);
	CHECK(sw_inc(tl, 1) == 0, "inc failed");
	pthread_join(tp, NULL);
	pthread_join(tk, NULL);
	CHECK(wp.result == 1 && wp.ms >= 80 && wp.ms < 2000, "the poll() "
	    "waiter returned %d after %d ms (signal at 100 ms)", wp.result,
	    wp.ms);
	CHECK(wk.result == 1 && wk.ms >= 80 && wk.ms < 2000, "the kqueue "
	    "waiter returned %d after %d ms (signal at 100 ms)", wk.result,
	    wk.ms);
	return (t_pass("poll woke after %d ms, kqueue after %d ms", wp.ms,
	    wk.ms));
}

static int
t_close_signals(void)
{
	struct sfinfo si;
	int fd, tl;

	NEEDSW(tl);
	fd = sw_fence(tl, 5);
	GOODFD(fd, "create fence");
	CHECK(!sf_ready(fd, 0), "pending fence readable");
	close(tl);
	CHECK(sf_ready(fd, 200), "closing the timeline did not signal its "
	    "fence");
	CHECK(sf_info(fd, &si) == 0 && si.status < 0, "status %d after the "
	    "close, expected an error (< 0)", si.status);
	return (t_pass("closing the timeline signals with error %d",
	    si.status));
}

static int
t_merge_same_timeline(void)
{
	struct sfinfo si;
	int a, b, m, m2, tl;

	NEEDSW(tl);
	a = sw_fence(tl, 1);
	b = sw_fence(tl, 2);
	GOODFD(a, "fence 1");
	GOODFD(b, "fence 2");
	m = sf_merge_fds(a, b);
	GOODFD(m, "SYNC_IOC_MERGE");
	CHECK(sf_info(m, &si) == 0 && si.nfences == 1 && si.status == 0,
	    "two fences of one timeline merged into %u fences, status %d: "
	    "expected 1 (the later one) and 0", si.nfences, si.status);
	m2 = sf_merge_fds(b, a);		/* the other way round */
	GOODFD(m2, "SYNC_IOC_MERGE (reversed)");
	CHECK(sf_info(m2, &si) == 0 && si.nfences == 1 && si.status == 0,
	    "reversed: %u fences, status %d, expected 1 and 0", si.nfences,
	    si.status);
	sw_inc(tl, 1);
	CHECK(!sf_ready(m, 0) && !sf_ready(m2, 0), "a merge is signaled when "
	    "only the earlier fence is");
	sw_inc(tl, 1);
	CHECK(sf_ready(m, 100) && sf_ready(m2, 100), "a merge is not signaled "
	    "when the later fence is");
	return (t_pass("one fence left, the later one decides, in both orders"));
}

static int
t_merge_two_timelines(void)
{
	struct sfinfo si, small;
	int a, b, m, t1, t2;

	NEEDSW(t1);
	NEEDSW(t2);
	a = sw_fence(t1, 1);
	b = sw_fence(t2, 1);
	GOODFD(a, "fence on timeline 1");
	GOODFD(b, "fence on timeline 2");
	m = sf_merge_fds(a, b);
	GOODFD(m, "SYNC_IOC_MERGE");
	CHECK(sf_info(m, &si) == 0 && si.nfences == 2 && si.status == 0,
	    "merge of two timelines: %u fences, status %d, expected 2 and 0",
	    si.nfences, si.status);
	CHECK(si.fence[0].status == 0 && si.fence[1].status == 0, "fence "
	    "statuses %d and %d, expected 0 and 0", si.fence[0].status,
	    si.fence[1].status);
	CHECK(sf_info_n(m, 1, &small) == -1 && errno == EINVAL, "FILE_INFO "
	    "with room for 1 fence of 2 gave errno %d (%s), expected EINVAL",
	    errno, strerror(errno));
	CHECK(!sf_ready(m, 0), "the merge is readable with both pending");
	sw_inc(t1, 1);
	CHECK(!sf_ready(m, 20), "the merge is readable with one fence "
	    "pending");
	CHECK(sf_info(m, &si) == 0 && si.nfences == 2 && si.status == 0 &&
	    si.fence[0].status + si.fence[1].status == 1, "one of two "
	    "signaled: status %d, fences %d and %d, expected 0 and 0/1",
	    si.status, si.fence[0].status, si.fence[1].status);
	sw_inc(t2, 1);
	CHECK(sf_ready(m, 100), "the merge is not readable with both signaled");
	CHECK(sf_info(m, &si) == 0 && si.status == 1, "status %d, expected 1",
	    si.status);
	return (t_pass("2 fences, 1 then 2 signaled, too small a buffer refused"));
}

/*
 * The fences of a merge come out ordered by context (the order the timelines
 * were created in), whatever the order of the merges: the one that is
 * signaled afterwards is found by its status.
 */
static int
t_merge_order(void)
{
	static const int perm[6][3] = { {0,1,2}, {0,2,1}, {1,0,2}, {1,2,0},
	    {2,0,1}, {2,1,0} };
	struct sfinfo si;
	int f[3], t[3], m, mm, i, j, k;

	for (k = 0; k < 6; k++) {
		for (i = 0; i < 3; i++) {
			NEEDSW(t[i]);
			f[i] = sw_fence(t[i], 1);
			GOODFD(f[i], "create fence");
		}
		m = sf_merge_fds(f[perm[k][0]], f[perm[k][1]]);
		GOODFD(m, "merge");
		mm = sf_merge_fds(m, f[perm[k][2]]);
		GOODFD(mm, "merge");
		sw_inc(t[2], 1);	/* the timeline created last */
		CHECK(sf_info(mm, &si) == 0 && si.nfences == 3, "merge order "
		    "%d%d%d: %u fences, expected 3", perm[k][0], perm[k][1],
		    perm[k][2], si.nfences);
		for (j = 0; j < 3; j++)
			CHECK(si.fence[j].status == (j == 2 ? 1 : 0), "merge "
			    "order %d%d%d: fence %d has status %d, expected %d "
			    "(the fences are not ordered by context)",
			    perm[k][0], perm[k][1], perm[k][2], j,
			    si.fence[j].status, j == 2 ? 1 : 0);
		for (i = 0; i < 3; i++) {
			close(f[i]);
			close(t[i]);
		}
		close(m);
		close(mm);
	}
	return (t_pass("6 orders of merging 3 timelines give the same "
	    "order of fences"));
}

static int
t_merge_drops_signaled(void)
{
	struct sfinfo si;
	int a, b, m, t1, t2;

	NEEDSW(t1);
	NEEDSW(t2);
	a = sw_fence(t1, 1);
	b = sw_fence(t2, 1);
	GOODFD(a, "fence 1");
	GOODFD(b, "fence 2");
	sw_inc(t1, 1);				/* a is signaled, b is not */
	m = sf_merge_fds(a, b);
	GOODFD(m, "SYNC_IOC_MERGE");
	CHECK(sf_info(m, &si) == 0 && si.nfences == 1 && si.status == 0,
	    "a signaled and a pending fence merged into %u fences, status %d: "
	    "expected 1 (the pending one) and 0", si.nfences, si.status);
	CHECK(!sf_ready(m, 0), "the merge is readable");
	sw_inc(t2, 1);
	CHECK(sf_ready(m, 100), "the merge is not readable after the pending "
	    "fence is signaled");
	return (t_pass("the signaled fence is dropped"));
}

static int
t_merge_all_signaled(void)
{
	struct sfinfo si;
	int a, b, m, t1, t2;

	NEEDSW(t1);
	NEEDSW(t2);
	a = sw_fence(t1, 1);
	b = sw_fence(t2, 1);
	GOODFD(a, "fence 1");
	GOODFD(b, "fence 2");
	sw_inc(t1, 1);
	sw_inc(t2, 1);
	m = sf_merge_fds(a, b);
	GOODFD(m, "SYNC_IOC_MERGE");
	CHECK(sf_ready(m, 0), "the merge of two signaled fences is not "
	    "readable");
	CHECK(sf_info(m, &si) == 0 && si.nfences == 1 && si.status == 1,
	    "merge of signaled fences: %u fences, status %d, expected 1 and 1",
	    si.nfences, si.status);
	CHECK(si.fence[0].timestamp_ns != 0, "no timestamp");
	return (t_pass("one signaled fence"));
}

static int
t_merge_chain(void)
{
	struct sfinfo si;
	int a, b, c, ab, abc, again, t1, t2, t3;

	NEEDSW(t1);
	NEEDSW(t2);
	NEEDSW(t3);
	a = sw_fence(t1, 1);
	b = sw_fence(t2, 1);
	c = sw_fence(t3, 1);
	GOODFD(a, "fence a");
	GOODFD(b, "fence b");
	GOODFD(c, "fence c");
	ab = sf_merge_fds(a, b);
	GOODFD(ab, "merge a b");
	abc = sf_merge_fds(ab, c);
	GOODFD(abc, "merge (a b) c");
	CHECK(sf_info(abc, &si) == 0 && si.nfences == 3 && si.status == 0,
	    "merge of a merge: %u fences, status %d, expected 3 and 0",
	    si.nfences, si.status);
	again = sf_merge_fds(abc, a);		/* a is in there already */
	GOODFD(again, "merge (a b c) a");
	CHECK(sf_info(again, &si) == 0 && si.nfences == 3, "adding a fence "
	    "that is already in the merge gave %u fences, expected 3",
	    si.nfences);
	sw_inc(t1, 1);
	sw_inc(t2, 1);
	CHECK(!sf_ready(again, 20), "readable with one fence pending");
	sw_inc(t3, 1);
	CHECK(sf_ready(again, 100), "not readable with all signaled");
	return (t_pass("3 fences, duplicates collapse"));
}

#define	MANY	16

static int
t_merge_many(void)
{
	static const int order[MANY] = { 5, 12, 0, 9, 3, 15, 7, 1, 14, 6, 10,
	    2, 13, 4, 11, 8 };
	struct sfinfo si;
	int f[MANY], t[MANY], m, i, j, nsig;

	for (i = 0; i < MANY; i++) {
		NEEDSW(t[i]);
		f[i] = sw_fence(t[i], 1);
		GOODFD(f[i], "create fence");
	}
	m = sf_merge_fds(f[0], f[1]);
	GOODFD(m, "first merge");
	for (i = 2; i < MANY; i++) {
		j = sf_merge_fds(m, f[i]);
		GOODFD(j, "merge");
		close(m);
		m = j;
	}
	CHECK(sf_info(m, &si) == 0 && si.nfences == MANY && si.status == 0,
	    "%d timelines merged into %u fences, status %d", MANY, si.nfences,
	    si.status);
	nsig = 0;
	for (i = 0; i < MANY; i++) {
		sw_inc(t[order[i]], 1);
		nsig++;
		if (nsig < MANY)
			CHECK(!sf_ready(m, 0), "readable after %d of %d "
			    "signals", nsig, MANY);
	}
	CHECK(sf_ready(m, 100), "not readable after all %d signals", MANY);
	return (t_pass("%d fences signaled in a shuffled order", MANY));
}

/*
 * A new buffer of some drivers (amdgpu) has a fence of the driver in it for
 * a while (the clear of its memory): wait for it, the tests below are about
 * the fences the test puts in.
 */
static bool
buffer_idle(int dmabuf)
{
	uint64_t t0;
	int fd;

	t0 = now_ns();
	do {
		fd = sf_export(dmabuf, DMA_BUF_SYNC_WRITE);
		if (fd >= 0 && sf_ready(fd, 0)) {
			close(fd);
			return (true);
		}
		if (fd >= 0)
			close(fd);
		usleep(10000);
	} while (now_ns() - t0 < 3000000000ull);
	return (false);
}

/* The fences of a dma-buf: what a writer or a reader left in it. */
static int
t_dmabuf_fences(void)
{
	struct dumb d1, d2;
	struct sfinfo si;
	int tl, f, ew, er;

	NEEDSW(tl);
	if (dumb_new(&d1, 65536) == -1 || dumb_export(&d1) == -1)
		return (t_skip("no dumb buffer / PRIME export: %s",
		    strerror(errno)));
	if (dumb_new(&d2, 65536) == -1 || dumb_export(&d2) == -1)
		return (t_skip("no second dumb buffer: %s", strerror(errno)));

	if (!buffer_idle(d1.dmabuf) || !buffer_idle(d2.dmabuf))
		return (t_skip("the driver keeps a fence in a new buffer for "
		    "more than 3 s"));

	/* A pending WRITE fence: both a reader and a writer wait for it. */
	f = sw_fence(tl, 1);
	GOODFD(f, "create fence");
	CHECK(sf_import(d1.dmabuf, DMA_BUF_SYNC_WRITE, f) == 0,
	    "IMPORT_SYNC_FILE (write) failed: %s", strerror(errno));
	ew = sf_export(d1.dmabuf, DMA_BUF_SYNC_WRITE);
	er = sf_export(d1.dmabuf, DMA_BUF_SYNC_READ);
	GOODFD(ew, "export for writing");
	GOODFD(er, "export for reading");
	CHECK(sf_info(ew, &si) == 0 && si.status == 0, "after a pending write "
	    "fence the export for writing has status %d, expected 0",
	    si.status);
	CHECK(sf_info(er, &si) == 0 && si.status == 0, "after a pending write "
	    "fence the export for reading has status %d, expected 0",
	    si.status);

	/* A pending READ fence: a writer waits for it, a reader does not. */
	f = sw_fence(tl, 2);
	GOODFD(f, "create second fence");
	CHECK(sf_import(d2.dmabuf, DMA_BUF_SYNC_READ, f) == 0,
	    "IMPORT_SYNC_FILE (read) failed: %s", strerror(errno));
	ew = sf_export(d2.dmabuf, DMA_BUF_SYNC_WRITE);
	er = sf_export(d2.dmabuf, DMA_BUF_SYNC_READ);
	GOODFD(ew, "export for writing");
	GOODFD(er, "export for reading");
	CHECK(sf_info(ew, &si) == 0 && si.status == 0, "after a pending read "
	    "fence the export for writing has status %d, expected 0 (a writer "
	    "waits for readers)", si.status);
	CHECK(sf_info(er, &si) == 0 && si.status == 1, "after a pending read "
	    "fence the export for reading has status %d, expected 1 (a reader "
	    "does not wait for readers)", si.status);

	sw_inc(tl, 1);				/* the write fence is signaled */
	ew = sf_export(d1.dmabuf, DMA_BUF_SYNC_RW);
	GOODFD(ew, "export after the signal");
	CHECK(sf_ready(ew, 100) && sf_info(ew, &si) == 0 && si.status == 1,
	    "after the signal the export is not signaled (status %d)",
	    si.status);
	return (t_pass("write fence blocks readers and writers, read fence only writers"));
}

static int
t_syncobj_binary(void)
{
	struct sfinfo si;
	uint32_t h;
	int f, out, tl;

	NEEDSO(false);
	NEEDSW(tl);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	f = sw_fence(tl, 1);
	GOODFD(f, "create fence");
	CHECK(so_import_point(f, h, 0, false) == 0, "import of a pending "
	    "sync_file into a syncobj failed: %s", strerror(errno));
	CHECK(so_wait(h, 0, 30) == -1 && errno_is(errno, ETIMEDOUT, 0), "a "
	    "wait on a pending syncobj gave errno %d (%s), expected a "
	    "timeout", errno, strerror(errno));
	out = so_export_fd(h, DRM_SYNCOBJ_HANDLE_TO_FD_FLAGS_EXPORT_SYNC_FILE);
	GOODFD(out, "export of the syncobj as a sync_file");
	CHECK(sf_info(out, &si) == 0 && si.status == 0, "the exported "
	    "sync_file of a pending syncobj has status %d, expected 0",
	    si.status);
	sw_inc(tl, 1);
	CHECK(so_wait(h, 0, 1000) == 0, "the wait did not return after the "
	    "signal: %s", strerror(errno));
	CHECK(sf_ready(out, 100), "the exported sync_file is not readable");
	return (t_pass("times out while pending, returns after the signal"));
}

/* The case of PR 537: the first point of a timeline signaled by something that takes time. */
static int
t_syncobj_first_point(void)
{
	uint64_t p;
	uint32_t h;
	int f, tl;

	NEEDSO(true);
	NEEDSW(tl);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	f = sw_fence(tl, 1);
	GOODFD(f, "create fence");
	CHECK(so_import_point(f, h, 1, true) == 0, "import into point 1 "
	    "failed: %s", strerror(errno));
	p = 12345;
	CHECK(so_query(h, &p, 0) == 0 && p == 0, "the signaled value is %#jx "
	    "while point 1 is pending, expected 0", (uintmax_t)p);
	p = 12345;
	CHECK(so_query(h, &p, DRM_SYNCOBJ_QUERY_FLAGS_LAST_SUBMITTED) == 0 &&
	    p == 1, "the last submitted point is %#jx, expected 1",
	    (uintmax_t)p);
	CHECK(so_tl_wait(h, 1, 0, 30) == -1 && errno_is(errno, ETIMEDOUT, 0),
	    "a wait for the pending point 1 gave errno %d (%s), expected a "
	    "timeout", errno, strerror(errno));
	sw_inc(tl, 1);
	CHECK(so_tl_wait(h, 1, 0, 1000) == 0, "the wait for point 1 did not "
	    "return after the signal: %s", strerror(errno));
	p = 12345;
	CHECK(so_query(h, &p, 0) == 0 && p == 1, "the signaled value is %#jx "
	    "after the signal, expected 1", (uintmax_t)p);
	return (t_pass("counter 0 and a timeout while pending, 1 after"));
}

static int
t_syncobj_two_points(void)
{
	uint64_t p;
	uint32_t h;
	int f1, f2, t1, t2;

	NEEDSO(true);
	NEEDSW(t1);
	NEEDSW(t2);
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	f1 = sw_fence(t1, 1);
	f2 = sw_fence(t2, 1);
	GOODFD(f1, "create fence 1");
	GOODFD(f2, "create fence 2");
	CHECK(so_import_point(f1, h, 1, true) == 0 &&
	    so_import_point(f2, h, 2, true) == 0, "import into points 1 and 2 "
	    "failed: %s", strerror(errno));
	sw_inc(t2, 1);				/* point 2's fence only */
	CHECK(so_tl_wait(h, 1, 0, 30) == -1 && errno_is(errno, ETIMEDOUT, 0),
	    "point 1 is signaled although its fence is not");
	p = 12345;
	CHECK(so_query(h, &p, 0) == 0 && p == 0, "the signaled value is %ju "
	    "with only point 2's fence signaled, expected 0", (uintmax_t)p);
	sw_inc(t1, 1);
	CHECK(so_tl_wait(h, 2, 0, 1000) == 0, "point 2 did not complete "
	    "after both fences: %s", strerror(errno));
	p = 12345;
	CHECK(so_query(h, &p, 0) == 0 && p == 2, "the signaled value is %ju, "
	    "expected 2", (uintmax_t)p);
	return (t_pass("point 1 first, then point 2"));
}

static int
t_syncobj_transfer(void)
{
	struct drm_syncobj_transfer t;
	uint32_t h, b;
	int f, tl;

	NEEDSO(true);
	NEEDSW(tl);
	CHECK(so_create(0, &h) == 0 && so_create(0, &b) == 0, "create "
	    "failed: %s", strerror(errno));
	f = sw_fence(tl, 1);
	GOODFD(f, "create fence");
	CHECK(so_import_point(f, h, 1, true) == 0, "import failed: %s",
	    strerror(errno));
	memset(&t, 0, sizeof(t));
	t.src_handle = h;
	t.dst_handle = b;
	t.src_point = 1;
	CHECK(ioctl(drm_fd, DRM_IOCTL_SYNCOBJ_TRANSFER, &t) == 0, "transfer "
	    "of a pending point failed: %s", strerror(errno));
	CHECK(so_wait(b, 0, 30) == -1 && errno_is(errno, ETIMEDOUT, 0), "the "
	    "binary syncobj is signaled after the transfer of a pending "
	    "point");
	sw_inc(tl, 1);
	CHECK(so_wait(b, 0, 1000) == 0, "the binary syncobj did not signal "
	    "after the fence did: %s", strerror(errno));
	return (t_pass("the transferred fence is the pending one"));
}

static int
t_syncobj_wait_all(void)
{
	uint32_t h[2], first;
	int f1, f2, t1, t2;

	NEEDSO(false);
	NEEDSW(t1);
	NEEDSW(t2);
	CHECK(so_create(0, &h[0]) == 0 && so_create(0, &h[1]) == 0, "create "
	    "failed: %s", strerror(errno));
	f1 = sw_fence(t1, 1);
	f2 = sw_fence(t2, 1);
	GOODFD(f1, "create fence 1");
	GOODFD(f2, "create fence 2");
	CHECK(so_import_point(f1, h[0], 0, false) == 0 &&
	    so_import_point(f2, h[1], 0, false) == 0, "import failed: %s",
	    strerror(errno));
	CHECK(so_wait_multi(h, 2, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 30, NULL) ==
	    -1 && errno_is(errno, ETIMEDOUT, 0), "wait all with both pending: "
	    "errno %d (%s)", errno, strerror(errno));
	sw_inc(t2, 1);
	first = 99;
	CHECK(so_wait_multi(h, 2, 0, 1000, &first) == 0 && first == 1,
	    "wait any after the second fence signaled: first_signaled %u, "
	    "expected 1 (errno %d)", first, errno);
	CHECK(so_wait_multi(h, 2, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 30, NULL) ==
	    -1 && errno_is(errno, ETIMEDOUT, 0), "wait all with one pending: "
	    "errno %d (%s)", errno, strerror(errno));
	sw_inc(t1, 1);
	CHECK(so_wait_multi(h, 2, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, 1000, NULL)
	    == 0, "wait all after both signaled: %s", strerror(errno));
	return (t_pass("any returns the signaled one, all waits for both"));
}

static int
t_syncobj_eventfd(void)
{
	struct pollfd p;
	uint64_t v;
	uint32_t h;
	int f, efd, tl;

	NEEDSO(true);
	NEEDSW(tl);
	efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	CHECK(efd >= 0, "eventfd failed: %s", strerror(errno));
	CHECK(so_create(0, &h) == 0, "create failed: %s", strerror(errno));
	f = sw_fence(tl, 1);
	GOODFD(f, "create fence");
	CHECK(so_import_point(f, h, 1, true) == 0, "import failed: %s",
	    strerror(errno));
	CHECK(so_eventfd(h, 1, 0, efd) == 0, "SYNCOBJ_EVENTFD on a pending "
	    "point failed: %s", strerror(errno));
	p.fd = efd;
	p.events = POLLIN;
	CHECK(poll(&p, 1, 40) == 0, "the eventfd of a pending point is "
	    "readable");
	sw_inc(tl, 1);
	CHECK(poll(&p, 1, 2000) == 1 && (p.revents & POLLIN) != 0, "the "
	    "eventfd did not fire after the fence was signaled");
	CHECK(read(efd, &v, sizeof(v)) == (ssize_t)sizeof(v) && v == 1,
	    "the eventfd counts %ju, expected 1", (uintmax_t)v);
	return (t_pass("fires when the fence behind the point is signaled"));
}

const struct test swsync_tests[] = {
	{ "swsync-pending-poll", t_pending_poll, NULL, NULL, NULL },
	{ "swsync-info-pending", t_info_pending, NULL, NULL, NULL },
	{ "swsync-already-signaled", t_already_signaled, NULL, NULL, NULL },
	{ "swsync-kqueue", t_kqueue, NULL, NULL, NULL },
	{ "swsync-wake", t_wake, NULL, NULL, NULL },
	{ "swsync-close-signals", t_close_signals, NULL, NULL, NULL },
	{ "swsync-merge-same-timeline", t_merge_same_timeline, NULL, NULL, NULL },
	{ "swsync-merge-two-timelines", t_merge_two_timelines, NULL, NULL, NULL },
	{ "swsync-merge-order", t_merge_order, NULL, NULL, NULL },
	{ "swsync-merge-drops-signaled", t_merge_drops_signaled, NULL, NULL, NULL },
	{ "swsync-merge-all-signaled", t_merge_all_signaled, NULL, NULL, NULL },
	{ "swsync-merge-chain", t_merge_chain, NULL, NULL, NULL },
	{ "swsync-merge-many", t_merge_many, NULL, NULL, NULL },
	{ "swsync-dmabuf-fences", t_dmabuf_fences, NULL, NULL, NULL },
	{ "swsync-syncobj-binary", t_syncobj_binary, NULL, NULL, NULL },
	{ "swsync-syncobj-first-point", t_syncobj_first_point, NULL, NULL, NULL },
	{ "swsync-syncobj-two-points", t_syncobj_two_points, NULL, NULL, NULL },
	{ "swsync-syncobj-transfer", t_syncobj_transfer, NULL, NULL, NULL },
	{ "swsync-syncobj-wait-all", t_syncobj_wait_all, NULL, NULL, NULL },
	{ "swsync-syncobj-eventfd", t_syncobj_eventfd, NULL, NULL, NULL },
	{ NULL, NULL, NULL, NULL, NULL }
};
