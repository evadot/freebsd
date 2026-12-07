.PATH:	${SRCTOP}/sys/compat/linuxkpi/common/src/dma-buf

KMOD=	linuxkpi_dmabuf
SRCS=	linuxkpi_dma_buf.c \
	linuxkpi_dma_fence.c \
	linuxkpi_dma_fence_array.c \
	linuxkpi_dma_fence_chain.c \
	linuxkpi_dma_fence_unwrap.c \
	linuxkpi_dma_resv.c \
	linuxkpi_sync_file.c \
	linuxkpi_dmabufkmod.c
SRCS+=	${LINUXKPI_GENSRCS}

CFLAGS+=	${LINUXKPI_INCLUDES}
# The Linux 6.14 API, as drm-kmod master uses.
CFLAGS+=	-DLINUXKPI_VERSION=61400
# iosys-map.h, included through dma-buf.h, does arithmetic on void pointers.
CWARNFLAGS.linuxkpi_dma_buf.c=	-Wno-pointer-arith
CWARNFLAGS.linuxkpi_dma_fence_unwrap.c=	-Wno-pointer-arith -Wno-cast-qual
CWARNFLAGS.linuxkpi_dma_fence.c=	-Wno-pointer-arith
CWARNFLAGS.linuxkpi_dma_fence_array.c=	-Wno-pointer-arith
CWARNFLAGS.linuxkpi_dma_fence_chain.c=	-Wno-pointer-arith
CWARNFLAGS.linuxkpi_dma_resv.c=	-Wno-pointer-arith
CWARNFLAGS.linuxkpi_sync_file.c=	-Wno-pointer-arith

EXPORT_SYMS=	YES

.include <bsd.kmod.mk>
