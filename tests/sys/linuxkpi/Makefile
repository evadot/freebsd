TESTSDIR=	${TESTSBASE}/sys/linuxkpi

BINDIR=		${TESTSDIR}

TAP_TESTS_SH+=	dmabuf_test

PROGS+=		dmabuf_helper
SRCS.dmabuf_helper=	dmabuftest.c drm.c t_dmabuf.c t_syncfile.c \
			t_syncobj.c t_eventfd.c t_swsync.c
LIBADD.dmabuf_helper=	pthread

.include <bsd.test.mk>
