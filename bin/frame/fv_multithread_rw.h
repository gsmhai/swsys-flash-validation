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

#ifndef __FV_MULTITHREADED_RW_H__
#define __FV_MULTITHREADED_RW_H__

#include "fv_comdef.h"

enum fv_multithread_rw_op {
	READ_LOOP,
	MULTITHREAD_OP_MAX,
};

/* Initialize data structures and threads to do IO on each partition. */
int fv_multithread_rw_init(enum fv_multithread_rw_op op);

/* Start execution of all the threads. All threads will wait until
 * this call is made to start IO operations.
 */
int fv_multithread_rw_start(void);

/* Indicate to the threads to stop. When this call returns all threads have
 * finished IOs.
 */
int fv_multithread_rw_stop(void);

/* Get the total number of bytes read by all the threads between start and stop.
 */
uint64 fv_multithread_rw_get_bytes_read(void);
/* Get the total number of bytes written by all the threads between start and stop. */
uint64 fv_multithread_rw_get_bytes_written(void);

/* Cleanup data structures initalized */
int fv_multithread_rw_deinit(void);

/* Remove the provided file and concurrently do reads to disk.
 *
 * param remove_file  File to delete/remove.
 * param test_time    Number of seconds to read from diks.
 *
 * return 0 on failure, number of bytes read on success.
 */
uint64 fv_multithread_read_and_rm(const char *remove_file, uint32 test_time);

#endif /* __FV_MULTITHREADED_RW_H__ */
