/*
 * Copyright (c) 2026 Emmanuel Vadot <manu@FreeBSD.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

/*
 * sw_sync: a software fence source for testing, /dev/sw_sync.
 *
 * Nothing but a GPU creates a dma_fence that stays pending, which makes the
 * sync_file, dma_fence_array, dma_fence_unwrap and syncobj code untestable
 * without one.  This device gives a test program fences that it signals
 * itself:
 *
 *  - each open of /dev/sw_sync is a timeline (a counter that starts at 0);
 *  - SW_SYNC_IOC_CREATE_FENCE returns a sync_file file descriptor holding a
 *    fence that is signaled when the timeline reaches the given value;
 *  - SW_SYNC_IOC_INC advances the timeline and signals the fences it reaches;
 *  - closing the timeline signals the fences that are left with -ENOENT.
 *
 * The ioctl numbers and structures are the ones of the Linux userspace API
 * (linux/sw_sync.h), so that tools written for it work.   A test device, not for
 * production machines.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <sys/ioccom.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/proc.h>

#include <linux/dma-fence.h>
#include <linux/file.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/sync_file.h>

struct sw_sync_create_fence_data {
	uint32_t	value;
	char		name[32];
	int32_t		fence;		/* returned file descriptor */
};

#define	SW_SYNC_IOC_MAGIC		'W'
#define	SW_SYNC_IOC_CREATE_FENCE	_IOWR(SW_SYNC_IOC_MAGIC, 0, \
					    struct sw_sync_create_fence_data)
#define	SW_SYNC_IOC_INC			_IOW(SW_SYNC_IOC_MAGIC, 1, uint32_t)

struct sw_timeline {
	struct kref		ref;
	spinlock_t		lock;		/* also the lock of its fences */
	u64			context;
	uint32_t		value;
	struct list_head	pending;	/* fences not signaled yet */
	char			name[32];
};

struct sw_fence {
	struct dma_fence	base;
	struct sw_timeline	*tl;
	struct list_head	link;
};

static struct cdev *sw_sync_dev;

static struct sw_fence *
to_sw_fence(struct dma_fence *fence)
{

	return (container_of(fence, struct sw_fence, base));
}

static void
tl_release(struct kref *ref)
{

	kfree(container_of(ref, struct sw_timeline, ref));
}

static void
tl_put(struct sw_timeline *tl)
{

	kref_put(&tl->ref, tl_release);
}

static const char *
sw_fence_driver_name(struct dma_fence *fence)
{

	return ("sw_sync");
}

static const char *
sw_fence_timeline_name(struct dma_fence *fence)
{

	return (to_sw_fence(fence)->tl->name);
}

/* Called with the timeline lock held. */
static bool
sw_fence_signaled(struct dma_fence *fence)
{

	return ((int32_t)(to_sw_fence(fence)->tl->value -
	    (uint32_t)fence->seqno) >= 0);
}

static void
sw_fence_release(struct dma_fence *fence)
{
	struct sw_fence *pt = to_sw_fence(fence);

	tl_put(pt->tl);
	dma_fence_free(fence);
}

static const struct dma_fence_ops sw_fence_ops = {
	.get_driver_name = sw_fence_driver_name,
	.get_timeline_name = sw_fence_timeline_name,
	.signaled = sw_fence_signaled,
	.release = sw_fence_release,
};

/* Signal the fences the timeline has reached (all with error != 0). */
static void
tl_signal(struct sw_timeline *tl, bool all, int error)
{
	struct sw_fence *pt, *tmp;
	LIST_HEAD(done);

	spin_lock(&tl->lock);
	list_for_each_entry_safe(pt, tmp, &tl->pending, link) {
		if (!all && !dma_fence_is_signaled_locked(&pt->base))
			continue;
		if (all) {
			dma_fence_set_error(&pt->base, error);
			dma_fence_signal_locked(&pt->base);
		}
		list_move_tail(&pt->link, &done);
	}
	spin_unlock(&tl->lock);

	/* The list held a reference on each fence: drop it outside the lock. */
	list_for_each_entry_safe(pt, tmp, &done, link) {
		list_del_init(&pt->link);
		dma_fence_put(&pt->base);
	}
}

static int
sw_create_fence(struct sw_timeline *tl, struct sw_sync_create_fence_data *d)
{
	struct sw_fence *pt;
	struct sync_file *sf;
	int fd;

	fd = get_unused_fd_flags(O_CLOEXEC);
	if (fd < 0)
		return (-fd);
	pt = kzalloc(sizeof(*pt), GFP_KERNEL);
	if (pt == NULL) {
		put_unused_fd(fd);
		return (ENOMEM);
	}
	kref_get(&tl->ref);
	pt->tl = tl;
	INIT_LIST_HEAD(&pt->link);
	dma_fence_init(&pt->base, &sw_fence_ops, &tl->lock, tl->context,
	    d->value);
	sf = sync_file_create(&pt->base);
	if (sf == NULL) {
		dma_fence_put(&pt->base);
		put_unused_fd(fd);
		return (ENOMEM);
	}
	spin_lock(&tl->lock);
	if (!dma_fence_is_signaled_locked(&pt->base)) {
		dma_fence_get(&pt->base);	/* the reference of the list */
		list_add_tail(&pt->link, &tl->pending);
	}
	spin_unlock(&tl->lock);
	fd_install(fd, sf->file);
	dma_fence_put(&pt->base);		/* ours: the sync_file has its own */
	d->fence = fd;
	return (0);
}

static void
sw_dtor(void *data)
{
	struct sw_timeline *tl = data;

	tl_signal(tl, true, -ENOENT);
	tl_put(tl);
}

static int
sw_open(struct cdev *dev, int oflags, int devtype, struct thread *td)
{
	struct sw_timeline *tl;
	int error;

	tl = kzalloc(sizeof(*tl), GFP_KERNEL);
	if (tl == NULL)
		return (ENOMEM);
	kref_init(&tl->ref);
	spin_lock_init(&tl->lock);
	INIT_LIST_HEAD(&tl->pending);
	tl->context = dma_fence_context_alloc(1);
	strlcpy(tl->name, td->td_proc->p_comm, sizeof(tl->name));
	error = devfs_set_cdevpriv(tl, sw_dtor);
	if (error != 0)
		tl_put(tl);
	return (error);
}

static int
sw_ioctl(struct cdev *dev, u_long cmd, caddr_t data, int fflag,
    struct thread *td)
{
	struct sw_timeline *tl;
	int error;

	if ((error = devfs_get_cdevpriv((void **)&tl)) != 0)
		return (error);
	switch (cmd) {
	case SW_SYNC_IOC_CREATE_FENCE:
		return (sw_create_fence(tl,
		    (struct sw_sync_create_fence_data *)data));
	case SW_SYNC_IOC_INC:
		spin_lock(&tl->lock);
		tl->value += *(uint32_t *)data;
		spin_unlock(&tl->lock);
		tl_signal(tl, false, 0);
		return (0);
	default:
		return (ENOTTY);
	}
}

static struct cdevsw sw_cdevsw = {
	.d_version = D_VERSION,
	.d_name = "sw_sync",
	.d_open = sw_open,
	.d_ioctl = sw_ioctl,
};

static int
sw_sync_modevent(module_t mod, int what, void *arg)
{

	switch (what) {
	case MOD_LOAD:
		sw_sync_dev = make_dev(&sw_cdevsw, 0, UID_ROOT, GID_WHEEL,
		    0600, "sw_sync");
		return (sw_sync_dev == NULL ? ENXIO : 0);
	case MOD_UNLOAD:
		if (sw_sync_dev != NULL)
			destroy_dev(sw_sync_dev);
		return (0);
	default:
		return (EOPNOTSUPP);
	}
}

static moduledata_t sw_sync_mod = {
	"sw_sync",
	sw_sync_modevent,
	NULL
};

DECLARE_MODULE(sw_sync, sw_sync_mod, SI_SUB_DRIVERS, SI_ORDER_ANY);
MODULE_VERSION(sw_sync, 1);
MODULE_DEPEND(sw_sync, linuxkpi, 1, 1, 1);
MODULE_DEPEND(sw_sync, linuxkpi_dmabuf, 1, 1, 1);
