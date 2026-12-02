/*
 * Copyright (c) 2020 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
 *
 * Count the total number of IO done by the tests.
 *
 */

/*===========================================================================

                        EDIT HISTORY FOR MODULE

  This section contains comments describing changes made to the module.
  Notice that changes are listed in reverse chronological order.

  $Header: $
  $DateTime: $
  $Author: $

when         who   what, where, why
----------   ---   ---------------------------------------------------------
2020-10-06   wek   Create.

===========================================================================*/

#include <pthread.h>
#include <stdint.h>
#include <unistd.h>

#include "fv_comdef.h"
#include "io_sum.h"
#include "fv_log.h"


struct total_io_counts
{
  uint64 read_bytes;
  uint64 written_bytes;
  int init;
  pthread_mutex_t tally_mutex;
};

struct total_io_counts total_test_io = {0};


static int init_io_tally(void)
{
  struct total_io_counts *total_io = &total_test_io;
  int result = 0;
  if (total_io->init == 0)
  {
    result = pthread_mutex_init(&total_io->tally_mutex, NULL);
    if (result != 0)
    {
      FV_LOGE("Failed to initalize tally_mutex %d", result);
    }
    else
    {
      total_io->init = 1;
    }
  }
  return result;
}

int storage_add_bytes_read(uint64 num_bytes)
{
  struct total_io_counts *total_io = &total_test_io;
  int result;

  if (init_io_tally() != 0)
  {
    return -1;
  }

  result = pthread_mutex_lock (&total_io->tally_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the tally_mutex failed %d", result);
    return -1;
  }

  if (total_io->read_bytes < UINT64_MAX - num_bytes)
  {
    total_io->read_bytes += num_bytes;
  }
  else if (total_io->read_bytes != UINT64_MAX)
  {
    total_io->read_bytes = UINT64_MAX;
    FV_LOGE("INCREDIBLE! the test read more than %llu bytes (0x%llx). Keeping total read count at this value. Some thresholds may be incorrectly calculated.",
            (long long unsigned int)UINT64_MAX, (long long unsigned int)UINT64_MAX);

  }

  result = pthread_mutex_unlock (&total_io->tally_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the tally_mutex failed %d", result);
    return -1;
  }

  return 0;
}

int storage_add_bytes_written(uint64 num_bytes)
{
  struct total_io_counts *total_io = &total_test_io;
  int result;

  if (init_io_tally() != 0)
  {
    return -1;
  }

  result = pthread_mutex_lock (&total_io->tally_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the tally_mutex failed %d", result);
    return -1;
  }

  if (total_io->written_bytes < UINT64_MAX - num_bytes)
  {
    total_io->written_bytes += num_bytes;
  }
  else if (total_io->written_bytes != UINT64_MAX)
  {
    total_io->written_bytes = UINT64_MAX;
    FV_LOGE("INCREDIBLE! the test wrote more than %lld bytes (0x%llx). Keeping total written count at this value. Some thresholds may be incorrectly calculated.",
            (long long unsigned int)UINT64_MAX, (long long unsigned int)UINT64_MAX);

  }

  result = pthread_mutex_unlock (&total_io->tally_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the tally_mutex failed %d", result);
    return -1;
  }

  return total_io->written_bytes;
}


ssize_t storage_read(int fd, void *buffer, size_t count)
{
  ssize_t result;

  result = read (fd, buffer, count);
  if (result > 0)
  {
    storage_add_bytes_read(result);
  }
  return result;
}


ssize_t storage_write(int fd, const void *buffer, size_t count)
{
  ssize_t result;

  result = write (fd, buffer, count);
  if (result > 0)
  {
    storage_add_bytes_written(result);
  }
  return result;
}

uint64 storage_total_io_bytes(uint64 *read_bytes, uint64 *written_bytes)
{
  struct total_io_counts *total_io = &total_test_io;
  uint64 total = 0;
  int result;

  result = pthread_mutex_lock (&total_io->tally_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the tally_mutex failed %d", result);
    goto done;
  }

  if (total_io->read_bytes > UINT64_MAX - total_io->written_bytes)
  {
    FV_LOGE("INCREDIBLE! read %lld and wrote %lld, which is greater than 0x%llx, returning max possible",
            (long long unsigned int) total_io->read_bytes,
            (long long unsigned int) total_io->written_bytes,
            (long long unsigned int) UINT64_MAX);
    total = UINT64_MAX;
  }
  else
  {
    total = total_io->read_bytes + total_io->written_bytes;
  }

  if (read_bytes != NULL)
    *read_bytes = total_io->read_bytes;
  if (written_bytes != NULL)
    *written_bytes = total_io->written_bytes;

  result = pthread_mutex_unlock (&total_io->tally_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the tally_mutex failed %d", result);
  }

done:
  return total;
}
