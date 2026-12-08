/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/* The dma-buf file: PRIME export and import, poll, kqueue, ioctl, mmap. */

#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/types.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "dmabuftest.h"

#define	BUFSZ		(1024 * 1024)
#define	SMALLSZ		(64 * 1024)

/* A dumb buffer exported as a dma-buf, or the reason to skip the test. */
#define	NEWBUF(d, bytes) do {						\
	if (dumb_new(&(d), (bytes)) == -1)				\
		return (t_skip("no dumb buffer: %s", strerror(errno)));	\
	if (dumb_export(&(d)) == -1)					\
		return (t_skip("PRIME export failed: %s",		\
		    strerror(errno)));					\
} while (0)

static uint32_t
pat(uint32_t seed, size_t i)
{

	return ((seed * 2654435761u) ^ (uint32_t)(i * 40503u) ^ 0x5a5a0000u);
}

static void
fill(volatile uint32_t *p, size_t bytes, uint32_t seed)
{
	size_t i;

	for (i = 0; i < bytes / 4; i++)
		p[i] = pat(seed, i);
}

/* The index of the first wrong word, or -1. */
static long
verify(volatile uint32_t *p, size_t bytes, uint32_t seed)
{
	size_t i;

	for (i = 0; i < bytes / 4; i++)
		if (p[i] != pat(seed, i))
			return ((long)i);
	return (-1);
}

static int
cpu_sync(int fd, uint64_t flags)
{
	struct dma_buf_sync s = { .flags = flags };

	return (ioctl(fd, DMA_BUF_IOCTL_SYNC, &s));
}

static int
t_export_import(void)
{
	struct dumb d;
	uint32_t h2;

	NEWBUF(d, BUFSZ);
	CHECK(fcntl(d.dmabuf, F_GETFD) != -1, "the exported fd is not open");
	CHECK(prime_import(d.dmabuf, &h2) == 0,
	    "PRIME_FD_TO_HANDLE of our own export failed: %s",
	    strerror(errno));
	CHECK(h2 == d.handle, "importing our own export gave handle %u, not "
	    "the exported %u", h2, d.handle);
	dumb_free(&d);
	return (t_pass("handle %u exported and imported back", h2));
}

static int
t_cloexec_dup(void)
{
	struct dumb d;
	int fl, n;

	NEWBUF(d, BUFSZ);
	fl = fcntl(d.dmabuf, F_GETFD);
	CHECK(fl != -1 && (fl & FD_CLOEXEC) != 0, "DRM_CLOEXEC was asked and "
	    "the fd is not close-on-exec (flags %d)", fl);
	n = dup(d.dmabuf);
	CHECK(n != -1, "dup failed: %s", strerror(errno));
	close(d.dmabuf);
	d.dmabuf = n;
	CHECK(cpu_sync(n, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ) == 0,
	    "the dup of the fd does not work as a dma-buf: %s",
	    strerror(errno));
	dumb_free(&d);
	return (t_pass("close-on-exec, usable through a dup"));
}

/* lseek(fd, 0, SEEK_END) is how userspace asks the size of a dma-buf. */
static int
t_lseek_size(void)
{
	struct dumb d;
	off_t end;

	NEWBUF(d, BUFSZ);
	end = lseek(d.dmabuf, 0, SEEK_END);
	CHECK(end != -1, "lseek(SEEK_END) failed: %s", strerror(errno));
	CHECK((uint64_t)end == d.size, "lseek(SEEK_END) gave %jd, the buffer "
	    "is %ju bytes", (intmax_t)end, (uintmax_t)d.size);
	CHECK(lseek(d.dmabuf, 0, SEEK_SET) == 0, "lseek(SEEK_SET, 0) failed: "
	    "%s", strerror(errno));
	dumb_free(&d);
	return (t_pass("size %ju", (uintmax_t)d.size));
}

/* No fence on the buffer: it is ready to read and to write at once. */
static int
t_poll_ready(void)
{
	struct pollfd p;
	struct dumb d;
	int n;

	NEWBUF(d, BUFSZ);
	p.fd = d.dmabuf;
	p.events = POLLIN;
	p.revents = 0;
	n = poll(&p, 1, 0);
	CHECK(n == 1 && p.revents == POLLIN, "poll(POLLIN) on an idle dma-buf "
	    "returned %d, revents 0x%x, expected 1 and POLLIN (0x%x)", n,
	    (unsigned)p.revents, (unsigned)POLLIN);
	p.events = POLLOUT;
	p.revents = 0;
	n = poll(&p, 1, 0);
	CHECK(n == 1 && p.revents == POLLOUT, "poll(POLLOUT) on an idle "
	    "dma-buf returned %d, revents 0x%x, expected 1 and POLLOUT (0x%x)",
	    n, (unsigned)p.revents, (unsigned)POLLOUT);
	dumb_free(&d);
	return (t_pass("ready for POLLIN and POLLOUT"));
}

/* epoll-shim (the Wayland libraries) turns epoll into kqueue. */
static int
t_kqueue_ready(void)
{
	struct dumb d;
	int n;

	NEWBUF(d, BUFSZ);
	n = kq_ready(d.dmabuf, 100);
	CHECK(n != -1, "kqueue refused EVFILT_READ on the dma-buf: %s",
	    strerror(errno));
	CHECK(n == 1, "EVFILT_READ of an idle dma-buf did not fire");
	dumb_free(&d);
	return (t_pass("EVFILT_READ fires"));
}

static int
t_ioctl_sync(void)
{
	static const uint64_t good[] = {
		DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ,
		DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ,
		DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE,
		DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE,
		DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW,
		DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW,
	};
	static const uint64_t bad[] = {
		0,				/* no direction */
		DMA_BUF_SYNC_END,		/* END without a direction */
		1 << 3,				/* an unknown bit */
		DMA_BUF_SYNC_RW | (1ull << 40),
	};
	struct dumb d;
	size_t i;

	NEWBUF(d, BUFSZ);
	for (i = 0; i < sizeof(good) / sizeof(good[0]); i++)
		CHECK(cpu_sync(d.dmabuf, good[i]) == 0, "DMA_BUF_IOCTL_SYNC "
		    "flags 0x%jx failed: %s", (uintmax_t)good[i],
		    strerror(errno));
	for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(cpu_sync(d.dmabuf, bad[i]) == -1,
		    "DMA_BUF_IOCTL_SYNC accepted the invalid flags 0x%jx",
		    (uintmax_t)bad[i]);
		CHECK(errno == EINVAL, "DMA_BUF_IOCTL_SYNC flags 0x%jx gave "
		    "errno %d (%s), expected EINVAL", (uintmax_t)bad[i], errno,
		    strerror(errno));
	}
	dumb_free(&d);
	return (t_pass("%zu valid, %zu invalid flag sets", sizeof(good) /
	    sizeof(good[0]), sizeof(bad) / sizeof(bad[0])));
}

/* The CPU mapping of the dma-buf fd and the one of the GEM object are the same memory. */
static int
t_mmap_coherent(void)
{
	volatile uint32_t *a, *b;
	struct dumb d;
	uint64_t off;
	long bad;

	NEWBUF(d, BUFSZ);
	a = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, d.dmabuf, 0);
	CHECK(a != MAP_FAILED, "mmap of the dma-buf fd failed: %s",
	    strerror(errno));
	if (dumb_map_offset(&d, &off) == -1)
		return (t_skip("MAP_DUMB failed: %s", strerror(errno)));
	b = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd,
	    (off_t)off);
	if (b == MAP_FAILED)
		return (t_skip("mmap of the GEM object failed: %s",
		    strerror(errno)));
	CHECK(cpu_sync(d.dmabuf, DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW) == 0,
	    "DMA_BUF_IOCTL_SYNC start: %s", strerror(errno));
	fill(a, d.size, 1);
	CHECK(cpu_sync(d.dmabuf, DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW) == 0,
	    "DMA_BUF_IOCTL_SYNC end: %s", strerror(errno));
	bad = verify(b, d.size, 1);
	CHECK(bad == -1, "written through the dma-buf mapping, word %ld "
	    "differs in the GEM mapping", bad);
	fill(b, d.size, 2);
	bad = verify(a, d.size, 2);
	CHECK(bad == -1, "written through the GEM mapping, word %ld differs "
	    "in the dma-buf mapping", bad);
	munmap(__DEVOLATILE(void *, a), d.size);
	munmap(__DEVOLATILE(void *, b), d.size);
	dumb_free(&d);
	return (t_pass("%ju bytes, both ways", (uintmax_t)d.size));
}

static int
t_mmap_bounds(void)
{
	struct dumb d;
	void *p;
	long ps;

	NEWBUF(d, BUFSZ);
	ps = getpagesize();
	p = mmap(NULL, d.size + (size_t)ps, PROT_READ | PROT_WRITE, MAP_SHARED,
	    d.dmabuf, 0);
	CHECK(p == MAP_FAILED, "a mapping larger than the buffer was accepted");
	CHECK(errno_is(errno, EINVAL, ENXIO, 0), "mapping past the end gave "
	    "errno %d (%s), expected EINVAL", errno, strerror(errno));
	p = mmap(NULL, (size_t)ps, PROT_READ | PROT_WRITE, MAP_SHARED,
	    d.dmabuf, (off_t)d.size);
	CHECK(p == MAP_FAILED, "a mapping at the end of the buffer was "
	    "accepted");
	p = mmap(NULL, (size_t)ps, PROT_READ | PROT_WRITE, MAP_SHARED,
	    d.dmabuf, (off_t)ps);
	CHECK(p != MAP_FAILED, "a mapping of the second page failed: %s",
	    strerror(errno));
	munmap(p, (size_t)ps);
	dumb_free(&d);
	return (t_pass("past the end refused, an offset inside accepted"));
}

/* The mapping keeps the buffer alive after every fd and handle is closed. */
static int
t_mmap_survives_close(void)
{
	volatile uint32_t *a;
	struct dumb d;
	long bad;

	NEWBUF(d, BUFSZ);
	a = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, d.dmabuf, 0);
	CHECK(a != MAP_FAILED, "mmap of the dma-buf fd failed: %s",
	    strerror(errno));
	fill(a, d.size, 3);
	close(d.dmabuf);
	d.dmabuf = -1;
	dumb_free(&d);
	close(drm_fd);
	drm_fd = -1;
	bad = verify(a, BUFSZ, 3);
	CHECK(bad == -1, "after closing the fd, the handle and the DRM file "
	    "the mapping lost its data (word %ld)", bad);
	fill(a, BUFSZ, 4);
	CHECK(verify(a, BUFSZ, 4) == -1, "the mapping is not writable after "
	    "the close");
	munmap(__DEVOLATILE(void *, a), BUFSZ);
	return (t_pass("data and writes kept"));
}

static int
t_mmap_loop(void)
{
	volatile uint32_t *a;
	struct dumb d;
	int i;

	for (i = 0; i < 200; i++) {
		NEWBUF(d, SMALLSZ);
		a = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED,
		    d.dmabuf, 0);
		CHECK(a != MAP_FAILED, "round %d: mmap failed: %s", i,
		    strerror(errno));
		a[0] = 0x12345678u + (uint32_t)i;
		a[d.size / 4 - 1] = 0x9abcdef0u + (uint32_t)i;
		CHECK(a[0] == 0x12345678u + (uint32_t)i &&
		    a[d.size / 4 - 1] == 0x9abcdef0u + (uint32_t)i,
		    "round %d: the mapping lost a write", i);
		munmap(__DEVOLATILE(void *, a), d.size);
		dumb_free(&d);
	}
	return (t_pass("200 create, export, map, unmap, free rounds"));
}

/* A second open of the node imports the buffer: another drm_file, the same memory. */
static int
t_import_other_file(void)
{
	volatile uint32_t *a, *b;
	struct drm_prime_handle p;
	struct dumb d;
	uint32_t h2;
	int fd2, out;
	long bad;

	NEWBUF(d, BUFSZ);
	fd2 = drm_open_node(NULL);
	if (fd2 == -1)
		return (t_skip("cannot open the node a second time: %s",
		    strerror(errno)));
	CHECK(prime_import_fd(fd2, d.dmabuf, &h2) == 0, "import into a second "
	    "open of the node failed: %s", strerror(errno));
	memset(&p, 0, sizeof(p));
	p.handle = h2;
	p.flags = DRM_CLOEXEC | DRM_RDWR;
	p.fd = -1;
	CHECK(ioctl(fd2, DRM_IOCTL_PRIME_HANDLE_TO_FD, &p) == 0, "export of "
	    "the imported buffer failed: %s", strerror(errno));
	out = p.fd;
	a = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, d.dmabuf, 0);
	b = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, out, 0);
	CHECK(a != MAP_FAILED && b != MAP_FAILED, "mmap of the two dma-bufs "
	    "failed: %s", strerror(errno));
	fill(a, d.size, 5);
	bad = verify(b, d.size, 5);
	CHECK(bad == -1, "the re-exported dma-buf is not the same memory "
	    "(word %ld differs)", bad);
	munmap(__DEVOLATILE(void *, a), d.size);
	munmap(__DEVOLATILE(void *, b), d.size);
	close(out);
	close(fd2);
	dumb_free(&d);
	return (t_pass("imported in another open, same memory"));
}

const struct test dmabuf_tests[] = {
	{ "dmabuf-export-import", t_export_import, NULL, NULL, NULL },
	{ "dmabuf-cloexec-dup", t_cloexec_dup, NULL, NULL, NULL },
	{ "dmabuf-lseek-size", t_lseek_size, NULL, NULL, NULL },
	{ "dmabuf-poll-ready", t_poll_ready,
	    "dma_buf_poll() is a stub that returns ENOTSUP, which poll(2) reports as revents 0x2d", NULL, NULL },
	{ "dmabuf-kqueue-ready", t_kqueue_ready,
	    "dma_buf_fileops has fo_kqfilter = invfo_kqfilter: kqueue refuses the fd", NULL, NULL },
	{ "dmabuf-ioctl-sync", t_ioctl_sync, NULL, NULL, NULL },
	{ "dmabuf-mmap-coherent", t_mmap_coherent,
	    "dma_buf_mmap_fileops() refuses every mapping with ENODEV (the exporter op needs the VM object that LinuxKPI builds for a linux_file only)", NULL, NULL },
	{ "dmabuf-mmap-bounds", t_mmap_bounds,
	    "dma_buf_mmap_fileops() refuses every mapping with ENODEV, the mapping of a valid offset fails", NULL, NULL },
	{ "dmabuf-mmap-survives-close", t_mmap_survives_close,
	    "dma_buf_mmap_fileops() refuses every mapping with ENODEV (the exporter op needs the VM object that LinuxKPI builds for a linux_file only)", NULL, NULL },
	{ "dmabuf-mmap-loop", t_mmap_loop,
	    "dma_buf_mmap_fileops() refuses every mapping with ENODEV (the exporter op needs the VM object that LinuxKPI builds for a linux_file only)", NULL, NULL },
	{ "dmabuf-import-other-file", t_import_other_file,
	    "dma_buf_mmap_fileops() refuses every mapping with ENODEV (the exporter op needs the VM object that LinuxKPI builds for a linux_file only)", NULL, NULL },
	{ NULL, NULL, NULL, NULL, NULL }
};
