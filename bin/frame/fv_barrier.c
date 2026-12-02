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

                        EDIT HISTORY FOR MODULE

  This section contains comments describing changes made to the module.
  Notice that changes are listed in reverse chronological order.

  $Header: $
  $DateTime: $
  $Author: $

when         who   what, where, why
----------   ---   ---------------------------------------------------------
2019-11-05   wek   Create

===========================================================================*/

#include <errno.h>

#include "fv_barrier.h"
#include "fv_log.h"


/* Initialize the data associated with the barrier.
   @param barrier Barrier structure to wait on.
   @param count   Number of threads that need to be called for all the
                  threads to be woken up.

   @return 0 on success -1 on error.
*/
int fv_barrier_init (struct fv_barrier_d *barrier, unsigned int count)
{
  int result;

  barrier->limit = count;
  barrier->count = 0;

  result = pthread_mutex_init(&barrier->mutex, NULL);
  if (result != 0)
  {
    FV_LOGERRNO ("Creating the barrier mutex failed %d", result);
    return -1;
  }

  result = pthread_cond_init(&barrier->cond, NULL);
  if (result != 0)
  {
    FV_LOGERRNO ("Creating the barrier cond failed %d", result);
    goto error;
  }

  return 0;

error:
  pthread_mutex_destroy (&barrier->mutex);
  return -1;
}

/* Destroy the multi threaded barrier.
   @param barrier Barrier structure to wait on.

   @return 0 on success -1 on error.
*/
int fv_barrier_destroy (struct fv_barrier_d *barrier)
{
  int result;
  int res = 0;
  result = pthread_mutex_destroy (&barrier->mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Destroying the barrier mutex failed %d", result);
    res = -1;
  }

  result = pthread_cond_destroy (&barrier->cond);
  if (result != 0)
  {
    FV_LOGERRNO ("Destroying the barrier cond failed %d", result);
    res = -1;
  }

  return res;
}

/* Wait for all the threads to be ready.
   @param barrier Barrier structure to wait on.

   @return 0 on success -1 on error.
*/
int fv_barrier_wait (struct fv_barrier_d *barrier)
{
  int result, res = 0;

  result = pthread_mutex_lock (&barrier->mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the barrier mutex failed %d", result);
    return -1;
  }

  barrier->count++;

  /* If we reached the limit on the number of threads waiting, send the signal*/
  if (barrier->count >= barrier->limit)
  {
    barrier->count = 0;
    result = pthread_cond_broadcast (&barrier->cond);
    if (result != 0)
    {
      FV_LOGERRNO ("Brodcast the barrier cond failed %d", result);
      res = -1;
    }

  }
  else
  {
    result = pthread_cond_wait (&barrier->cond, &barrier->mutex);
    if (result != 0)
    {
      FV_LOGERRNO ("Wait the barrier cond failed %d", result);
      res = -1;
    }
  }

  result = pthread_mutex_unlock (&barrier->mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Unlock the barrier mutex failed %d", result);
    res = -1;
  }

  return res;
}
