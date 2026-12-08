/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * sync_file: the fences of a dma-buf as file descriptors (DMA_BUF_IOCTL_EXPORT_SYNC_FILE and
 * IMPORT_SYNC_FILE, SYNC_IOC_MERGE, SYNC_IOC_FILE_INFO, poll).  With a buffer nothing
 * is using, the fence is the signaled stub: these tests are about the interfaces; a fence that
 * is still pending needs a source of unsignaled fences (a GPU job, or a test device).
 */

#include <sys/ioctl.h>
#include <sys/types.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dmabuftest.h"

#define	BUFSZ		(64 * 1024)

#define	NEWBUF(d) do {							\
	if (dumb_new(&(d), BUFSZ) == -1)				\
		return (t_skip("no dumb buffer: %s", strerror(errno)));	\
	if (dumb_export(&(d)) == -1)					\
		return (t_skip("PRIME export failed: %s",		\
		    strerror(errno)));					\
} while (0)

static int
t_export(void)
{
	static const uint32_t flags[] = { DMA_BUF_SYNC_READ,
	    DMA_BUF_SYNC_WRITE, DMA_BUF_SYNC_RW };
	struct dumb d;
	size_t i;
	int fd, fl;

	NEWBUF(d);
	for (i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) {
		fd = sf_export(d.dmabuf, flags[i]);
		CHECK(fd >= 0, "EXPORT_SYNC_FILE flags 0x%x failed: %s",
		    (unsigned)flags[i], strerror(errno));
		fl = fcntl(fd, F_GETFD);
		CHECK(fl != -1 && (fl & FD_CLOEXEC) != 0, "the sync_file is "
		    "not close-on-exec (flags %d)", fl);
		close(fd);
	}
	dumb_free(&d);
	return (t_pass("read, write and read-write exports"));
}

static int
t_export_errors(void)
{
	struct dumb d;
	int fd, other;

	NEWBUF(d);
	fd = sf_export(d.dmabuf, 0);
	CHECK(fd == -1 && errno == EINVAL, "flags 0 gave fd %d errno %d "
	    "(%s), expected EINVAL", fd, errno, strerror(errno));
	fd = sf_export(d.dmabuf, DMA_BUF_SYNC_RW | (1 << 3));
	CHECK(fd == -1 && errno == EINVAL, "an unknown flag gave fd %d errno "
	    "%d (%s), expected EINVAL", fd, errno, strerror(errno));
	other = open("/dev/null", O_RDWR);
	fd = sf_export(other, DMA_BUF_SYNC_RW);
	CHECK(fd == -1 && errno_is(errno, ENOTTY, EINVAL, 0), "the ioctl on "
	    "a file that is not a dma-buf gave fd %d errno %d (%s), expected "
	    "ENOTTY", fd, errno, strerror(errno));
	close(other);
	dumb_free(&d);
	return (t_pass("flags 0, unknown flag, not a dma-buf refused"));
}

static int
t_info(void)
{
	struct sync_file_info bad;
	struct sfinfo si;
	struct dumb d;
	int fd;

	NEWBUF(d);
	fd = sf_export(d.dmabuf, DMA_BUF_SYNC_RW);
	CHECK(fd >= 0, "export failed: %s", strerror(errno));
	CHECK(sf_info(fd, &si) == 0, "SYNC_IOC_FILE_INFO failed: %s",
	    strerror(errno));
	CHECK(si.nfences >= 1, "a sync_file with %u fences", si.nfences);
	CHECK(si.status == 1, "status %d of the file, expected 1 (signaled: "
	    "nothing uses the buffer)", si.status);
	CHECK(si.fence[0].status == 1, "status %d of the first fence, "
	    "expected 1", si.fence[0].status);
	t_note("%u fence(s), driver '%.32s', timeline '%.32s'", si.nfences,
	    si.fence[0].driver_name, si.fence[0].obj_name);
	memset(&bad, 0, sizeof(bad));
	bad.flags = 1;
	CHECK(ioctl(fd, SYNC_IOC_FILE_INFO, &bad) == -1 && errno == EINVAL,
	    "SYNC_IOC_FILE_INFO accepted non-zero flags (errno %d)", errno);
	memset(&bad, 0, sizeof(bad));
	bad.num_fences = 0;
	CHECK(ioctl(fd, SYNC_IOC_FILE_INFO, &bad) == 0 && bad.num_fences >= 1,
	    "the count query returned %u fences", bad.num_fences);
	close(fd);
	dumb_free(&d);
	return (t_pass("%u fence(s), signaled", si.nfences));
}

static int
t_poll(void)
{
	struct pollfd p;
	struct dumb d;
	int fd, n;

	NEWBUF(d);
	fd = sf_export(d.dmabuf, DMA_BUF_SYNC_RW);
	CHECK(fd >= 0, "export failed: %s", strerror(errno));
	p.fd = fd;
	p.events = POLLIN;
	p.revents = 0;
	n = poll(&p, 1, 0);
	CHECK(n == 1 && p.revents == POLLIN, "poll(POLLIN) on a signaled "
	    "sync_file returned %d, revents 0x%x, expected 1 and POLLIN (0x%x)",
	    n, (unsigned)p.revents, (unsigned)POLLIN);
	close(fd);
	dumb_free(&d);
	return (t_pass("POLLIN at once"));
}

static int
t_kqueue(void)
{
	struct dumb d;
	int fd, n;

	NEWBUF(d);
	fd = sf_export(d.dmabuf, DMA_BUF_SYNC_RW);
	CHECK(fd >= 0, "export failed: %s", strerror(errno));
	n = kq_ready(fd, 100);
	CHECK(n != -1, "kqueue refused EVFILT_READ on the sync_file: %s",
	    strerror(errno));
	CHECK(n == 1, "EVFILT_READ of a signaled sync_file did not fire");
	close(fd);
	dumb_free(&d);
	return (t_pass("EVFILT_READ fires"));
}

static int
t_merge(void)
{
	struct sync_merge_data m;
	struct sfinfo si;
	struct dumb d;
	int a, b, merged, again;

	NEWBUF(d);
	a = sf_export(d.dmabuf, DMA_BUF_SYNC_READ);
	b = sf_export(d.dmabuf, DMA_BUF_SYNC_RW);
	CHECK(a >= 0 && b >= 0, "export failed: %s", strerror(errno));
	memset(&m, 0, sizeof(m));
	snprintf(m.name, sizeof(m.name), "dmabuftest");
	m.fd2 = b;
	CHECK(ioctl(a, SYNC_IOC_MERGE, &m) == 0, "SYNC_IOC_MERGE failed: %s",
	    strerror(errno));
	merged = m.fence;
	CHECK(merged >= 0 && merged != a && merged != b, "the merge returned "
	    "fd %d (inputs %d and %d)", merged, a, b);
	CHECK(sf_info(merged, &si) == 0, "SYNC_IOC_FILE_INFO of the merge "
	    "failed: %s", strerror(errno));
	CHECK(si.nfences >= 1 && si.status == 1, "merged: %u fences, status "
	    "%d, expected signaled", si.nfences, si.status);
	/* Merge with itself, and a merge of the merge. */
	memset(&m, 0, sizeof(m));
	m.fd2 = a;
	CHECK(ioctl(a, SYNC_IOC_MERGE, &m) == 0, "merge of a sync_file with "
	    "itself failed: %s", strerror(errno));
	again = m.fence;
	memset(&m, 0, sizeof(m));
	m.fd2 = again;
	CHECK(ioctl(merged, SYNC_IOC_MERGE, &m) == 0, "merge of two merges "
	    "failed: %s", strerror(errno));
	CHECK(sf_info(m.fence, &si) == 0 && si.status == 1, "the last merge "
	    "is not signaled");
	close(m.fence);
	close(again);
	close(merged);
	close(a);
	close(b);
	dumb_free(&d);
	return (t_pass("merged, with itself, of merges"));
}

static int
t_merge_errors(void)
{
	struct sync_merge_data m;
	struct dumb d;
	int a, other;

	NEWBUF(d);
	a = sf_export(d.dmabuf, DMA_BUF_SYNC_RW);
	CHECK(a >= 0, "export failed: %s", strerror(errno));
	memset(&m, 0, sizeof(m));
	m.fd2 = -1;
	CHECK(ioctl(a, SYNC_IOC_MERGE, &m) == -1 &&
	    errno_is(errno, ENOENT, EBADF, 0), "merge with fd -1 gave errno "
	    "%d (%s), expected ENOENT or EBADF", errno, strerror(errno));
	other = open("/dev/null", O_RDWR);
	memset(&m, 0, sizeof(m));
	m.fd2 = other;
	CHECK(ioctl(a, SYNC_IOC_MERGE, &m) == -1 &&
	    errno_is(errno, ENOENT, EBADF, EINVAL, 0), "merge with a file "
	    "that is not a sync_file gave errno %d (%s), expected ENOENT",
	    errno, strerror(errno));
	close(other);
	memset(&m, 0, sizeof(m));
	m.fd2 = a;
	m.flags = 1;
	CHECK(ioctl(a, SYNC_IOC_MERGE, &m) == -1 && errno == EINVAL,
	    "merge with non-zero flags gave errno %d (%s), expected EINVAL",
	    errno, strerror(errno));
	memset(&m, 0, sizeof(m));
	m.fd2 = a;
	m.pad = 1;
	CHECK(ioctl(a, SYNC_IOC_MERGE, &m) == -1 && errno == EINVAL,
	    "merge with a non-zero pad gave errno %d (%s), expected EINVAL",
	    errno, strerror(errno));
	close(a);
	dumb_free(&d);
	return (t_pass("bad fd2, flags and pad refused"));
}

static int
t_import(void)
{
	struct dma_buf_import_sync_file im;
	struct sfinfo si;
	struct dumb d;
	int fd, out;

	NEWBUF(d);
	fd = sf_export(d.dmabuf, DMA_BUF_SYNC_RW);
	CHECK(fd >= 0, "export failed: %s", strerror(errno));
	im.fd = fd;
	im.flags = DMA_BUF_SYNC_READ;
	CHECK(ioctl(d.dmabuf, DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &im) == 0,
	    "IMPORT_SYNC_FILE (read) failed: %s", strerror(errno));
	im.flags = DMA_BUF_SYNC_WRITE;
	CHECK(ioctl(d.dmabuf, DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &im) == 0,
	    "IMPORT_SYNC_FILE (write) failed: %s", strerror(errno));
	im.flags = 0;
	CHECK(ioctl(d.dmabuf, DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &im) == -1 &&
	    errno == EINVAL, "IMPORT_SYNC_FILE flags 0 gave errno %d (%s), "
	    "expected EINVAL", errno, strerror(errno));
	im.flags = DMA_BUF_SYNC_RW;
	im.fd = -1;
	CHECK(ioctl(d.dmabuf, DMA_BUF_IOCTL_IMPORT_SYNC_FILE, &im) == -1 &&
	    errno_is(errno, EINVAL, EBADF, 0), "IMPORT_SYNC_FILE with fd -1 "
	    "gave errno %d (%s), expected EINVAL", errno, strerror(errno));
	/* The buffer still exports, and what comes out is signaled. */
	out = sf_export(d.dmabuf, DMA_BUF_SYNC_RW);
	CHECK(out >= 0, "export after the import failed: %s", strerror(errno));
	CHECK(sf_info(out, &si) == 0 && si.nfences >= 1 && si.status == 1,
	    "export after the import: %u fences, status %d", si.nfences,
	    si.status);
	close(out);
	close(fd);
	dumb_free(&d);
	return (t_pass("imported as read and as write, errors refused"));
}

const struct test syncfile_tests[] = {
	{ "syncfile-export", t_export, NULL, NULL, NULL },
	{ "syncfile-export-errors", t_export_errors, NULL, NULL, NULL },
	{ "syncfile-info", t_info, NULL, NULL, NULL },
	{ "syncfile-poll", t_poll, NULL, NULL, NULL },
	{ "syncfile-kqueue", t_kqueue, NULL, NULL, NULL },
	{ "syncfile-merge", t_merge, NULL, NULL, NULL },
	{ "syncfile-merge-errors", t_merge_errors, NULL, NULL, NULL },
	{ "dmabuf-import-syncfile", t_import, NULL, NULL, NULL },
	{ NULL, NULL, NULL, NULL, NULL }
};
