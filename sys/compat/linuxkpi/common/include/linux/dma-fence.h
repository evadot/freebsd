/*-
 * Copyright (c) 2022 Beckhoff Automation GmbH & Co. KG
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 */

#ifndef __LINUX_DMA_FENCE_H_
#define __LINUX_DMA_FENCE_H_

#include <linux/err.h>
#include <linux/wait.h>
#include <linux/list.h>
#include <linux/bitops.h>
#include <linux/kref.h>
#include <linux/sched.h>
#include <linux/printk.h>
#include <linux/rcupdate.h>
#include <linux/timekeeping.h>

/* The symbols of the linuxkpi_dmabuf module carry the lkpi_ prefix. */
#define	__dma_fence_is_later	lkpi___dma_fence_is_later
#define	dma_fence_add_callback	lkpi_dma_fence_add_callback
#define	dma_fence_allocate_private_stub	lkpi_dma_fence_allocate_private_stub
#define	dma_fence_array_ops	lkpi_dma_fence_array_ops
#define	dma_fence_chain_ops	lkpi_dma_fence_chain_ops
#define	dma_fence_context_alloc	lkpi_dma_fence_context_alloc
#define	dma_fence_default_wait	lkpi_dma_fence_default_wait
#define	dma_fence_describe	lkpi_dma_fence_describe
#define	dma_fence_enable_sw_signaling	lkpi_dma_fence_enable_sw_signaling
#define	dma_fence_free	lkpi_dma_fence_free
#define	dma_fence_get	lkpi_dma_fence_get
#define	dma_fence_get_rcu	lkpi_dma_fence_get_rcu
#define	dma_fence_get_rcu_safe	lkpi_dma_fence_get_rcu_safe
#define	dma_fence_get_status	lkpi_dma_fence_get_status
#define	dma_fence_get_status_locked	lkpi_dma_fence_get_status_locked
#define	dma_fence_get_stub	lkpi_dma_fence_get_stub
#define	dma_fence_init	lkpi_dma_fence_init
#define	dma_fence_is_array	lkpi_dma_fence_is_array
#define	dma_fence_is_chain	lkpi_dma_fence_is_chain
#define	dma_fence_is_later	lkpi_dma_fence_is_later
#define	dma_fence_is_later_or_same	lkpi_dma_fence_is_later_or_same
#define	dma_fence_is_signaled	lkpi_dma_fence_is_signaled
#define	dma_fence_is_signaled_locked	lkpi_dma_fence_is_signaled_locked
#define	dma_fence_later	lkpi_dma_fence_later
#define	dma_fence_put	lkpi_dma_fence_put
#define	dma_fence_release	lkpi_dma_fence_release
#define	dma_fence_remove_callback	lkpi_dma_fence_remove_callback
#define	dma_fence_set_deadline	lkpi_dma_fence_set_deadline
#define	dma_fence_set_error	lkpi_dma_fence_set_error
#define	dma_fence_signal	lkpi_dma_fence_signal
#define	dma_fence_signal_locked	lkpi_dma_fence_signal_locked
#define	dma_fence_signal_timestamp	lkpi_dma_fence_signal_timestamp
#define	dma_fence_signal_timestamp_locked	lkpi_dma_fence_signal_timestamp_locked
#define	dma_fence_timestamp	lkpi_dma_fence_timestamp
#define	dma_fence_wait	lkpi_dma_fence_wait
#define	dma_fence_wait_any_timeout	lkpi_dma_fence_wait_any_timeout
#define	dma_fence_wait_timeout	lkpi_dma_fence_wait_timeout

struct dma_fence_ops;

struct dma_fence {
	spinlock_t *lock;
	const struct dma_fence_ops *ops;
	union {
		struct list_head cb_list;
		ktime_t timestamp;
		struct rcu_head rcu;
	};
	u64 context;
	u64 seqno;
	unsigned long flags;
	struct kref refcount;
	int error;
};

struct dma_fence_cb;

typedef void (*dma_fence_func_t)(struct dma_fence *fence,
				 struct dma_fence_cb *cb);

struct dma_fence_cb {
	struct list_head node;
	dma_fence_func_t func;
};

struct dma_fence_ops {
	bool use_64bit_seqno;

	const char * (*get_driver_name)(struct dma_fence *fence);
	const char * (*get_timeline_name)(struct dma_fence *fence);
	bool (*enable_signaling)(struct dma_fence *fence);
	bool (*signaled)(struct dma_fence *fence);
	signed long (*wait)(struct dma_fence *fence,
			    bool intr, signed long timeout);
	void (*release)(struct dma_fence *fence);
	void (*fence_value_str)(struct dma_fence *fence, char *str, int size);
	void (*timeline_value_str)(struct dma_fence *fence,
				   char *str, int size);
	void (*set_deadline)(struct dma_fence *fence, ktime_t deadline);
};

enum dma_fence_flag_bits {
	DMA_FENCE_FLAG_SIGNALED_BIT,
	DMA_FENCE_FLAG_TIMESTAMP_BIT,
	DMA_FENCE_FLAG_ENABLE_SIGNAL_BIT,
	DMA_FENCE_FLAG_USER_BITS, /* must always be last member */
};

extern const struct dma_fence_ops lkpi_dma_fence_array_ops;
extern const struct dma_fence_ops lkpi_dma_fence_chain_ops;

void lkpi_dma_fence_init(struct dma_fence *fence, const struct dma_fence_ops *ops,
    spinlock_t *lock, u64 context, u64 seqno);
void lkpi_dma_fence_release(struct kref *kref);
void lkpi_dma_fence_free(struct dma_fence *fence);
void lkpi_dma_fence_describe(struct dma_fence *fence, struct seq_file *seq);
int lkpi_dma_fence_signal(struct dma_fence *fence);
int lkpi_dma_fence_signal_locked(struct dma_fence *fence);
int lkpi_dma_fence_signal_timestamp(struct dma_fence *fence, ktime_t timestamp);
int lkpi_dma_fence_signal_timestamp_locked(struct dma_fence *fence,
				      ktime_t timestamp);
signed long lkpi_dma_fence_default_wait(struct dma_fence *fence,
    bool intr, signed long timeout);
int lkpi_dma_fence_add_callback(struct dma_fence *fence,
    struct dma_fence_cb *cb, dma_fence_func_t func);
bool lkpi_dma_fence_remove_callback(struct dma_fence *fence,
    struct dma_fence_cb *cb);
void lkpi_dma_fence_enable_sw_signaling(struct dma_fence *fence);
int lkpi_dma_fence_get_status(struct dma_fence *fence);
signed long lkpi_dma_fence_wait_timeout(struct dma_fence *,
    bool intr, signed long timeout);
signed long lkpi_dma_fence_wait_any_timeout(struct dma_fence **fences,
    uint32_t count, bool intr, signed long timeout, uint32_t *idx);
void lkpi_dma_fence_set_deadline(struct dma_fence *fence, ktime_t deadline);
struct dma_fence *lkpi_dma_fence_get_stub(void);
struct dma_fence *lkpi_dma_fence_allocate_private_stub(ktime_t timestamp);
u64 lkpi_dma_fence_context_alloc(unsigned num);
void lkpi_dma_fence_put(struct dma_fence *fence);
struct dma_fence *lkpi_dma_fence_get(struct dma_fence *fence);
struct dma_fence *lkpi_dma_fence_get_rcu(struct dma_fence *fence);
struct dma_fence *lkpi_dma_fence_get_rcu_safe(struct dma_fence __rcu **fencep);
bool lkpi_dma_fence_is_signaled_locked(struct dma_fence *fence);
bool lkpi_dma_fence_is_signaled(struct dma_fence *fence);
bool lkpi___dma_fence_is_later(uint64_t f1, uint64_t f2,
    const struct dma_fence_ops *ops);
bool lkpi_dma_fence_is_later(struct dma_fence *f1, struct dma_fence *f2);
bool lkpi_dma_fence_is_later_or_same(struct dma_fence *f1, struct dma_fence *f2);
struct dma_fence *lkpi_dma_fence_later(struct dma_fence *f1, struct dma_fence *f2);
int lkpi_dma_fence_get_status_locked(struct dma_fence *fence);
void lkpi_dma_fence_set_error(struct dma_fence *fence, int error);
ktime_t lkpi_dma_fence_timestamp(struct dma_fence *fence);
signed long lkpi_dma_fence_wait(struct dma_fence *fence, bool intr);
bool lkpi_dma_fence_is_array(struct dma_fence *fence);
bool lkpi_dma_fence_is_chain(struct dma_fence *fence);
static inline bool
dma_fence_is_container(struct dma_fence *fence)
{
	return (dma_fence_is_array(fence) || dma_fence_is_chain(fence));
}

#define	dma_fence_begin_signalling() true
#define	dma_fence_end_signalling(cookie) do { (void)cookie; } while (0)

#define	__dma_fence_might_wait	(void)

#endif
