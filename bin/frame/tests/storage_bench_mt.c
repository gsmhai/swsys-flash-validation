/*
 * Copyright (c) 2016-2020 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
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
2020-10-07   wek   Keep track of the number of reads/writes going to storage
2019-12-13   wek   Change log lines to FV_LOG macros.
2017-02-23   wek   Use 64 bit offsets instead of architecture dependent off_t
2016-06-07   wek   Large file size support.
2016-06-03   wek   Yet another test framework. Based on Tamio.

===========================================================================*/

/* Benchmark to test multi threaded storage performance.

   The logic is split into two sections:
   worker threads: Execute the work units or worksheets created by the master
          process.
   Master Process: Creates a  worksheets or tasks for each thread, then it
          spawns threads to handle the recently created work. Then waits
          for the threads to end and collects the results.
          It will also summarize the data and print out the statistics.
          The worksheets is an array that contains the what the thread needs
          to do and the thread uses the same structure to populate the
          results.
          Each thread will take one element from the worksheet array (called
          work_buf) for its work.
 */


#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <math.h>
#include <stdint.h>
#include <pthread.h>
#include <malloc.h>

#include "fv_frame.h"
#include "fv_tests.h"
#include "fv_log.h"
#include "fv_multithread_rw.h"
#include "io_sum.h"

#define TOTAL_SECONDS_READ_AFTER_DISCARD 180 /* default 180 */

#define MAKE_MB(x)      (x * 1024 * 1024)

#define MIN_TEST_TIME 15 // in secs
#define NUM_SEQ_TESTS 2
#define NUM_RAND_TESTS  2

#define SEQ_LARGE_REC_SIZE      (4*1024*1024)
#define SEQ_SMALL_REC_SIZE      (64*1024)
#define RAND_SMALL_REC_SIZE     (4*1024)
#define RAND_LARGE_REC_SIZE     (64*1024)
//#define ALIGNMENT_SIZE          (4*1024)

#define IOPS_BLOCK_SIZE         (4*1024) /*Value used for calculating IOPS */

#define MAX_NUM_SAMPLES         (3)
#define MAX_THREADS             (8)
#define DEFAULT_TIME_SECS       60.0

#define SEQW_LARGE_THRESHOLD      (0.22) /* % of total time */
#define SEQR_LARGE_THRESHOLD      (0.08) /* % of total time */
#define SEQR_SMALL_THRESHOLD      (0.10) /* % of total time */
#define RANDW_LARGE_THRESHOLD     (0.07) /* % of total time */
#define RANDW_SMALL_THRESHOLD     (0.11) /* % of total time */
#define RANDR_LARGE_THRESHOLD     (0.08) /* % of total time */
#define RANDR_SMALL_THRESHOLD     (0.11) /* % of total time */
#define MIX_RW_THRESHOLD          (0.23) /* % of total time */

/* While creating the file on the first sequential write request
 * create/grow a file with size SEQW_GROW_FILE_PCT_AVAIL*Available
 * Space for each iteration. This is done to fill the file system
 * close to max capacity. The amount of space consumed by the file
 * metadata is different for each file system. This approach of
 * growing the file and checking the space available will cause
 * the file system to be almost full regardless of the metadata
 * overhead, unless the overhead for a single large file is
 * more than 4.69%. There is no hard evidence why to select
 * 95.31% to fill with each iteration over other percentages.
 * it needs to be large enough to fill the file system as much
 * as possible but not too large that will cause errors on F2FS.
 */
#define SEQW_GROW_FILE_PCT(x)  ((x * 61)/64)

/* Minimum size we need to get valid test results.
 * There is no hard evidence why 256MB must be a minimum,
 * but it is good to make sure that we are testing at least
 * some acceptable chunk to indicate the test passed.
 * note that the benchmark test was written for a minimum
 * file size of 192MBytes in mind */
#define MINIMUM_AVAILABLE_SPACE_REQURIED (256*1024*1024)

/* Number of Bytes written with each work order. For example, write
   128MBytes using 8 threads, each thread would write 16MByte. */
#define SEQ_LARGE_TASK_SIZE(total_size)      (total_size)
/* Define the rest in terms of the Large task size using ratios
 * this ratios were derived from the original value of Large size of 192Mb.*/
#define SEQ_SMALL_TASK_SIZE(total_size)      ((total_size / 12) * 11 )

/* Number of Bytes read with each random work order. For example, read
   1MBytes using 8 threads, each thread would write 128KByte. */
#define RANDR_LARGE_TASK_SIZE(total_size)      ((total_size / 3) * 2)
#define RANDR_SMALL_TASK_SIZE(total_size)      (total_size / 6)

/* Write sizes for Random work orders. */
#define RANDW_LARGE_TASK_SIZE(total_size)      (total_size / 6)
#define RANDW_SMALL_TASK_SIZE(total_size)      (total_size / 24)

#define LEN_ERRNO_STR      20 /* Length of buffers to hold the string for errornum. */

enum work_type
{
  FILL_BUFFER,
  SEQ_WRITE,
  SEQ_READ,
  RAND_WRITE,
  RAND_READ,
  MIXED_READ_WRITE,
};

/* The task the worker needs to do, for example:
 * Sequential writes of 64K starting at offset 0 until 1MB written. */
struct work_request
{
  enum work_type type;
  unsigned int block_size; /* Size of each operation. */
  off64_t size;   /* How many total bytes to write, should be
                   * multiple of block_size. */
  off64_t file_size; /* Maximum size of the file. */
  off64_t offset;    /* At what offset to start writting to */
  const char *filepath; /* File to write to. */
  char *buffer;   /* Buffer to use for read/write. */
};

/* Response on how much time it took to complete this request and
 * the throughput on for that. */
struct work_response
{
  struct timespec start;
  struct timespec end;
  off64_t bytes_read;
  off64_t bytes_write;
  double total_time;
};

/* Structure for the worker thread, instructions on what to do and
 * return value. */
struct work_unit
{
  int thread_id; /* Thread ID, for debugging. */
  uint64_t rand_seed; /* Last random seed. Individual seeds per threads to
                         avoid collisions and make it run fast.*/
  int fd; /* File descriptor, on abort needs to be closed. */
  struct work_request req;
  struct work_response response;
};

/* Array for worksheets. */
struct work_unit work_buf[MAX_THREADS];
pthread_t worker[MAX_THREADS];

/* Buffers used for reading and writing to the file. */
char *data_buffer[MAX_THREADS];

/* Temporary buffers to hold the results of each sample run. */
double read_samples[MAX_NUM_SAMPLES];
double write_samples[MAX_NUM_SAMPLES];

/* Storage benchmark multi threaded measurement. */
struct sbmt_measurement
{
  float avg; /* Average */
  float stdev; /* Standard Deviation, 0 if not enough samples. */
  unsigned int num_samples; /* Number of samples taken. */
  float score; /* Score associated with this run.*/
};

/* List of all the Storage Benchmark Multi Threaded Results. */
struct sbmt_results
{
  struct sbmt_measurement sw4m;  /* Sequential Write 4MByte block size. */
  struct sbmt_measurement sr4m;  /* Sequential Read 4MByte block size. */
  struct sbmt_measurement sr64k; /* Sequential Read 64KByte block size. */
  struct sbmt_measurement rr64k; /* Random Read 64KByte block size. */
  struct sbmt_measurement rr4k;  /* Random Read 4KByte block size. */
  struct sbmt_measurement rw64k; /* Random Write 64KByte block size. */
  struct sbmt_measurement rw4k;  /* Random Write 4KByte block size. */
  struct sbmt_measurement mr;  /* Mixed block size read result. */
  struct sbmt_measurement mw;  /* Mixed block size write result.. */
};

/* Structure to hold all the results. */
struct sbmt_results sbmt_results;

struct sbmt_mixed_order
{
  enum work_type type; /* Type of work to do. */
  unsigned int block_size; /* Block size for the operation. */
  off64_t total_size; /* Total number of bytes to read/write */
};

/* Array of the things to do on mixed read/write test. */
struct sbmt_mixed_order mixed_tasks[] =
{
  /*Operation  Block size             Read/Write Byte count  */
  {SEQ_WRITE,  SEQ_LARGE_REC_SIZE,    MAKE_MB(32)},
  {SEQ_READ,   SEQ_LARGE_REC_SIZE,    MAKE_MB(64)},
  {SEQ_READ,   SEQ_SMALL_REC_SIZE,    MAKE_MB(32)},
  {RAND_READ,  RAND_LARGE_REC_SIZE,   MAKE_MB(16)},
  {RAND_READ,  RAND_LARGE_REC_SIZE*2, MAKE_MB(16)},
  {RAND_READ,  RAND_SMALL_REC_SIZE,   MAKE_MB(4)},
  {RAND_WRITE, RAND_SMALL_REC_SIZE,   MAKE_MB(2)},
  {RAND_WRITE, RAND_LARGE_REC_SIZE,   MAKE_MB(16)},
};


/*
  Android NDK Does not provide an implementation of barrier.
  Below is a barrier implementation using other pthread primitives
  present in Android NDK pthread implementation.*/

struct sbmt_barrier_d
{
  pthread_mutex_t mutex; /* Mutex used in the barrier. */
  pthread_cond_t  cond; /* Conditional variable for barrier. */
  unsigned int limit; /* Number of threads that need to call wait so all
                         of them return are woken up. */
  unsigned int count; /* Number of threads waiting. */
};

struct sbmt_barrier_d barrier_wait;

/* Initialize the data associated with the barrier.
   @param barrier Barrier structure to wait on.
   @param count   Number of threads that need to be called for all the
                  threads to be woken up.

   @return 0 on success -1 on error.
*/
int sbmt_barrier_init (struct sbmt_barrier_d *barrier, unsigned int count)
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

/* Destroy the storage benchmark multi threaded barrier.
   @param barrier Barrier structure to wait on.

   @return 0 on success -1 on error.
*/
int sbmt_barrier_destroy (struct sbmt_barrier_d *barrier)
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
int sbmt_barrier_wait (struct sbmt_barrier_d *barrier)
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

/* Generate some random value using LCG. use this instead of RAND, because
 * rand can be very slow and we don't need really good random numbers.
 * This is Simple "incomplete" implementation of Linear Congruential
 * Generator. */
uint64_t fast_rand(uint64_t *seed)
{
  uint64_t val = *seed;
  val = (3935559000370003845LL * val + 3037000493LL);
  *seed = val;
  return val & 0x7FFFFFFFFFFFFFFFLL;
}

/* Tries to drop the page cache in linux. */
void drop_cache (void)
{
  int fd;
  int result = 1;

  fd = open ("/proc/sys/vm/drop_caches", O_WRONLY);
  if (fd < 0)
  {
    FV_LOGE ("Failed to open the file to drop the page cache %d", errno);
    return;
  }

  result = storage_write (fd, "1", 1);
  if (result <= 0)
    FV_LOGE ("Failed to write to drop the page cache %d %d", result, errno);

  result = close (fd);
  if (result != 0)
    FV_LOGE ("Failed to close page cache file %d %d", result, errno);
}


/*
 * List of posible tasks that the worker thread can do.
 *
 */
static int fill_buffer_work (struct work_unit *work)
{
  unsigned int size = work->req.size / sizeof(int);
  unsigned int i;
  unsigned int val;
  uint64_t seed = work->thread_id;
  int *buf = (int *)work->req.buffer;

  for (i = 0; i < size; i++)
  {
    /* fill the buffer with some random value, this would prevent file
       systems with compression showing high performance. */
    val = (fast_rand (&seed) & 0xFFFFFFFF);
    *buf = val;
    buf++;
  }

  return size;
}

/* Write a certain amount of data using the given block size.

   @param fd          File descriptor to use.
   @param block_size  Number of bytes on each IO operation.
   @param tot_size    Total number of bytes for IO operation. Assumed to be
   multiple of block size.
   @param buffer      buffer to use for the IO.

   @return Number of bytes written.
*/
static off64_t seq_write (int fd, unsigned int block_size,
                        off64_t tot_size, off64_t offset,
                        const char *buffer)
{
  off64_t size = 0;
  int result;
  off64_t off;
  int wrote_zero = 0;
  off64_t available_space;

  off = lseek64 (fd, offset, SEEK_SET);
  if (off < 0)
  {
    FV_LOGERRNO ("Seek into file write at %lld failed with %lld",
                 (long long int)offset, (long long int)off);
    goto cleanup;
  }

  while (size < tot_size)
  {
    available_space = fv_available_space_bytes();
    if (available_space == -1)
    {
      FV_LOGE ("Could not get the available space on the file system %lld",
               (long long int)available_space);
      goto cleanup;
    }
    else if (available_space < 64 * 1024 * 1024)
    {
      off = lseek64 (fd, offset, SEEK_SET);
      if (off < 0)
      {
        FV_LOGERRNO ("Seek into file write at %lld failed with %lld",
                     (long long int)offset, (long long int)off);
        goto cleanup;
      }
      FV_LOGI ("The partition is full, seek into file write at %lld", (long long int)off);
      FV_LOGD ("offset %lld, size %lld", (long long int)offset, (long long int)size);
    }

    result = storage_write (fd, buffer, block_size);

    /* Check if returned error */
    if (result < 0)
    {
      FV_LOGERRNO ("Writing to file failed %d", result);
      goto cleanup;
    }
    else if (result == 0)
    {
      /* Check this is the second time the API returned 0*/
      if (wrote_zero != 0)
        goto cleanup;
      wrote_zero++;
    }

    if (result > 0)
      size += result;
  }

cleanup:
  result = fsync (fd);
  if (result != 0)
  {
    FV_LOGERRNO ("Failed to fsync file descriptor on seq_write %d", result);
  }

  return size;
}

/* Read a certain amount of data using the given block size.

   @param fd          File descriptor to use.
   @param block_size  Number of bytes on each IO operation.
   @param tot_size    Total number of bytes for IO operation. Assumed to be
   multiple of block size.
   @param offset      At what offset to start the operation.
   @param buffer      buffer to use for the IO.

   @return Number of bytes read.
*/
static off64_t seq_read (int fd, unsigned int block_size,
                     off64_t tot_size, off64_t offset,
                     char *buffer)
{
  off64_t size = 0;
  off64_t result;
  int wrote_zero = 0;

  result = lseek64 (fd, offset, SEEK_SET);
  if (result < 0)
  {
    FV_LOGERRNO ("Seek into file read at %lld failed with %lld",
                 (long long int)offset, (long long int)result);
    return 0;
  }

  while (size < tot_size)
  {
    result = storage_read (fd, buffer, block_size);

    /* Check if returned error */
    if (result < 0)
    {
      FV_LOGERRNO ("Reading to file failed %d", (int)result);
      return size;
    }
    else if (result == 0)
    {
      /* Check this is the second time the API returned 0*/
      if (wrote_zero != 0)
        return size;
      wrote_zero++;
    }
    size += result;
  }

  return size;
}

/* Read a certain amount of data using the given block size.

   @param fd          File descriptor to use.
   @param block_size  Number of bytes on each IO operation.
   @param tot_size    Total number of bytes for IO operation. Assumed to be
                      multiple of block size.
   @param max_offset  buffer to use for the IO.
   @param rand_seed   some value to make random access unique.
   @param buffer      buffer to use for the IO.

   @return Number of bytes written.
*/
static off64_t rand_write (int fd, unsigned int block_size,
                         off64_t tot_size, off64_t max_offset,
                         uint64_t *rand_seed, char *buffer)
{
  off64_t size = 0;
  off64_t result;
  int wrote_zero = 0;
  off64_t offset;

  /* Adjust the max offset, since we can't read/write beyond the end of the file. */
  max_offset -= block_size;

  while (size < tot_size)
  {
    /* Generate some offset for the IO operation. */
    offset = fast_rand (rand_seed);
    offset = offset % max_offset;

    /* The offset must be 4K aligned for the IO operation to return success
     * when using O_DIRECT. */
    offset = offset & ~(ALIGNMENT_SIZE - 1);

    /* If the write is going to go beyond the end of the file, move it so
       it doesn't */
    if (offset > max_offset - (off64_t)block_size)
      offset = max_offset - block_size;

    result = lseek64 (fd, offset, SEEK_SET);
    if (result < 0)
    {
      FV_LOGERRNO ("Seek into file rand write at %lld failed with %lld",
                   (long long int)offset, (long long int)result);
      goto cleanup;
    }

    result = storage_write (fd, buffer, block_size);

    /* Check if returned error */
    if (result < 0)
    {
      FV_LOGERRNO ("Writing to file failed %d", (int)result);
      goto cleanup;
    }
    else if (result == 0)
    {
      /* Check this is the second time the API returned 0*/
      if (wrote_zero != 0)
        goto cleanup;
      wrote_zero++;
    }
    size += result;
  }

cleanup:
  result = fsync (fd);
  if (result != 0)
  {
    FV_LOGERRNO ("Failed to fsync file descriptor on rand_write %d", (int)result);
  }

  return size;
}


/* Read a certain amount of data using the given block size.

   @param fd          File descriptor to use.
   @param block_size  Number of bytes on each IO operation.
   @param tot_size    Total number of bytes for IO operation. Assumed to be
                      multiple of block size.
   @param max_offset  buffer to use for the IO.
   @param rand_seed   some value to make random access unique. The updated value
                      has to be returned because the next run should continue
                      with a new random number.
   @param buffer      buffer to use for the IO.

   @return Number of bytes read.
*/
static off64_t rand_read (int fd, unsigned int block_size,
                        off64_t tot_size, off64_t max_offset,
                        uint64_t *rand_seed, char *buffer)
{
  off64_t size = 0;
  off64_t result;
  int wrote_zero = 0;
  off64_t offset;

  /* Adjust the max offset, since we can't read/write beyond the end of the file. */
  max_offset -= block_size;

  while (size < tot_size)
  {

    offset = fast_rand (rand_seed);
    offset = offset % max_offset;

    /* The offset must be 4K aligned for the IO operation to return success
     * when using O_DIRECT. */
    offset = offset & ~(ALIGNMENT_SIZE - 1);
    /* If the read is going to go beyond the end of the file, move it so
       it doesn't */
    if (offset > max_offset - (off64_t)block_size)
      offset = max_offset - block_size;

    result = lseek64 (fd, offset, SEEK_SET);
    if (result < 0)
    {
      FV_LOGERRNO ("Seek into file rand read at %lld failed with %lld",
                   (long long int)offset, (long long int)result);
      goto cleanup;
    }

    result = storage_read (fd, buffer, block_size);

    /* Check if returned error */
    if (result < 0)
    {
      FV_LOGERRNO ("RandRead to file failed %d", (int)result);
      goto cleanup;
    }
    else if (result == 0)
    {
      /* Check this is the second time the API returned 0*/
      if (wrote_zero != 0)
        goto cleanup;
      wrote_zero++;
    }
    size += result;
  }

cleanup:
  return size;
}

/* Read a certain amount of data using the given block size.

   @param fd          File descriptor to use.
   @param max_offset  buffer to use for the IO.
   @param start_idx   index to start for the mixed operations.
   @param rand_seed   Some value to make random access unique. The updated valuep
                      has to be returned because the next run should continue
                      with a new random number.
   @param buffer      buffer to use for the IO.
*/
static int mixed_read_write (int fd, unsigned int start_index,
                             off64_t max_offset,
                             uint64_t *rand_seed, char *buffer,
                             off64_t *bytes_read, off64_t *bytes_write)
{
  unsigned int i, block_size, index;
  off64_t offset, tot_size;
  off64_t b_read, b_write;
  unsigned int total_mixed_cases;
  enum work_type type;

  total_mixed_cases = sizeof (mixed_tasks) / sizeof (struct sbmt_mixed_order);

  index = start_index % total_mixed_cases;

  b_read = 0;
  b_write = 0;
  for (i = 0; i < total_mixed_cases; i++)
  {
    offset = fast_rand (rand_seed);
    offset = offset % max_offset;

    /* The offset must be 4K aligned for the IO operation to return success
     * when using O_DIRECT. */
    offset = offset & ~(ALIGNMENT_SIZE - 1);

    type = mixed_tasks[index].type;
    block_size = mixed_tasks[index].block_size;
    tot_size = mixed_tasks[index].total_size;

    switch (type)
    {
    case SEQ_WRITE:
      /* Check if going beyond the end of the file */
      if (offset > max_offset - (off64_t)block_size)
        offset = max_offset - block_size;
      b_write += seq_write (fd, block_size, tot_size, offset, buffer);
      break;
    case SEQ_READ:
      /* Check if going beyond the end of the file */
      if (offset > max_offset - (off64_t)block_size)
        offset = max_offset - block_size;
      b_read += seq_read (fd, block_size, tot_size, offset, buffer);
      break;
    case RAND_READ:
      b_read += rand_read (fd, block_size, tot_size, max_offset, rand_seed,
                           buffer);
      break;
    case RAND_WRITE:
      b_write += rand_write (fd, block_size, tot_size, max_offset, rand_seed,
                             buffer);
      break;
    default:
      FV_LOGE ("Invalid mixed test case %d %d", type, index);
      break;
    }
    index++;
    if (index >= total_mixed_cases)
      index = 0;
  }

  *bytes_write = b_write;
  *bytes_read = b_read;

  return 0;
}

/* Try to open a file. */
static int open_file_check (const char *filename)
{
  int fd;
  int ret;

  /* No need to open with O_SYNC because we will sync at the end of every
     write benchmark, no need to sync on every write call.
     The O_DIRECT flag will help on reducing the caching effects of the OS
     during reads and writes. */
  fd = open(filename, (O_CREAT | O_DIRECT | O_SYNC | O_RDWR), 0666);
  if (fd < 0) {
    ret = errno;
    if (ret == EINVAL) {
      /* Try opening without O_DIRECT */
      FV_LOGI ("start_tests: retry opening '%s' without O_DIRECT", filename);
      /* Don't open with O_DIRECT, but do add O_SYNC. O_DIRECT reduces the
         effect of the OS caching during writes. If we don't have O_DIRECT
         support, then we should flush on every write call to reduce
         the OS caching effects and not get inflated benchmark results. */
      fd = open(filename, (O_CREAT | O_SYNC | O_RDWR), 0666);
      if (fd < 0) {
        FV_LOGE ("start_tests: can't open any file descriptor for '%s'", filename);
      }
    } else {
      FV_LOGE ("start_tests: error %d opening file descriptor for '%s'", ret, filename);
    }
  }
  return fd;
}

/* Return the time in seconds between start and end */
static double calc_delta(struct timespec *start, struct timespec *end)
{
  double stime = (double)start->tv_sec + (double)start->tv_nsec/(1000.0 * 1000.0 * 1000.0);
  double etime = (double)end->tv_sec + (double)end->tv_nsec/(1000.0 * 1000.0 * 1000.0);
  return (etime - stime);
}

/* Handles when a thread is killed before its is done. */
static void worker_thread_cancel (int sig)
{
  FV_LOGE ("Signal %d to thread received, killing", sig);

  pthread_exit (NULL);

}

/* The basic worker thread, it will take a work unit,
 * open the file wait for all other threads to be ready
 * and execute the requested work.*/
static void *worker_thread(void *work_u)
{
  struct work_unit *work;
  int result;
  int fd = -1;
  double total_time;
  off64_t total_read = 0;
  off64_t total_write = 0;
  off64_t offset;
  struct sigaction action;

  work = (struct work_unit *) work_u;

//  FV_LOGI ("Thread started %d", work->thread_id);

  /* Clear the response. */
  memset (&work->response, 0, sizeof (struct work_response));

  /* Open the file and keep it ready. */
  fd = open_file_check (work->req.filepath);
  if (fd < 0)
  {
    FV_LOGERRNO ("Opening file failed %d", fd);
  }
  work->fd = fd;

  /* Register for the Abort signal to quit this thread. */
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  action.sa_handler = worker_thread_cancel;
  sigaction (SIGABRT, &action, NULL);

  offset = work->req.offset;

  /* Wait for all tasks to be ready to run. */
  result = sbmt_barrier_wait (&barrier_wait);
  if (result != 0)
  {
    FV_LOGERRNO ("barrier wait failed for thread %d", work->thread_id);
    goto cleanup;
  }

//  FV_LOGI ("finish waiting on barrier %d", work->thread_id);

  /* If we couldn't open the file, quit. Note, we cant put any "exit
     function" before the barrier. */
  if (fd < 0)
    goto cleanup;

  result = clock_gettime(CLOCK_MONOTONIC, &work->response.start);
  if (result != 0)
  {
    FV_LOGERRNO ("Can't get start time of day for t %d", work->thread_id);
    goto cleanup;
  }

  /* GO! Run the test. */
  switch (work->req.type)
  {
  case FILL_BUFFER:
//    FV_LOGI ("Doing Fill buffer %d", work->thread_id);
    total_write = fill_buffer_work (work);
    break;
  case SEQ_WRITE:
//    FV_LOGI ("Seq write %d", work->thread_id);
    total_write = seq_write (fd, work->req.block_size, work->req.size, offset,
                             work->req.buffer);
    break;
  case SEQ_READ:
//    FV_LOGI ("Seq read %d", work->thread_id);
    total_read = seq_read (fd, work->req.block_size, work->req.size, offset,
                           work->req.buffer);
    break;
  case RAND_WRITE:
    total_write = rand_write (fd, work->req.block_size, work->req.size,
                              work->req.file_size, &work->rand_seed,
                              work->req.buffer);
//    FV_LOGI ("Rand Write %d", work->thread_id);
    break;
  case RAND_READ:
//    FV_LOGI ("Rand read %d", work->thread_id);
    total_read = rand_read (fd, work->req.block_size, work->req.size,
                            work->req.file_size, &work->rand_seed,
                            work->req.buffer);
    break;
  case MIXED_READ_WRITE:
    mixed_read_write (fd, work->thread_id, work->req.file_size,
                      &work->rand_seed, work->req.buffer, &total_read, &total_write);
    break;
  default:
    FV_LOGE ("Wrong work type %d for %d", work->req.type, work->thread_id);
    break;
  }

  result = clock_gettime(CLOCK_MONOTONIC, &work->response.end);
  if (result != 0)
  {
    FV_LOGERRNO ("Can't get end time of day for t %d", work->thread_id);
    goto cleanup;
  }

  total_time = calc_delta (&work->response.start, &work->response.end);
  work->response.total_time = total_time;
  work->response.bytes_read = total_read;
  work->response.bytes_write = total_write;

cleanup:
  if (fd >= 0)
    close (fd);

  work->fd = -1;

  //pthread_exit (NULL);
  return 0;
}


/*
 * SET Of functions that populate the work to be done by worker threads.
 */


/* Request each thread to fill the buffer with data. */
static void fill_buffer_worksheet (const char *filename, unsigned int num_threads)
{
  unsigned int i;
  for (i = 0; i < num_threads; i++)
  {
    work_buf[i].req.type = FILL_BUFFER;
    work_buf[i].req.buffer = data_buffer[i];
    work_buf[i].req.size = SEQ_LARGE_REC_SIZE;
    work_buf[i].req.filepath = filename;
  }
}


/* Create Sequential read/write worksheet.

   @param filename   Path of the file to use.
   @num_threads      number of threads that will be run.
   @block_size       The size of each read/write call.
   @size             total number of bytes to read/write.
   @inital_offset    Where should the first thread start reading/writing.
   @work_type        Is it Read or a Write work order.

   @return   Expected final size of the file.
*/
static int seq_worksheet (const char *filename, unsigned int num_threads,
                          unsigned int block_size, off64_t size,
                          off64_t inital_offset, enum work_type work_type)
{
  unsigned int i;
  off64_t offset = inital_offset;
  off64_t file_size = num_threads * size;

  if (block_size <= 0)
  {
    FV_LOGI ("Invalid block size, selecting %d", SEQ_SMALL_REC_SIZE);
    block_size = SEQ_SMALL_REC_SIZE;
  }

  size = size / num_threads;
  if (size < (off64_t)block_size)
  {
    FV_LOGI ("Write File size requested too small %lld<%d, will increase it",
             (long long int) size, block_size);
  }
  if ((size % block_size) != 0)
  {
    long long int old_size = (long long int) size;
    size = ((size / block_size) + 1) * block_size;
    FV_LOGI ("Single thread write size %lld not a multiple of block"
             " size(%d), adjusting to %lld",
             old_size, block_size, (long long int) size);
  }

  for (i = 0; i < num_threads; i++)
  {
    work_buf[i].req.type = work_type;
    work_buf[i].req.block_size = block_size;
    work_buf[i].req.offset = offset;
    offset += size;
    work_buf[i].req.size = size;
    work_buf[i].req.file_size = file_size;
    work_buf[i].req.buffer = data_buffer[i];
    work_buf[i].req.filepath = filename;
  }

  return offset + size;
}



/* Create Random read/write worksheet.

   @param filename   Path of the file to use.
   @num_threads      number of threads that will be run.
   @block_size       The size of each read call.
   @size             total number of bytes to read.
   @file_size        total size of the file (no seeking beyond this point)
   @work_type        Is it Read or a Write work order.

   @return   Expected size of the file to read.
*/
static int rand_worksheet (const char *filename, unsigned int num_threads,
                           unsigned int block_size, off64_t size,
                           off64_t file_size, enum work_type work_type)
{
  unsigned int i;
  size = size / num_threads;

  for (i = 0; i < num_threads; i++)
  {
    work_buf[i].req.type = work_type;
    work_buf[i].req.block_size = block_size;
    work_buf[i].req.offset = 0;
    work_buf[i].req.size = size;
    work_buf[i].req.file_size = file_size;
    work_buf[i].req.buffer = data_buffer[i];
    work_buf[i].req.filepath = filename;
  }

  return size;
}

/* The mixed work sizes are set by default for 1 thread. If we have a larger
   Number of threads then we should reduce the size to make the full benchmark
   take approximately the same amount of time.

   @param num_threads Number of threads to divide the work.
*/
int mixed_adjust_work_size (unsigned int num_threads)
{
  int i, num_entries;
  unsigned int result;

  num_entries = sizeof (mixed_tasks) / sizeof (struct sbmt_mixed_order);

  for (i = 0; i < num_entries; i++)
  {
    result = mixed_tasks[i].total_size / num_threads;
    if (result < RAND_SMALL_REC_SIZE)
      result = RAND_SMALL_REC_SIZE;

    mixed_tasks[i].total_size = result;
  }
  return 0;
}

/* Create Mixed read/write worksheet.

   @param filename   Path of the file to use.
   @num_threads      number of threads that will be run.
   @file_size        total size of the file (no seeking beyond this point)

   @return   Expected size of the file to read.
*/
int mixed_worksheet (const char *filename, unsigned int num_threads,
                     off64_t file_size)
{
  unsigned int i;

  for (i = 0; i < num_threads; i++)
  {
    work_buf[i].req.type = MIXED_READ_WRITE;
    work_buf[i].req.block_size = ALIGNMENT_SIZE;
    work_buf[i].req.offset = 0;
    work_buf[i].req.size = file_size;
    work_buf[i].req.file_size = file_size;
    work_buf[i].req.buffer = data_buffer[i];
    work_buf[i].req.filepath = filename;
  }

  return 0;
}

/* Returns 1 if the left argument is larger than the right.
 * This could be replaced by timercmp, documentation said this API
 * was broken on some systems, so implemented this instead. */
static int timeval_greater (struct timespec *left, struct timespec *right)
{
  /* If second values are the same, check namoosecond value. */
  if (left->tv_sec == right->tv_sec && left->tv_nsec > right->tv_nsec)
    return 1;

  /* Second value is not the same, that will tell us who is greater. */
  if (left->tv_sec > right->tv_sec)
    return 1;

  return 0;
}

static double calc_stdev (const double *samples, unsigned int num_samples,
                           const double average)
{
  unsigned int i;
  double difference;
  double sum = 0;
  double stdev;
  if (num_samples == 1)
    return 0.0;

  for (i = 0; i < num_samples; i++)
  {
    difference = *samples - average;
    sum += (difference * difference);
    samples++;
  }
  sum = sum / num_samples;
  stdev = sqrt (sum);
  return stdev;
}

static int save_run_result (const double *samples, unsigned int num_samples,
                            struct sbmt_measurement *out)
{
  unsigned int i;
  double average = 0;
  const double *smpl = samples;

  for (i = 0; i < num_samples; i++)
  {
    average += *samples;
    samples++;
  }

  average /= num_samples;
  out->avg = average;
  out->stdev = calc_stdev (smpl, num_samples, average);
  out->num_samples = num_samples;

  return 0;
}

/* adds up the values of each threads and prints it. */
static int calc_one_run_results (unsigned int num_threads, unsigned int index)
{
  unsigned int i;
  double bytes_read = 0;
  double bytes_write = 0;
  struct timespec *start;
  struct timespec *end;
  double delta;

  start = &work_buf[0].response.start;
  end = &work_buf[0].response.end;

  for (i = 0; i < num_threads; i++)
  {
    bytes_read += work_buf[i].response.bytes_read;
    bytes_write += work_buf[i].response.bytes_write;
    if (timeval_greater (start, &work_buf[i].response.start)) {
      start = &work_buf[i].response.start;
    }
    if (timeval_greater (&work_buf[i].response.end, end)) {
      end = &work_buf[i].response.end;
    }
  }

  delta = calc_delta (start, end);
  read_samples[index] = bytes_read / (delta * 1000 * 1000);
  write_samples[index] = bytes_write / (delta * 1000 * 1000);
  FV_LOGI ("This run numbers. Read: %fMBps Write %fMBps Time %f secs",
           read_samples[index], write_samples[index], delta);

//  bytes_read /=(1024*1024);
//  bytes_write /=(1024*1024);
//  FV_LOGI ("This run numbers. Read: %fMBytes Write %fMBytes", bytes_read, bytes_write);

  return 0;
}

/* After creating the workseets, spawn all the threads and wait for them to finish
   @param num_threads Number of threads to spawn.
   @param bench_name  String to print to label this benchmark.
   @param index       At what index should the calculated results be stored.
*/
static int run_benchmark(unsigned int num_threads, const char *bench_name, unsigned int index)
{
  int result;
  unsigned int i, launched_threads = 0;

  FV_LOGI ("Started benchmark %s", bench_name);

  /* Start the benchmark! */
  for (i = 0; i < num_threads; i++)
  {
    result = pthread_create(&worker[i], NULL, worker_thread, (void *)(&work_buf[i]));
    if (result != 0)
    {
      FV_LOGERRNO ("Creating a thread %d", i);
      goto error;
    }
    launched_threads = i;
  }

  /* Wait for all threads to complete. */
  for (i = 0; i < num_threads; i++)
  {
    result = pthread_join(worker[i], NULL);
    if (result != 0)
    {
      FV_LOGERRNO ("Join thread %d", work_buf[i].thread_id);
    }
  }

  calc_one_run_results (num_threads, index);

  return 0;

error:
  /* Abort all the running threads and close their file descriptors. */
  for (i = 0; i < launched_threads; i++)
  {
    pthread_kill(worker[i], SIGABRT);
    if (work_buf[i].fd >= 0)
      close(work_buf[i].fd);
  }

  FV_LOGE ("Failed to run the %s benchmark", bench_name);

  return -1;
}

static off64_t calc_total_writes (unsigned int num_threads)
{
  unsigned int i;
  off64_t bytes_write = 0;

  for (i = 0; i < num_threads; i++)
  {
    bytes_write += work_buf[i].response.bytes_write;
  }

  return bytes_write;
}

/* Check if we have gone over the limit in time threshold.

   @param limit_sec  Number of seconds from *start the next boundary is.
                     If negative, no limit is calculated.
   @param start      The start time of the benchmark.

   @return 0 if we have more time to run, -1 if we need went over
             (start + limit_secs)
 */
static int check_time_limit (double limit_secs, struct timespec *start)
{
  int result;
  double delta;
  struct timespec end;

  /* If limit_secs is negative, let the benchmark run without stopping. */
  if (limit_secs < 0)
  {
    return 0;
  }

  result = clock_gettime(CLOCK_MONOTONIC, &end);
  if (result != 0)
  {
    FV_LOGERRNO ("Can't get start time of day for %f", limit_secs);
    return -1;
  }

  delta = calc_delta (start, &end);
  if (delta > limit_secs)
  {
    return -1;
  }

  return 0;
}


/* Grow the file by writing 4k before the last offset.

   @param filename   Path to the file to grow.
   @param file_size  Grow the file to this size.

   @return 0 on success -1 on failure.
*/
static int grow_file (const char *filename, off64_t file_size)
{
  off64_t offset, result;
  int fd;

  if (file_size < ALIGNMENT_SIZE)
    file_size = ALIGNMENT_SIZE;

  offset = file_size - ALIGNMENT_SIZE;

  fd = open_file_check(filename);
  if (fd < 0)
  {
    return -1;
  }

  result = seq_write (fd, ALIGNMENT_SIZE, ALIGNMENT_SIZE, offset, data_buffer[0]);
  if (result != ALIGNMENT_SIZE)
  {
    FV_LOGE ("Couldn't grow the file %s to %lld, ignoring",
             filename, (long long int) offset);
  }

  close(fd);
  return 0;
}

/* Run the loop to take several samples for Sequential Read IO operations.

   @param filename   Path to file to use for IO (previously created)
   @param max_samples Maximum number of samples to take (max runs)
   @param num_threads Number of threads to spawn.
   @param block_size  The size of each IO Operation
   @param total_bytes The total number of bytes to do on this IO operation
                      For example: 8MBytes and 8 threads means each thread
                      will read or write 1Mbyte.
   @param file_size   Total size of the file (don't seek beyond this)
   @param label       Friendly name to print before running the benchmark.
   @param threash_pct Threshold Percent. Cumulative Percent of
                      total_time_sec that we can spend on this benchmark.
           We use cumulative percent to allow the time of different
           benchmarks to fall to the next benchmark. If a benchmark runs
           below it threshold it gives more time for the next benchmark to
           run. If a benchmark runs slower then the following benchmark
           will have less time to run, trying to keep the overall limit.
   @param total_time_sec Total time allocated for all the benchmark.
   @param start       Time when the benchmark was started.

   @return Number of runs/samples.
*/
static int run_bench_seq_read (const char *filename, unsigned int max_samples,
                        unsigned int num_threads, unsigned int block_size,
                        off64_t total_bytes, off64_t file_size,
                        const char* label, double thresh_pct,
                        double total_time_sec, struct timespec *start)
{
  unsigned int num_samples;
  off64_t offset;
  int result;
  double limit_secs; /* Limit in seconds of this run from the start of the benchmark */

  limit_secs = total_time_sec * thresh_pct;
  offset = 0;

  /* Run the benchmark a number of times. */
  for (num_samples = 0; num_samples < max_samples; num_samples++)
  {
    seq_worksheet (filename, num_threads, block_size, total_bytes, 0,
                   SEQ_READ);

    result = run_benchmark (num_threads, label, num_samples);
    if (result != 0)
      return -1;

    offset += total_bytes;
    /* If there is not enough bytes for the next operation, seek to zero. */
    if (total_bytes > file_size - offset)
      offset = 0;

    /* Check ammount of time passed since the start. */
    if (check_time_limit (limit_secs, start) != 0)
    {
      num_samples++;
      break;
    }
  }

  return num_samples;
}


/* Run the loop to take several samples for Rand IO operations.

   @param filename   Path to file to use for IO (previously created)
   @param max_samples Maximum number of samples to take (max runs)
   @param num_threads Number of threads to spawn.
   @param block_size  The size of each IO Operation
   @param total_bytes The total number of bytes to do on this IO operation
                      For example: 8MBytes and 8 threads means each thread
                      will read or write 1Mbyte.
   @param file_size   Total size of the file (don't seek beyond this)
   @param wtype       Type of operation, RAND_READ or RAND_WRITE.
   @param label       Friendly name to print before running the benchmark.
   @param threash_pct Threshold Percent. Cumulative Percent of
                      total_time_sec that we can spend on this benchmark.
           We use cumulative percent to allow the time of different
           benchmarks to fall to the next benchmark. If a benchmark runs
           below it threshold it gives more time for the next benchmark to
           run. If a benchmark runs slower then the following benchmark
           will have less time to run, trying to keep the overall limit.
   @param total_time_sec Total time allocated for all the benchmark.
   @param start       Time when the benchmark was started.

   @return Number of runs/samples.
*/
int run_bench_loop_rand (const char *filename, unsigned int max_samples,
                        unsigned int num_threads, unsigned int block_size,
                        off64_t total_bytes, off64_t file_size,
                        enum work_type wtype, const char* label,
                        double thresh_pct, double total_time_sec,
                        struct timespec *start)
{
  unsigned int num_samples;
  int result;
  double limit_secs; /* Limit in seconds of this run from the start of the benchmark */

  if (wtype != RAND_WRITE && wtype != RAND_READ)
  {
    FV_LOGE ("Wrong work type %d", wtype);
    return -1;
  }

  limit_secs = total_time_sec * thresh_pct;

  /* Run the benchmark a number of times. */
  for (num_samples = 0; num_samples < max_samples; num_samples++)
  {
    rand_worksheet (filename, num_threads, block_size, total_bytes, file_size, wtype);

    result = run_benchmark (num_threads, label, num_samples);
    if (result != 0)
      return -1;

    /* Check ammount of time passed since the start.. */
    if (check_time_limit (limit_secs, start) != 0)
    {
      num_samples++;
      break;
    }
  }

  return num_samples;
}

/* Run the Storage Multi Threaded Benchmark.

   @param filename     Path to file to use for IO operations.
   @param num_threads  Number of threads to spawn.
   @param total_time_sec Estimated maximum time the benchmark should take.
                         The benchmark may take longer than this value.
                         If negative, there is no time limit.
   @param max_samples  Maximum number of samples to take for each benchmark.
   @param max_file_size  Maximum size of the file to create.

   @return 0 on success, -1 on error.
 */
static int
storage_mt_benchmark (const char* filename, unsigned int num_threads,
                      double total_time_sec, unsigned int max_samples)
{
  int result;
  unsigned int i;
  unsigned int block_size, num_samples;
  off64_t total_bytes, write_size, file_size;
  double percent_thresh = 0.0;
  struct timespec start_time;
  double limit_secs; /* Limit in seconds of this run from the start of the benchmark */
  off64_t max_file_size = 0;
  off64_t multiple = num_threads * SEQ_LARGE_REC_SIZE;

  if (num_threads > MAX_THREADS)
  {
    FV_LOGE ("Too many threads %d, must be <= %d", num_threads,
             MAX_THREADS);
    return -1;
  }

  if (num_threads <= 0)
  {
    FV_LOGE ("No threads, there should be at least 1 thread%c", '.');
    return -1;
  }

  if (max_samples > MAX_NUM_SAMPLES)
  {
    FV_LOGE ("Too many samples %d, must be <= %d", num_threads,
             MAX_NUM_SAMPLES);
    return -1;
  }

  if (max_samples == 0)
  {
    FV_LOGE ("There needs to be at least one sample of data %lld",
             (long long int)max_samples);
    return -1;
  }


  /* Clear the results buffer. */
  memset (&sbmt_results, 0, sizeof (struct sbmt_results));

  /* Add the basic IDs for the threads. */
  for (i = 0; i < num_threads; i++)
  {
    work_buf[i].thread_id = i;
    work_buf[i].rand_seed = i;
    work_buf[i].fd = -1;
    data_buffer[i] = NULL;
  }

  result = sbmt_barrier_init (&barrier_wait, num_threads);
  if (result != 0)
  {
    FV_LOGERRNO ("Creating the barrier failed %d", result);
    result = -1;
    goto cleanup;
  }

  /* Allocate the buffers for the benchmark. */
  for (i = 0; i < num_threads; i++)
  {
    data_buffer[i] = memalign(ALIGNMENT_SIZE, SEQ_LARGE_REC_SIZE);
    if (data_buffer[i] == NULL)
      goto cleanup;
  }

  fill_buffer_worksheet (filename, num_threads);
  result = run_benchmark (num_threads, "Fill_buffers", 0);
  if (result != 0)
    goto cleanup;

  result = clock_gettime(CLOCK_MONOTONIC, &start_time);
  if (result != 0)
  {
    FV_LOGERRNO ("Can't get start time of day for Bench %d", result);
    goto cleanup;
  }

  /* Run large sequential write test. */
  block_size = SEQ_LARGE_REC_SIZE;
  percent_thresh += SEQW_LARGE_THRESHOLD;
  limit_secs = total_time_sec * percent_thresh;

  /* Run the benchmark For sequential Writes. */
  for (num_samples = 0; num_samples < max_samples; num_samples++)
  {
    off64_t available_space = fv_available_space_bytes();
    off64_t free_space_after;
    off64_t grow_by;

    if (available_space == -1)
    {
      FV_LOGE ("Could not get the available space on the file system %lld",
               (long long int)num_samples);
      result = -1;
      goto cleanup;
    }
    else if (available_space < 64 * 1024 * 1024)
    {
      FV_LOGE ("Available space is too small %lld, the file system may be unexpectedly FULL",
               (long long int)available_space);
      result = -1;
      goto cleanup;
    }

    grow_by = SEQW_GROW_FILE_PCT(available_space);
    free_space_after = available_space - grow_by;
    /* Leave 64MB of free space just to reduce the risk of hitting some
     * software issue when the FS is completely full. */
    if (free_space_after < (64 * 1024 * 1024))
      grow_by = grow_by - ((64 * 1024 * 1024) - free_space_after);

    /* Grow the file taking up 90% of the available space. */
    max_file_size += grow_by;
    /* Round down to the nearest boundary so each thread has the same
     * amount of work. */
    max_file_size = multiple * (max_file_size / multiple);

    FV_LOGI ("Growing file to %fGB, available space is %fGB, growing by %fGB",
             (max_file_size*1.0)/(1024.0*1024.0*1024.0),
             (available_space*1.0)/(1024.0*1024.0*1024.0),
             (grow_by*1.0)/(1024.0*1024.0*1024.0));

    total_bytes = SEQ_LARGE_TASK_SIZE(max_file_size);
    grow_file (filename, total_bytes);
    seq_worksheet (filename, num_threads, block_size, total_bytes, 0,
                   SEQ_WRITE);
    result = run_benchmark (num_threads, "Seq_write_4MB", num_samples);
    if (result != 0)
      goto cleanup;

    write_size = calc_total_writes (num_threads);

    if (write_size != total_bytes)
    {
      result = -1;
      FV_LOGE ("Failed to grow the file to %lld < %lld, file system may be unexpectedly  FULL",
               (long long int) write_size, (long long int)total_bytes);
      goto cleanup;
    }

    /* Check ammount of time passed since the start. */
    if (check_time_limit (limit_secs, &start_time) != 0)
    {
      num_samples++;
      break;
    }
  }
  save_run_result (write_samples, num_samples, &sbmt_results.sw4m);
  /* Update the file size, use this file for all future benchmark.  */
  file_size = write_size;


  /* Run the benchmark For sequential Reads Large. */
  block_size = SEQ_LARGE_REC_SIZE;
  total_bytes = SEQ_LARGE_TASK_SIZE(max_file_size);
  percent_thresh += SEQR_LARGE_THRESHOLD;
  limit_secs = total_time_sec * percent_thresh;

  result = run_bench_seq_read (filename, max_samples, num_threads,
               block_size, total_bytes, file_size, "Seq_Read_4M",
               percent_thresh, total_time_sec, &start_time);
  if (result == -1)
    goto cleanup;

  num_samples = result;
  save_run_result (read_samples, num_samples, &sbmt_results.sr4m);

  /* Run the benchmark For sequential Reads Small. */
  block_size = SEQ_SMALL_REC_SIZE;
  total_bytes = SEQ_SMALL_TASK_SIZE(max_file_size);
  percent_thresh += SEQR_SMALL_THRESHOLD;
  limit_secs = total_time_sec * percent_thresh;

  result = run_bench_seq_read (filename, max_samples, num_threads,
               block_size, total_bytes, file_size, "Seq_Read_64k",
               percent_thresh, total_time_sec, &start_time);
  if (result == -1)
    goto cleanup;

  num_samples = result;
  save_run_result (read_samples, num_samples, &sbmt_results.sr64k);

  /* Run Random Read 64K */
  block_size = RAND_LARGE_REC_SIZE;
  total_bytes = RANDR_LARGE_TASK_SIZE(max_file_size);
  percent_thresh += RANDR_LARGE_THRESHOLD;
  result = run_bench_loop_rand (filename, max_samples, num_threads,
              block_size,  total_bytes, file_size, RAND_READ,
              "Rand_read_64k", percent_thresh, total_time_sec, &start_time);
  if (result == -1)
    goto cleanup;
  num_samples = result;
  save_run_result (read_samples, num_samples, &sbmt_results.rr64k);

  /* Run Random Read 4K */
  block_size = RAND_SMALL_REC_SIZE;
  total_bytes = RANDR_SMALL_TASK_SIZE(max_file_size);
  percent_thresh += RANDR_SMALL_THRESHOLD;
  result = run_bench_loop_rand (filename, max_samples, num_threads,
              block_size,  total_bytes, file_size, RAND_READ,
              "Rand_read_4k", percent_thresh, total_time_sec, &start_time);
  if (result == -1)
    goto cleanup;
  num_samples = result;
  save_run_result (read_samples, num_samples, &sbmt_results.rr4k);

  /* Run Random Write 64K */
  block_size = RAND_LARGE_REC_SIZE;
  total_bytes = RANDW_LARGE_TASK_SIZE(max_file_size);
  percent_thresh += RANDW_LARGE_THRESHOLD;
  result = run_bench_loop_rand (filename, max_samples, num_threads,
              block_size,  total_bytes, file_size, RAND_WRITE,
             "Rand_write_64k", percent_thresh, total_time_sec, &start_time);
  if (result == -1)
    goto cleanup;
  num_samples = result;
  save_run_result (write_samples, num_samples, &sbmt_results.rw64k);

  /* Run Random Write 4K */
  block_size = RAND_SMALL_REC_SIZE;
  total_bytes = RANDW_SMALL_TASK_SIZE(max_file_size);
  percent_thresh += RANDW_SMALL_THRESHOLD;
  result = run_bench_loop_rand (filename, max_samples, num_threads,
              block_size,  total_bytes, file_size, RAND_WRITE,
              "Rand_write_4k", percent_thresh, total_time_sec, &start_time);
  if (result == -1)
    goto cleanup;
  num_samples = result;
  save_run_result (write_samples, num_samples, &sbmt_results.rw4k);

  /* Last run the Mixed read/write benchmark. */
  mixed_adjust_work_size (num_threads);
  mixed_worksheet (filename, num_threads, file_size);
  limit_secs = total_time_sec;
  /* Run the benchmark For mixed. */
  for (num_samples = 0; num_samples < max_samples; num_samples++)
  {
    result = run_benchmark (num_threads, "Mixed_read_write", num_samples);
    if (result != 0)
      goto cleanup;

    /* Check ammount of time passed since the start.. */
    if (check_time_limit (limit_secs, &start_time) != 0)
    {
      num_samples++;
      break;
    }
  }
  save_run_result (write_samples, num_samples, &sbmt_results.mw);
  save_run_result (read_samples, num_samples, &sbmt_results.mr);

  if (fv_multithread_read_and_rm (filename, TOTAL_SECONDS_READ_AFTER_DISCARD) == 0)
  {
    FV_LOGE("Failed to remove file and concurrently read data %c", '.');
    result = -1;
  }

cleanup:
  for (i = 0; i < num_threads; i++)
  {
    if (data_buffer[i] != NULL)
    {
      free(data_buffer[i]);
      data_buffer[i] = NULL;
    }
  }

  if (sbmt_barrier_destroy (&barrier_wait) != 0)
  {
    FV_LOGERRNO ("Destroying the barrier failed %d", -1);
    result = -1;
  }

  /* Remove the file in case of error. */
  remove(filename);

  return result;
}

/* Take all the results and compute the individual score and overall score. */
float compute_scores (void)
{
  float overall;

  /* Sequential 4Mb write score. */
  sbmt_results.sw4m.score = sbmt_results.sw4m.avg / 160;
  /* Sequential 4Mb read score. */
  sbmt_results.sr4m.score = sbmt_results.sr4m.avg / 400;
  /* Sequential 64K read score. */
  sbmt_results.sr64k.score = sbmt_results.sr64k.avg / 250;
  /* Random 64K read score. */
  sbmt_results.rr64k.score = sbmt_results.rr64k.avg / 250;
  /* Random 4K read score. */
  sbmt_results.rr4k.score = sbmt_results.rr4k.avg / 50;
  /* Random 64K write score. */
  sbmt_results.rw64k.score = sbmt_results.rw64k.avg / 32;
  /* Random 4K write score. */
  sbmt_results.rw4k.score = sbmt_results.rw4k.avg / 8;
  /* Mixed read score. */
  sbmt_results.mr.score = sbmt_results.mr.avg / 90;
  /* Mixed write score. */
  sbmt_results.mw.score = sbmt_results.mw.avg / 60;

  overall =
    sbmt_results.sw4m.score  * 1 +
    sbmt_results.sr4m.score  * 1 +
    sbmt_results.sr64k.score * 1 +
    sbmt_results.rr64k.score * 1 +
    sbmt_results.rr4k.score  * 1 +
    sbmt_results.rw64k.score * 1 +
    sbmt_results.rw4k.score  * 1 +
    sbmt_results.mr.score    * 10 +
    sbmt_results.mw.score    * 5;

  /* Scale the score to make them based of 100. */
  sbmt_results.sw4m.score = sbmt_results.sw4m.score * 100;
  sbmt_results.sr4m.score = sbmt_results.sr4m.score * 100;
  sbmt_results.sr64k.score = sbmt_results.sr64k.score * 100;
  sbmt_results.rr64k.score = sbmt_results.rr64k.score * 100;
  sbmt_results.rr4k.score = sbmt_results.rr4k.score * 100;
  sbmt_results.rw64k.score = sbmt_results.rw64k.score * 100;
  sbmt_results.rw4k.score = sbmt_results.rw4k.score * 100;
  sbmt_results.mr.score = sbmt_results.mr.score * 100;
  sbmt_results.mw.score = sbmt_results.mw.score * 100;

  /* Scale the overall score by Euler's number and PI just for fun. */
  overall = overall * 2.7182818285 * 3.1415926536;

  return overall;
}

/* For the 4k random IO operation, change the throughput value for IOPS */
void change_mbps_for_iops (void)
{

  /* Scale throughput to get IOPS 100. */
  sbmt_results.rr4k.avg = (sbmt_results.rr4k.avg / IOPS_BLOCK_SIZE) * 1000*1000;
  sbmt_results.rw4k.avg = (sbmt_results.rw4k.avg / IOPS_BLOCK_SIZE) * 1000*1000;

  sbmt_results.rr4k.stdev = (sbmt_results.rr4k.stdev / IOPS_BLOCK_SIZE) * 1000*1000;
  sbmt_results.rw4k.stdev = (sbmt_results.rw4k.stdev / IOPS_BLOCK_SIZE) * 1000*1000;

  return;
}



int storage_bench_mt_main (void)
{
  int ret;
  const char *filepath = fv_workfile();
  double bench_time = -1; /* Negative means Take as long as needed. */
  unsigned int num_threads = MAX_THREADS;
  unsigned int num_samples = MAX_NUM_SAMPLES;
  float overall_score = 0;
  off64_t available_space = fv_available_space_bytes();
  if (available_space < MINIMUM_AVAILABLE_SPACE_REQURIED)
  {
    FV_LOGE("Available space is less than required %lld < %lld",
            (long long int) available_space,
            (long long int) MINIMUM_AVAILABLE_SPACE_REQURIED);
    return -1;
  }

  /* Remove the file in case that it already exist. */
  remove(filepath);
  ret = storage_mt_benchmark (filepath, num_threads, bench_time,
                              num_samples);

  overall_score = compute_scores();
  /* The tests stores MBps for all operations, change the 4K access to IOPS
   * to use the industry standard. */
  change_mbps_for_iops ();
  printf("Print summary of results %d\n", ret);

  /* Print the header */
  printf ("out,res,Operation,                      Average,    Stdev,    Score, Num_Samples\n");
  printf ("out,%3d,Seq Write 4MByte [MBps],       %8.3f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.sw4m.avg, sbmt_results.sw4m.stdev,
          sbmt_results.sw4m.score, sbmt_results.sw4m.num_samples);
  printf ("out,%3d,Seq Read 4MByte [MBps],        %8.3f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.sr4m.avg, sbmt_results.sr4m.stdev,
          sbmt_results.sr4m.score, sbmt_results.sr4m.num_samples);
  printf ("out,%3d,Seq Read 64KByte [MBps],       %8.3f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.sr64k.avg, sbmt_results.sr64k.stdev,
          sbmt_results.sr64k.score, sbmt_results.sr64k.num_samples);
  printf ("out,%3d,Rnd Read 64KByte [MBps],       %8.3f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.rr64k.avg, sbmt_results.rr64k.stdev,
          sbmt_results.rr64k.score, sbmt_results.rr64k.num_samples);
  printf ("out,%3d,Rnd Read 4KByte [IOPS],     %11.1f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.rr4k.avg, sbmt_results.rr4k.stdev,
          sbmt_results.rr4k.score, sbmt_results.rr4k.num_samples);
  printf ("out,%3d,Rnd Write 64KByte [MBps],      %8.3f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.rw64k.avg, sbmt_results.rw64k.stdev,
          sbmt_results.rw64k.score, sbmt_results.rw64k.num_samples);
  printf ("out,%3d,Rnd Write 4KByte [IOPS],    %11.1f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.rw4k.avg, sbmt_results.rw4k.stdev,
          sbmt_results.rw4k.score, sbmt_results.rw4k.num_samples);
  printf ("out,%3d,Mixed block size read [MBps],  %8.3f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.mr.avg, sbmt_results.mr.stdev,
          sbmt_results.mr.score, sbmt_results.mr.num_samples);
  printf ("out,%3d,Mixed block size write [MBps], %8.3f, %8.3f, %8.3f, %2d\n",
          ret, sbmt_results.mw.avg, sbmt_results.mw.stdev,
          sbmt_results.mw.score, sbmt_results.mw.num_samples);
  printf ("out,%3d,Overall Score,                 %8.3f, %8.3f, %8.3f, %2d\n",
          ret, 0.0, 0.0, overall_score, 0);

  return ret;
}


#define TAMIO_NUM_RESULTS   9

struct tamio_data
{
  struct fv_testcase_data tdata;
  /* Any private data may follow. */
  struct fv_test_result results[TAMIO_NUM_RESULTS];
};

struct tamio_data tamio_data_inst;


void tamio_run (struct fv_testcase_data *tdata)
{
  int i;
  int res;
  struct tamio_data *data = (struct tamio_data *) tdata;
  struct fv_test_result *results = data->results;
  char pass;

  for(i = 0; i < TAMIO_NUM_RESULTS; i++)
    results[i].test_ran = 1;

  res = storage_bench_mt_main ();

  pass = (res == 0) ? 1 : 0;
  for(i = 0; i < TAMIO_NUM_RESULTS; i++)
    results[i].pass = pass;

  results[0].value = sbmt_results.sw4m.avg;
  results[0].stdev = sbmt_results.sw4m.stdev;
  results[0].num_samples = sbmt_results.sw4m.num_samples;

  results[1].value = sbmt_results.sr4m.avg;
  results[1].stdev = sbmt_results.sr4m.stdev;
  results[1].num_samples = sbmt_results.sr4m.num_samples;

  results[2].value = sbmt_results.sr64k.avg;
  results[2].stdev = sbmt_results.sr64k.stdev;
  results[2].num_samples = sbmt_results.sr64k.num_samples;

  results[3].value = sbmt_results.rr64k.avg;
  results[3].stdev = sbmt_results.rr64k.stdev;
  results[3].num_samples = sbmt_results.rr64k.num_samples;

  results[4].value = sbmt_results.rr4k.avg;
  results[4].stdev = sbmt_results.rr4k.stdev;
  results[4].num_samples = sbmt_results.rr4k.num_samples;

  results[5].value = sbmt_results.rw64k.avg;
  results[5].stdev = sbmt_results.rw64k.stdev;
  results[5].num_samples = sbmt_results.rw64k.num_samples;

  results[6].value = sbmt_results.rw4k.avg;
  results[6].stdev = sbmt_results.rw4k.stdev;
  results[6].num_samples = sbmt_results.rw4k.num_samples;

  results[7].value = sbmt_results.mr.avg;
  results[7].stdev = sbmt_results.mr.stdev;
  results[7].num_samples = sbmt_results.mr.num_samples;

  results[8].value = sbmt_results.mw.avg;
  results[8].stdev = sbmt_results.mw.stdev;
  results[8].num_samples = sbmt_results.mw.num_samples;

  for(i = 0; i < TAMIO_NUM_RESULTS; i++)
    if (results[i].value < results[i].min)
      results[i].pass = 0;

}

struct fv_test_result *tamio_get_results(struct fv_testcase_data *tdata, int *count)
{
  struct tamio_data *data = (struct tamio_data *) tdata;
  struct fv_test_result *results = data->results;

  *count = TAMIO_NUM_RESULTS;

  return results;
}

void tamio_destroy(struct fv_testcase_data *data)
{
  /* nothing allocated at init, noting to free. */
  (void) data;
}

struct fv_testcase_data * tamio_init(void)
{
  int i;
  struct tamio_data *data;
  struct fv_test_result *results;

  data = &tamio_data_inst;
  results = data->results;
  data->tdata.run = tamio_run;
  data->tdata.get_results = tamio_get_results;
  data->tdata.destroy = tamio_destroy;

  for(i = 0; i < TAMIO_NUM_RESULTS; i++)
  {
    results[i].version = "1.2";
    results[i].description = "Threaded and Mixed IO test";
    results[i].id = TEST_ID_TAMIO;
    results[i].result_id = i + 1;
    results[i].units = "MBps";
    results[i].test_ran = 0;
    results[i].min = 0;
    results[i].max = FLT_MAX;
    results[i].value = -1;
    results[i].stdev = 0;
    results[i].num_samples = 0;
    results[i].pass = 0;
    results[i].duration_sec = 0;
  }


  results[0].description = "Sequential Write 4MByte";
  results[0].min = 3.0;
  results[1].description = "Sequential Read 4MByte";
  results[1].min = 4.0;
  results[2].description = "Sequential Read 64KByte";
  results[2].min = 1.0;
  results[3].description = "Random Read 64KByte";
  results[3].min = 0.5;
  results[4].description = "Random Read 4KByte";
  results[4].units = "IOPS";
  results[4].min = 50;
  results[5].description = "Random Write 64KByte";
  results[5].min = 0.25;
  results[6].description = "Random Write 4KByte";
  results[6].units = "IOPS";
  results[6].min = 50;
  results[7].description = "Mixed block size read";
  results[7].min = 1.0;
  results[8].description = "Mixed block size write";
  results[8].min = 0.5;

  return &data->tdata;
}

