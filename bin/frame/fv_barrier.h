/*
 * Copyright (c) 2019 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
 *
 * Barrier implementation. Android NDK does not provide an implementation for
 * barrier. This file implements the barrier using other pthread primitives.
 *
 * The same implementation exists in storage_bench_mt.c which should migrate
 * to this implementation at a later version.
 */

/*===========================================================================
 *
 * EDIT HISTORY FOR MODULE
 *
 * This section contains comments describing changes made to the module.
 * Notice that changes are listed in reverse chronological order.
 *
 * $Header: $
 * $DateTime: $
 * $Author: $
 *
 * when         who   what, where, why
 * ----------   ---   ---------------------------------------------------------
 * 2019-11-05   wek   Create
 *
 * ===========================================================================
 */

#ifndef __FV_BARRIER_H__
#define __FV_BARRIER_H__

#include <pthread.h>

struct fv_barrier_d {
	pthread_mutex_t mutex; /* Mutex used in the barrier. */
	pthread_cond_t cond;   /* Conditional variable for barrier. */
	unsigned int limit;    /* Number of threads that need to call wait so all
                                * of them return are woken up.
                                */
	unsigned int count;    /* Number of threads waiting. */
};

/* Initialize the barrier structure to block to */
int fv_barrier_init(struct fv_barrier_d *barrier, unsigned int count);
int fv_barrier_wait(struct fv_barrier_d *barrier);
int fv_barrier_destroy(struct fv_barrier_d *barrier);

#endif /* __FV_BARRIER_H__ */
