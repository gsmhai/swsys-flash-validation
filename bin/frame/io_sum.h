/*
 * Copyright (c) 2020 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
 *
 * Count the total number of IO done by the tests.
 *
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
 * 2020-10-06   wek   Create.
 *
 * ===========================================================================
 */

#ifndef __IO_SUM__
#define __IO_SUM__

/* All reads and writes on the framework should go through this function,
 * this so the test can account for all the IO done to the storage device
 * and estimate the number of acceptable errors.
 */

/* If some operation did some IO to storage, use these APIs to account for
 * the amount of data read/written.
 */
int storage_add_bytes_read(uint64 num_bytes);
int storage_add_bytes_written(uint64 num_bytes);

/* Abstraction for reads. */
ssize_t storage_read(int fd, void *buffer, size_t count);

/* Abstraction for writes. */
ssize_t storage_write(int fd, const void *buffer, size_t count);

/* Get the total number of reads+writes done by the test. */
uint64 storage_total_io_bytes(uint64 *read_bytes, uint64 *written_bytes);

#endif /* __IO_SUM__ */
