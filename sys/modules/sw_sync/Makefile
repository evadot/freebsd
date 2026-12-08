.PATH:	${SRCTOP}/sys/tests/sw_sync

KMOD=	sw_sync
SRCS=	sw_sync.c
SRCS+=	${LINUXKPI_GENSRCS}

CFLAGS+=	${LINUXKPI_INCLUDES}
# The Linux 6.14 API, as for linuxkpi_dmabuf.
CFLAGS+=	-DLINUXKPI_VERSION=61400

.include <bsd.kmod.mk>
