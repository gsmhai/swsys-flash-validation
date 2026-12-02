/*
 * Copyright (c) 2019-2020 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
 *
 * Support test case that will create a thread to read/write data to every
 * partition from the boot device. This test case can be useful to create
 * traffic to all LUNs for RPMB multi lun concurrency and IO after discard.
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
2019-10-29   wek   Create

===========================================================================*/


/* Open every file/partition in /dev/block/bootdevice/by-num/, read 1MB, write
 a random number of blocks of data read, read that data back and make sure it matches original. */


#include "fv_barrier.h"
#include "fv_comdef.h"
#include "fv_frame.h"
#include "fv_log.h"
#include "io_sum.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>

#define MAX_DISKS_SUPPROTED  16
#define THREADS_NUM_PER_DISK  3
#define MAX_THREADS_SUPPROTED THREADS_NUM_PER_DISK*MAX_DISKS_SUPPROTED



enum fv_multithread_rw_op
{
  READ_LOOP,
  MULTITHREAD_OP_MAX,
};

/* Response on how much time it took to complete this request and
 * the throughput on for that. */
struct rw_work_results
{
  struct timespec start;
  struct timespec end;
  off64_t bytes_read;
  off64_t bytes_write;
  double total_time;
};

/* Structure for the worker thread, instructions on what to do and
 * return value. */
struct rw_work_unit
{
  int thread_id; /* Thread ID, for debugging. */
  uint64_t rand_seed; /* Last random seed. Individual seeds per threads to
                         avoid collisions and make it run fast.*/
  int fd; /* File descriptor, on abort needs to be closed. */
  char disk_path[DISK_PATH_LENGTH];
  enum fv_multithread_rw_op op;
  struct fv_barrier_d *barrier;
  struct rw_work_results response;
};

/* Declare statically to simplify the implementation. Can be
 * dynamically allocated if needed. */
struct fv_barrier_d sync_barrier;
struct rw_work_unit rw_work_buf[MAX_THREADS_SUPPROTED];
static pthread_t rw_worker[MAX_THREADS_SUPPROTED];
uint64 total_bytes_written = 0;
uint64 total_bytes_read = 0;

pthread_mutex_t stop_all_threads_mutex;
unsigned int stop_all_threads = 0;

static uint64 add_total_bytes_written(uint64 written)
{
  int result;
  uint64 val;

  result = pthread_mutex_lock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the stop all thread mutex failed %d", result);
    return -1;
  }

  total_bytes_written += written;
  val = total_bytes_written;

  result = pthread_mutex_unlock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the stop all thread mutex failed %d", result);
    return -1;
  }
  return val;
}

static uint64 add_total_bytes_read(uint64 read)
{
  int result;
  uint64 val;

  result = pthread_mutex_lock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the stop all thread mutex failed %d", result);
    return -1;
  }

  total_bytes_read += read;
  val = total_bytes_read;

  result = pthread_mutex_unlock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the stop all thread mutex failed %d", result);
    return -1;
  }
  return val;
}



unsigned int stop_all_threads_get_state(void)
{
  int result;
  unsigned int stop;

  result = pthread_mutex_lock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the stop all thread mutex failed %d", result);
    return -1;
  }

  stop = stop_all_threads;

  result = pthread_mutex_unlock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the stop all thread mutex failed %d", result);
    return -1;
  }
  return stop;
}

int stop_all_threads_set_state(unsigned int stop)
{
  int result;

  result = pthread_mutex_lock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking set stop all thread mutex failed %d", result);
    return -1;
  }

  stop_all_threads = stop;

  result = pthread_mutex_unlock (&stop_all_threads_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking set stop all thread mutex failed %d", result);
    return -1;
  }
  return stop;
}

off64_t read_loop(int fd, char *buffer, size_t buf_size)
{
  off64_t read_bytes = 0;
  off64_t result;
  int stop = 0;

  do
  {
    result = lseek64 (fd, 0, SEEK_SET);
    if (result < 0)
    {
      FV_LOGERRNO("seek on read loop failed %lld", (long long int)result);
      goto error;
    }
    result  = storage_read (fd, buffer, buf_size);
    if (result < 0)
    {
      FV_LOGERRNO("Read on read loop failed %lld %d %p %llu", (long long int)result,
                  fd, buffer, (long long unsigned int) buf_size);
      goto error;
    }
    add_total_bytes_read(result);
    read_bytes += result;
    stop = stop_all_threads_get_state();
    if (stop < 0)
    {
      FV_LOGERRNO("Failed to get stop state %d", stop);
      goto error;
    }
  } while (stop == 0);

  return read_bytes;
error:
  return -1;
}

/* Handles when a thread is killed before its is done. */
static void rw_worker_thread_cancel (int sig)
{
  FV_LOGE ("Signal %d to thread received, killing", sig);

  pthread_exit (NULL);
}

#define WORK_BUFFER_SIZE (4 * 1024 * 1024)

/* Read/Write thread. Will open a partition and do IO */
static void *rw_worker_thread(void *work_u)
{
  struct rw_work_unit *work;
  int result;
  int fd = -1;
  off64_t total_read = 0;
  off64_t total_write = 0;
  char path[DISK_PATH_LENGTH];
  struct sigaction action;
  char *buffer;
  work = (struct rw_work_unit *) work_u;

  FV_LOGD("INIT thread %d", work->thread_id);

  /* Clear the response. */
  memset (&work->response, 0, sizeof (struct rw_work_results));

  result = snprintf(path, sizeof(path), "%s",
                           work->disk_path);
  if (result >= (int)sizeof(path))
  {
    FV_LOGE("Path variable too short for thread %d", work->thread_id);
    fd = -1;
  }
  else
  {
    /* Open the file and keep it ready. */
    FV_LOGD("Thread %d open %s", work->thread_id, path);
    fd = open(path, (O_DIRECT | O_RDWR), 0666);
    if (fd < 0)
    {
      FV_LOGERRNO ("Opening file failed for thread %d", work->thread_id);
    }
  }

  work->fd = fd;

  /* Register for the Abort signal to quit this thread. */
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  action.sa_handler = rw_worker_thread_cancel;
  sigaction (SIGABRT, &action, NULL);

  buffer = memalign(ALIGNMENT_SIZE, WORK_BUFFER_SIZE);

  FV_LOGD("Waiting thread %d", work->thread_id);
  /* Wait for all tasks to be ready to run. */
  result = fv_barrier_wait (work->barrier);
  if (result != 0)
  {
    FV_LOGE("failed barrier wait for thread %d", work->thread_id);
    goto cleanup;
  }

  FV_LOGD("STARTED thread %d", work->thread_id);

  result = clock_gettime(CLOCK_MONOTONIC, &work->response.start);
  if (result != 0)
  {
    FV_LOGERRNO ("Can't get start time of day for thread %d", work->thread_id);
    goto cleanup;
  }

  if (fd < 0 || buffer == NULL)
    goto cleanup;

  total_read = read_loop(fd, buffer, WORK_BUFFER_SIZE);
  FV_LOGD("TOTAL reads for thread %d %lld", work->thread_id, (long long int)total_read);
  if (total_read <= 0)
  {
    FV_LOGE("Failed to read data from %s in thread %d", path, work->thread_id);
  }


cleanup:
  if (fd >= 0)
    close (fd);
  work->fd = -1;

  if (buffer != NULL)
    free(buffer);

  result = clock_gettime(CLOCK_MONOTONIC, &work->response.end);
  if (result != 0)
  {
    FV_LOGERRNO ("Can't get end time of day for thread %d", work->thread_id);
  }

  work->response.bytes_read = total_read;
  work->response.bytes_write = total_write;

  return 0;
}


static int spawn_threads(unsigned int num_threads)
{
  int result;
  unsigned int i, launched_threads = 0;

  /* Start the benchmark! */
  for (i = 0; i < num_threads; i++)
  {
    result = pthread_create(&rw_worker[i], NULL, rw_worker_thread, (void *)(&rw_work_buf[i]));
    if (result != 0)
    {
      FV_LOGERRNO ("Creating thread %d failed", rw_work_buf[i].thread_id);
      goto error;
    }
    launched_threads = i;
  }

  return 0;

error:
  /* Abort all the running threads and close their file descriptors. */
  for (i = 0; i < launched_threads; i++)
  {
    pthread_kill(rw_worker[i], SIGABRT);
    if (rw_work_buf[i].fd >= 0)
      close(rw_work_buf[i].fd);
  }

  FV_LOGE ("Failed spawn threads %d<%d", launched_threads, num_threads);

  return -1;
}

int fv_multithread_rw_init(enum fv_multithread_rw_op op)
{
  int result = 0;
  unsigned int i, num_disks = 0, num_threads = 0, p;
  struct dirent *entry;
  DIR *diriter;
  struct rw_work_unit *rw_work_ptr = &rw_work_buf[0];
  const char *sys_block_path = NULL;
  char disk_path[DISK_PATH_LENGTH];

  memset (disk_path, 0, sizeof(disk_path));
  memset(&sync_barrier, 0, sizeof(sync_barrier));

  sys_block_path = SYS_BLOCK_PATH;

  diriter = opendir(sys_block_path);
  if (diriter == NULL)
  {
       FV_LOGERRNO ("Failed to open Disk %d", result);
       goto error;
  }

  entry = readdir(diriter);
  
  total_bytes_written = 0;
  total_bytes_read = 0;
  while (entry != NULL)
  { 
    /*find the disks from /sys/block/ path*/
    if (strstr(entry->d_name, "sd") != NULL || strstr(entry->d_name, "mmcblk") != NULL)
    {
      int res;

      res = snprintf(disk_path, sizeof(disk_path), "%s%s",
                 DEV_DISK_PATH, entry->d_name);

      if (res < 0)
      {
        FV_LOGW("Error generating path for %s", entry->d_name);
      }

      FV_LOGI("disk: %s,disk path: %s",entry->d_name, disk_path);

      /* /dev/block/sdf correspond to partitions in LUN5. LUN5 is set as a
         high priority LUN on provisioning and section 13.4.3 of UFS Spec
         says that reading from high priority LUNs can starve IO from
         other LUNs. Skip LUN5 to avoid starvation. */
      if (res > 0 && strstr(disk_path, "sdf") == NULL)
      {
        if (num_disks > MAX_DISKS_SUPPROTED)
        {
            FV_LOGE("Too many disks in %s %d>%d",
                    disk_path, num_disks, MAX_DISKS_SUPPROTED);
            result = -1;
            break;
        }

        /*Runs three threads to read each DISK*/
        for(i = 0; i < THREADS_NUM_PER_DISK; i++)
        {
          strncpy (rw_work_ptr->disk_path, disk_path, sizeof(rw_work_ptr->disk_path));
          rw_work_ptr->thread_id = num_threads;
          rw_work_ptr->rand_seed = num_threads;
          rw_work_ptr->barrier = &sync_barrier;
          rw_work_ptr->op = op;
          rw_work_ptr++;
          num_threads++;

        }
        num_disks++;
      }
      else
      {
        FV_LOGI("Will skip %s for read test", disk_path);
      }
    }

    entry = readdir(diriter);
  }
  closedir (diriter);

  if (result != 0)
    goto error;

  result = fv_barrier_init(&sync_barrier, num_threads + 1);
  if (result != 0)
  {
    FV_LOGE("Failed to create barrier %d", result);
    goto error;
  }

  if (num_disks < 1)
  {
    FV_LOGE("Too few disks in %s %d",
            disk_path, num_disks);
    result = -1;
    goto error;
  }

  FV_LOGI("Disk number is %d,thread number is %d",num_disks, num_threads);
  
  p = num_threads;
  /* Finish zeroing out any unused members. */
  for (; p < MAX_THREADS_SUPPROTED; p++)
  {
    rw_work_ptr->thread_id = -1;
    rw_work_ptr->rand_seed = num_threads;
    rw_work_ptr->barrier = &sync_barrier;
    rw_work_ptr++;

  }
  result = pthread_mutex_init(&stop_all_threads_mutex, NULL);
  if (result != 0)
  {
    FV_LOGERRNO ("Creating stop all threads mutex failed %d", result);
    goto error;
  }
  result = stop_all_threads_set_state(0);
  if (result != 0)
  {
    FV_LOGERRNO ("Failed to set stop all threads state %d", result);
    goto error;
  }
  spawn_threads(num_threads);
  return result;

error:
  fv_barrier_destroy(&sync_barrier);
  return result;

}

int fv_multithread_rw_start()
{
  return fv_barrier_wait(&sync_barrier);
}

int fv_multithread_rw_stop()
{
  int i, result;
  struct rw_work_unit *rw_work_ptr = &rw_work_buf[0];
  off64_t total_read = 0;
  off64_t total_write = 0;
  result = 0;

  stop_all_threads_set_state(1);

  /* Wait for all threads to complete. */
  for (i = 0; i < MAX_THREADS_SUPPROTED; i++)
  {
    if (rw_work_ptr->thread_id != -1)
    {
      result = pthread_join(rw_worker[i], NULL);
      if (result != 0)
      {
        FV_LOGERRNO ("Join thread %d failed", rw_work_ptr->thread_id);
        result = -1;
      }
      else
      {
        off64_t read, write;

        read = rw_work_ptr->response.bytes_read;
        if (read > 0)
          total_read += read;

        write = rw_work_ptr->response.bytes_write;
        if (write > 0)
          total_write += write;

        if (read < 0 || write < 0)
        {
          FV_LOGE("Thread %d reported error in read %lld write %lld", i,
                  (long long int)read, (long long int)write);
          result = -1;
        }
      }
     }
    rw_work_ptr++;
  }

  total_bytes_read = total_read;
  total_bytes_written = total_write;

  return result;
}

uint64 fv_multithread_rw_get_bytes_read()
{
  return add_total_bytes_read (0);
}

uint64 fv_multithread_rw_get_bytes_written()
{
  return add_total_bytes_written (0);
}

int fv_multithread_rw_deinit()
{
  int result;
  result = fv_barrier_destroy (&sync_barrier);
  if (pthread_mutex_destroy (&stop_all_threads_mutex) != 0)
  {
    FV_LOGERRNO("Failed to destroy the stop all threads mutex%c", '.');
    result = -1;
  }

  return result;
}



#define READ_LOOP_SLEEP_SECONDS   2


uint64 fv_multithread_read_and_rm (const char *remove_file, uint32 test_time)
{
  struct timespec abs_start, start, end;
  double delta;
  size_t sleep_for;
  uint64 bytes_read = 0;
  int count;
  int result;

  /* Round up to the next boundary. */
  test_time = (test_time + 1) / READ_LOOP_SLEEP_SECONDS;
  test_time *= READ_LOOP_SLEEP_SECONDS;

  result = fv_multithread_rw_init(READ_LOOP);
  if (result != 0)
  {
    FV_LOGE("Failed to start read loop test %d", result);
    return 0;
  }

  FV_LOGI("Start read loop%c", '.');
  result = fv_multithread_rw_start();
  if (result != 0)
    goto cleanup;

  clock_gettime(CLOCK_MONOTONIC, &abs_start);
  start.tv_sec = abs_start.tv_sec;
  start.tv_nsec = abs_start.tv_nsec;

  /* Remove the file while other threads doing high throughput reads. */
  remove(remove_file);

  bytes_read = 0;
  sleep_for = READ_LOOP_SLEEP_SECONDS * 1000000;
  count = 0;
  do
  {
    uint64 read_so_far;
    double interval;
    usleep(sleep_for);
    clock_gettime(CLOCK_MONOTONIC, &end);
    delta = calc_delta_sec(&abs_start, &end);
    interval = calc_delta_sec(&start, &end);
    read_so_far = fv_multithread_rw_get_bytes_read();

    FV_LOGI("%8.2f %4d Read Progress %5.1f%% Read Throughput %8.2fMiBps", delta, count,
            (delta * 100) / test_time,
            (double)(read_so_far - bytes_read) / ((double)interval * 1024 * 1024));

    if (delta < READ_LOOP_SLEEP_SECONDS)
      sleep_for = delta * 1000000;

    if (bytes_read >= read_so_far)
    {
      FV_LOGE ("Didn't read any data in the last cycle %lld >= %lld",
               (long long int) bytes_read, (long long int) read_so_far);
      bytes_read = 0;
      break;
    }
    bytes_read = read_so_far;
    start.tv_sec = end.tv_sec;
    start.tv_nsec = end.tv_nsec;
    count++;
  }while (delta < test_time);

  result = fv_multithread_rw_stop();
  if (result != 0)
  {
    FV_LOGE ("Threads failed to read disk %d", result);
    result = -1;
  }

  FV_LOGI("Done read loop%c", '.');

  bytes_read = fv_multithread_rw_get_bytes_read();

cleanup:
  result = fv_multithread_rw_deinit();
  if (bytes_read <= 0)
  {
    FV_LOGE ("Didn't read any data from disk %lld", (long long int)bytes_read);
    result = -1;
  }

  if (result < 0)
    return 0;

  return bytes_read;
}
