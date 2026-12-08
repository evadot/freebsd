/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * dmabuftest: tests of the dma-buf, sync_file and DRM syncobj code of the
 * kernel (the dmabuf module of drm-kmod, LinuxKPI) through its userspace
 * API.  Only the base system is needed, no libdrm, no Mesa, no Vulkan: the
 * buffers come from a DRM driver's dumb buffers (PRIME), the fences from
 * syncobjs.  Each test runs in its own process with its own open of the DRM
 * node and a time limit.
 */

#include <sys/types.h>
#include <sys/event.h>
#include <sys/mman.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fnmatch.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "dmabuftest.h"

int drm_fd = -1;
bool verbose;

static struct {
	char	msg[256];
	char	notes[1024];
} *shared;

static const char *node_path;

static int
report(int rv, const char *fmt, va_list ap)
{

	vsnprintf(shared->msg, sizeof(shared->msg), fmt, ap);
	return (rv);
}

int
t_pass(const char *fmt, ...)
{
	va_list ap;
	int rv;

	va_start(ap, fmt);
	rv = report(T_PASS, fmt, ap);
	va_end(ap);
	return (rv);
}

int
t_fail(const char *fmt, ...)
{
	va_list ap;
	int rv;

	va_start(ap, fmt);
	rv = report(T_FAIL, fmt, ap);
	va_end(ap);
	return (rv);
}

int
t_skip(const char *fmt, ...)
{
	va_list ap;
	int rv;

	va_start(ap, fmt);
	rv = report(T_SKIP, fmt, ap);
	va_end(ap);
	return (rv);
}

void
t_note(const char *fmt, ...)
{
	va_list ap;
	size_t used;

	if (!verbose)
		return;
	used = strlen(shared->notes);
	if (used + 2 >= sizeof(shared->notes))
		return;
	va_start(ap, fmt);
	vsnprintf(shared->notes + used, sizeof(shared->notes) - used - 1, fmt,
	    ap);
	va_end(ap);
	strlcat(shared->notes, "\n", sizeof(shared->notes));
}

uint64_t
now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec);
}

int64_t
deadline_ns(int ms)
{

	return ((int64_t)now_ns() + (int64_t)ms * 1000000);
}

bool
errno_is(int e, ...)
{
	va_list ap;
	int v;
	bool found;

	found = false;
	va_start(ap, e);
	while ((v = va_arg(ap, int)) != 0) {
		if (v == e) {
			found = true;
			break;
		}
	}
	va_end(ap);
	return (found);
}

/* Is fd readable within ms, by kqueue: 1 yes, 0 no, -1 the filter was refused. */
int
kq_ready(int fd, int ms)
{
	struct kevent ev, out;
	struct timespec ts;
	int kq, n;

	kq = kqueue();
	if (kq == -1)
		return (-1);
	EV_SET(&ev, fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
	if (kevent(kq, &ev, 1, NULL, 0, NULL) == -1) {
		n = errno;
		close(kq);
		errno = n;
		return (-1);
	}
	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (long)(ms % 1000) * 1000000;
	n = kevent(kq, NULL, 0, &out, 1, &ts);
	if (n > 0 && (out.flags & EV_ERROR) != 0) {
		errno = (int)out.data;
		n = -1;
	}
	close(kq);
	return (n > 0 ? 1 : n);
}

static const struct test *const tables[] = {
	dmabuf_tests, syncfile_tests, syncobj_tests, eventfd_tests, swsync_tests, NULL
};

static int
run_test(const struct test *t, int limit)
{
	pid_t pid;
	int rv, status;
	uint64_t t0;

	shared->msg[0] = '\0';
	shared->notes[0] = '\0';
	fflush(stdout);
	pid = fork();
	if (pid == -1)
		err(2, "fork");
	if (pid == 0) {
		drm_fd = drm_open_node(node_path);
		if (drm_fd == -1) {
			t_skip("cannot open a DRM node: %s", strerror(errno));
			_exit(T_SKIP);
		}
		_exit(t->fn());
	}
	t0 = now_ns();
	for (;;) {
		if (waitpid(pid, &status, WNOHANG) == pid)
			break;
		if (now_ns() - t0 > (uint64_t)limit * 1000000000ull) {
			kill(pid, SIGKILL);
			waitpid(pid, &status, 0);
			snprintf(shared->msg, sizeof(shared->msg),
			    "no answer after %d s, killed (the test or the "
			    "kernel is stuck)", limit);
			return (T_FAIL);
		}
		usleep(10000);
	}
	if (WIFSIGNALED(status)) {
		rv = T_FAIL;
		snprintf(shared->msg, sizeof(shared->msg),
		    "the test died of signal %d", WTERMSIG(status));
	} else {
		rv = WEXITSTATUS(status);
		if (rv != T_PASS && rv != T_FAIL && rv != T_SKIP) {
			snprintf(shared->msg, sizeof(shared->msg),
			    "exit status %d", rv);
			rv = T_FAIL;
		}
	}
	return (rv);
}

static void
usage(void)
{

	fprintf(stderr, "usage: dmabuftest [-DlsTv] [-d node] [-t seconds] "
	    "[-x pattern] [test ...]\n"
	    "  -l        list the tests and exit\n"
	    "  -d node   DRM node (default /dev/dri/card0, then card1, ...)\n"
	    "  -D        run the tests that are known to panic the kernel\n"
	    "  -x pat    do not run the tests that match pat (repeatable)\n"
	    "  -s        strict: a known failure counts as a failure\n"
	    "  -T        TAP output (for kyua), known failures are TODO\n"
	    "  -t sec    time limit of one test, default 30\n"
	    "  -v        verbose\n"
	    "  test      names or shell patterns (dmabuf-*), default all\n");
	exit(2);
}

int
main(int argc, char *argv[])
{
	const struct test *t;
	const char *word;
	const char *exclude[16];
	char driver[32];
	bool danger, list, strict, tap, wanted;
	int n, nsel;
	int ch, fail, i, j, k, limit, nexcl, npass, nskip, nxfail, nxpass, rv;

	list = strict = danger = tap = false;
	limit = 30;
	nexcl = 0;
	while ((ch = getopt(argc, argv, "d:DlsTt:vx:")) != -1) {
		switch (ch) {
		case 'D':
			danger = true;
			break;
		case 'x':
			if (nexcl == 16)
				usage();
			exclude[nexcl++] = optarg;
			break;
		case 'd':
			node_path = optarg;
			break;
		case 'l':
			list = true;
			break;
		case 's':
			strict = true;
			break;
		case 'T':
			tap = true;
			break;
		case 't':
			limit = atoi(optarg);
			if (limit < 1)
				usage();
			break;
		case 'v':
			verbose = true;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;

	shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE,
	    MAP_ANON | MAP_SHARED, -1, 0);
	if (shared == MAP_FAILED)
		err(2, "mmap");
	if (!list) {
		/* Look at the node once, for the heading. */
		int fd = drm_open_node(node_path);

		if (fd == -1 && tap) {
			printf("1..0 # SKIP no DRM device (is a DRM driver "
			    "loaded?)\n");
			return (0);
		}
		if (fd == -1)
			errx(2, "no DRM node to open (%s): is a DRM driver "
			    "loaded?", strerror(errno));
		drm_driver_name(fd, driver, sizeof(driver));
		close(fd);
		printf("%sDRM driver %s%s\n", tap ? "# " : "", driver,
		    danger ? ", tests known to panic the kernel included (-D)" :
		    "");
		if (tap) {
			/* The plan: how many tests are selected. */
			nsel = 0;
			for (i = 0; tables[i] != NULL; i++)
				for (j = 0; tables[i][j].name != NULL; j++) {
					wanted = argc == 0;
					for (k = 0; k < argc; k++)
						if (fnmatch(argv[k],
						    tables[i][j].name, 0) == 0)
							wanted = true;
					for (k = 0; k < nexcl; k++)
						if (fnmatch(exclude[k],
						    tables[i][j].name, 0) == 0)
							wanted = false;
					if (wanted)
						nsel++;
				}
			printf("1..%d\n", nsel);
		}
	} else {
		strlcpy(driver, "?", sizeof(driver));
	}

	fail = npass = nskip = nxfail = nxpass = n = 0;
	for (i = 0; tables[i] != NULL; i++) {
		for (j = 0; tables[i][j].name != NULL; j++) {
			t = &tables[i][j];
			wanted = argc == 0;
			for (k = 0; k < argc; k++)
				if (fnmatch(argv[k], t->name, 0) == 0)
					wanted = true;
			for (k = 0; k < nexcl; k++)
				if (fnmatch(exclude[k], t->name, 0) == 0)
					wanted = false;
			if (!wanted)
				continue;
			if (list) {
				printf("%s%s%s\n", t->name, t->known != NULL ?
				    "  (known failure)" : "", t->unsafe != NULL ?
				    "  (panics the kernel, needs -D)" : "");
				continue;
			}
			n++;
			if (!tap)
				printf("%-34s ", t->name);
			fflush(stdout);
			if (t->unsafe != NULL && !danger &&
			    (strcmp(t->unsafe_on, "*") == 0 ||
			    strcmp(t->unsafe_on, driver) == 0)) {
				if (tap)
					printf("ok %d - %s # SKIP would panic "
					    "the kernel (%s)\n", n, t->name,
					    t->unsafe);
				else
					printf("%-6s would panic the kernel "
					    "(%s): -D runs it\n", "SKIP",
					    t->unsafe);
				nskip++;
				continue;
			}
			rv = run_test(t, limit);
			if (rv == T_PASS && t->known != NULL && !strict) {
				word = "XPASS";
				nxpass++;
			} else if (rv == T_PASS) {
				word = "PASS";
				npass++;
			} else if (rv == T_SKIP) {
				word = "SKIP";
				nskip++;
			} else if (t->known != NULL && !strict) {
				word = "XFAIL";
				nxfail++;
			} else {
				word = "FAIL";
				fail++;
			}
			if (tap) {
				const char *ok = "ok", *dir = " - ";

				if (strcmp(word, "FAIL") == 0 ||
				    strcmp(word, "XFAIL") == 0)
					ok = "not ok";
				if (strcmp(word, "SKIP") == 0)
					dir = " # SKIP ";
				else if (strcmp(word, "XFAIL") == 0 ||
				    strcmp(word, "XPASS") == 0)
					dir = " # TODO ";
				printf("%s %d - %s%s%s\n", ok, n, t->name, dir,
				    shared->msg);
				if (shared->notes[0] != '\0')
					printf("# %s", shared->notes);
				fflush(stdout);
				continue;
			}
			printf("%-6s %s\n", word, shared->msg);
			if (shared->notes[0] != '\0')
				printf("%s", shared->notes);
			if (rv == T_FAIL && t->known != NULL && !strict)
				printf("%-34s        known: %s\n", "", t->known);
			if (rv == T_PASS && t->known != NULL && !strict)
				printf("%-34s        known failure passes now: "
				    "%s\n", "", t->known);
			fflush(stdout);
		}
	}
	if (list)
		return (0);
	printf("%s%d pass, %d FAIL, %d known failures, %d known failures now "
	    "passing, %d skipped\n", tap ? "# " : "\n", npass, fail, nxfail,
	    nxpass, nskip);
	return (fail != 0 ? 1 : 0);
}
