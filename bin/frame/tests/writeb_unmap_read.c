/*
 * copyright (c) 2019-2021 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
 *
 * Get the highest and slowest write speed while filling the device.
 * After the device is filled, delete the file (to cause unmap) and read
 * from every partition. Some parts showed that unmap timed out on discard
 * test only when the benchmark test was run before it.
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
2021-07-24   wek   Adjust the flush timeout for small WB buffer sizes.
2020-10-07   wek   Keep track of the number of reads/writes going to storage
2020-10-06   wek   Get write booster size to check if write booster is enabled.
2019-10-29   wek   Create

===========================================================================*/

#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <malloc.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "fv_barrier.h"
#include "fv_tests.h"
#include "fv_multithread_rw.h"
#include "fv_frame.h"
#include "fv_log.h"
#include "io_sum.h"

#define WRITE_UNMAP_READ_NUM_RESULTS 7
#define WRITE_BOOSTER_DEFAULT_AVAIL_BUF_MB  (((128) + 1) * 1024) /* +1 to make it odd to differentiate with value from UFS device */
#define MAX_SECONDS_WAIT_SLC_FLUSH_1GB  100 /* Max time device should take to flush 1GB from write booster */
#define WAIT_SLC_FLUSH_TRUCATE_DIV  (2) /* Ratio of time waiting for flush before truncate.s */
#define MIN_SECONDS_WITH_WB0        4
#define IDLE_READ_SIZE 4096
#define WRITE_CHUNK_SIZE  (4 * 1024 * 1024)
#define MAX_WRITE_THREADS  8
#define MAX_WRITES_AVAIL_SPACE_MULT   (1.0) /* Write at most 1.0 times the inital available space. */
#define EMA_WEIGHT   (0.5)
#define TOTAL_SECONDS_READ_AFTER_DISCARD 180 /* default 180 */
#define WRITE_BOOSTER_CYCLES 100 /* default 100 */
#define LOG_PERCENT_DROP (70.0/100.0)  /* On the output results log the time and bytes for throughput to drop by this percentage */
#define TOTAL_PARALLEL_WRITES (MAX_WRITE_THREADS * WRITE_CHUNK_SIZE)
#define MIN_AVAILABLE_SPACE   ((128 * 1024 * 1024) + TOTAL_PARALLEL_WRITES)
#define MAX_SEC_WITH_NO_WRITES  (5)
#define MIN_WRITE_BOOSTER_BUFFER_SIZE_MB  (64) /* Value chosen because a small of a buffer would cause incorrect time in seconds calculations.  */
#define WB_ENABLE_LIST_COUNT  5
#define WB_FLUSH_H8_LIST_COUNT  5
#define TEMPERATURE_LIST_COUNT  4
#define POWER_MODE_LIST_COUNT  5
#define SCALE_CUR_FREQ_LIST_COUNT  1
#define EOL_INFO_LIST_COUNT  5
#define LIFE_TIME_A_LIST_COUNT  5
#define LIFE_TIME_B_LIST_COUNT  5
#define CLK_GATE_ENABLE_LIST_COUNT  5
#define CLK_SCALE_ENABLE_LIST_COUNT  5
#define ENABLE_WB_FLUSH_LIST_COUNT  5
#define WB_FLUSH_ENABLE_FLAG_LIST_COUNT 5
#define AUTO_HIBERN8_LIST_COUNT  5
#define MAX_WB_LIFE_TIME_USED  0xA

enum {
	IDLE = 0x00,
	FLUSH_IN_PROGRESS,
	FLUSH_STOPPED_PREMATURELY,
	FLUSH_COMPLETED,
	FLUSH_GENERIC_FAILURE
};

static char* wb_status_name[] = {
	"Idle",
	"Flush in Progress",
	"Flush Stopped Prematurely",
	"Flush Completed",
	"Flush generic failure"
};

struct write_unmap_read_data
{
  struct fv_testcase_data tdata;
  /* Any private data may follow. */
  struct fv_test_result results[WRITE_UNMAP_READ_NUM_RESULTS];
};

struct write_unmap_read_data write_unmap_read_data_inst;

struct thread_wur_data
{
  const char *buffer;
  off64_t write_size;
  const char *path;
  struct fv_barrier_d barrier;
  pthread_mutex_t self_mutex; /* Mutex to protect this data in this structure below this line */
  off64_t offset;
  off64_t max_offset;
  off64_t written_bytes;
  int stop;
  int error;
};

char ah8_time[64] = {0};

const char *wb_enable_list[WB_ENABLE_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/flags/wb_enable",
  "/sys/devices/platform/soc/4804000.ufshc/flags/wb_enable",
  "/sys/bus/platform/devices/ufshcd0/flags/wb_enable",
  "/sys/bus/platform/devices/1d84000.ufs/flags/wb_enable",
  "/sys/bus/platform/devices/1d44000.ufshc/flags/wb_enable"
};

const char *wb_flush_en_flag_list[WB_FLUSH_ENABLE_FLAG_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/flags/wb_flush_en",
  "/sys/devices/platform/soc/4804000.ufshc/flags/wb_flush_en",
  "/sys/bus/platform/devices/ufshcd0/flags/wb_flush_en",
  "/sys/bus/platform/devices/1d84000.ufs/flags/wb_flush_en",
  "/sys/bus/platform/devices/1d44000.ufshc/flags/wb_flush_en"
};

const char *wb_flush_during_h8_list[WB_FLUSH_H8_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/flags/wb_flush_during_h8",
  "/sys/devices/platform/soc/4804000.ufshc/flags/wb_flush_during_h8",
  "/sys/bus/platform/devices/ufshcd0/flags/wb_flush_during_h8",
  "/sys/bus/platform/devices/1d84000.ufs/flags/wb_flush_during_h8",
  "/sys/bus/platform/devices/1d44000.ufshc/flags/wb_flush_during_h8"
};

const char *temperature_list[TEMPERATURE_LIST_COUNT] = {
  "\"xo_therm\"",
  "\"xo-therm-adc\"",
  "\"xo-therm\"",
  "\"sys-therm-6\""
};

const char *power_mode_list[POWER_MODE_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/qcom/power_mode",
  "/sys/devices/platform/soc/4804000.ufshc/qcom/power_mode",
  "/sys/bus/platform/devices/ufshcd0/qcom/power_mode",
  "/sys/bus/platform/devices/1d84000.ufs/power_info/*",
  "/sys/bus/platform/devices/1d44000.ufshc/power_info/*"
};

const char *scaling_cur_freq_list[SCALE_CUR_FREQ_LIST_COUNT] = {
  "/sys/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq"
};

const char *eol_info_list[EOL_INFO_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/health_descriptor/eol_info",
  "/sys/devices/platform/soc/4804000.ufshc/health_descriptor/eol_info",
  "/sys/bus/platform/devices/ufshcd0/health_descriptor/eol_info",
  "/sys/bus/platform/devices/1d84000.ufs/health_descriptor/eol_info",
  "/sys/bus/platform/devices/1d44000.ufshc/health_descriptor/eol_info"
};

const char *life_time_a_list[LIFE_TIME_A_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/health_descriptor/life_time_estimation_a",
  "/sys/devices/platform/soc/4804000.ufshc/health_descriptor/life_time_estimation_a",
  "/sys/bus/platform/devices/ufshcd0/health_descriptor/life_time_estimation_a",
  "/sys/bus/platform/devices/1d84000.ufs/health_descriptor/life_time_estimation_a",
  "/sys/bus/platform/devices/1d44000.ufshc/health_descriptor/life_time_estimation_a"
};

const char *life_time_b_list[LIFE_TIME_B_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/health_descriptor/life_time_estimation_b",
  "/sys/devices/platform/soc/4804000.ufshc/health_descriptor/life_time_estimation_b",
  "/sys/bus/platform/devices/ufshcd0/health_descriptor/life_time_estimation_b",
  "/sys/bus/platform/devices/1d84000.ufs/health_descriptor/life_time_estimation_b",
  "/sys/bus/platform/devices/1d44000.ufshc/health_descriptor/life_time_estimation_b"
};

const char *clk_gate_enable_list[CLK_GATE_ENABLE_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/clkgate_enable",
  "/sys/devices/platform/soc/4804000.ufshc/clkgate_enable",
  "/sys/bus/platform/devices/ufshcd0/clkgate_enable",
  "/sys/bus/platform/devices/1d84000.ufs/clkgate_enable",
  "/sys/bus/platform/devices/1d44000.ufshc/clkgate_enable"
};

const char *clk_scale_enable_list[CLK_SCALE_ENABLE_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/clkscale_enable",
  "/sys/devices/platform/soc/4804000.ufshc/clkscale_enable",
  "/sys/bus/platform/devices/ufshcd0/clkscale_enable",
  "/sys/bus/platform/devices/1d84000.ufs/clkscale_enable",
  "/sys/bus/platform/devices/1d44000.ufshc/clkscale_enable"
};

const char *enable_wb_buf_flush_list[ENABLE_WB_FLUSH_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/enable_wb_buf_flush",
  "/sys/devices/platform/soc/4804000.ufshc/enable_wb_buf_flush",
  "/sys/bus/platform/devices/ufshcd0/enable_wb_buf_flush",
  "/sys/bus/platform/devices/1d84000.ufs/enable_wb_buf_flush",
  "/sys/bus/platform/devices/1d44000.ufshc/enable_wb_buf_flush"
};

const char *auto_hibern8_list[AUTO_HIBERN8_LIST_COUNT] = {
  "/sys/devices/platform/soc/1d84000.ufshc/auto_hibern8",
  "/sys/devices/platform/soc/4804000.ufshc/auto_hibern8",
  "/sys/bus/platform/devices/ufshcd0/auto_hibern8",
  "/sys/bus/platform/devices/1d84000.ufs/auto_hibern8",
  "/sys/bus/platform/devices/1d44000.ufshc/auto_hibern8"
};

int save_auto_hibern8_time(void)
{
  char buffer[64] = {0};
  int result;
  static int index = -1;

  index = find_first_valid_entry(auto_hibern8_list, AUTO_HIBERN8_LIST_COUNT);
  if (index == -1)
  {
    FV_LOGE("Failed to find valid auto hibernate8 file %d", index);
    return -1;
  }

  result = read_file(auto_hibern8_list[index], buffer, sizeof(buffer));
  if (result < 0)
  {
    FV_LOGE("Failed to read auto hibernate8 file %d", result);
    return -1;
  }

  FV_LOGD("auto hibernate8 time: %s ms", buffer);

  strncpy(ah8_time, buffer, sizeof(buffer));

  return 0;
}

int write_booster_flush_ctrl(bool enable)
{
  int result;
  int err = 0;
  int index = -1;
  char buff[64] = {0};

  /* Enable or disable clock gating. */
  index = find_first_valid_entry(clk_gate_enable_list, CLK_GATE_ENABLE_LIST_COUNT);
  if (index == -1)
  {
    FV_LOGE("Failed to find valid clock gate enable file %d", index);
    err = -1;
  }
  else
  {
    result = write_file_and_verify(clk_gate_enable_list[index], (enable == true) ? "1" : "0", 2);
    if (result < 0)
    {
      FV_LOGE("Failed to set clock gate %d", result);
      err = -1;
    }
  }

  /* Enable or disable clock scale. */
  index = find_first_valid_entry(clk_scale_enable_list, CLK_SCALE_ENABLE_LIST_COUNT);
  if (index == -1)
  {
    FV_LOGE("Failed to find valid clock scale enable file %d", index);
    err = -1;
  }

  result = write_file_and_verify(clk_scale_enable_list[index], (enable == true) ? "1" : "0", 2);
  if (result < 0)
  {
    FV_LOGE("Failed to set clock scale %d", result);
    err = -1;
  }

  /* Enable or disable write booster buffer flush. */
  index = find_first_valid_entry(enable_wb_buf_flush_list, ENABLE_WB_FLUSH_LIST_COUNT);
  if (index >= 0)
  {
    result = write_file_and_verify(enable_wb_buf_flush_list[index], (enable == true) ? "1" : "0", 2);
    if (result < 0)
    {
      FV_LOGE("Failed to set write buffer flush %d", result);
      err = -1;
    }
  }
  else
  {
    index = find_first_valid_entry(wb_flush_en_flag_list, WB_FLUSH_ENABLE_FLAG_LIST_COUNT);
    if (index >= 0)
    {
      result = read_file(wb_flush_en_flag_list[index], buff, sizeof(buff));
      if ((result > 0) && (atoi(buff) == 1))
      {
        FV_LOGW("wb_flush_en flag is enabled, wb test may FAIL!! %d\n",atoi(buff));
      }
      else if ((result > 0) && (atoi(buff) == 0))
      {
	FV_LOGI("wb_flush_en flag is disabled by default!!%s"," ");
      }
    }
    else
    {
      FV_LOGE("Failed to configure wb_flush_en flag %d\n",-1);
      err = -1;
    }
  }

  index = find_first_valid_entry(auto_hibern8_list, AUTO_HIBERN8_LIST_COUNT);
  if (index == -1)
  {
    FV_LOGE("Failed to find valid auto hibernate8 file %d", index);
    err = -1;
  }
  else
  {
    /* Disable or restore auto hibernate8. */
    if (enable == true)
      result = write_file_and_verify(auto_hibern8_list[index], ah8_time, sizeof(ah8_time));
    else
      result = write_file_and_verify(auto_hibern8_list[index], "0", 2);

    if (result < 0)
    {
      FV_LOGE("Failed to set auto hibernate8 %d", result);
      err = -1;
    }
  }

  return err;
}

off64_t get_update_offset(struct thread_wur_data *work)
{
  int result;
  off64_t offset;

  result = pthread_mutex_lock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the self mutex failed %d", result);
    return -1;
  }

  offset = work->offset;
  work->offset += work->write_size;
  if (work->offset > work->max_offset)
  {
    /* Grow the max offset gradually to account for file system overhead. */
    off64_t available = fv_available_space_bytes() * 0.9 - MIN_AVAILABLE_SPACE;
    if (available > work->write_size)
    {
      work->max_offset = work->offset + available;
      FV_LOGI("Increasing the max offset to %lld", (long long int) work->max_offset);
    }
    else
    {
      work->offset = 0;
    }
  }

  result = pthread_mutex_unlock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the self mutex failed %d", result);
    return -1;
  }

  return offset;
}

int add_written_bytes(struct thread_wur_data *work, off64_t written)
{
  int result;

  result = pthread_mutex_lock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the self mutex failed %d", result);
    return -1;
  }

  work->written_bytes += written;

  result = pthread_mutex_unlock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the self mutex failed %d", result);
    return -1;
  }

  return result;
}

off64_t get_clear_written_bytes(struct thread_wur_data *work)
{
  int result;
  off64_t written;

  result = pthread_mutex_lock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the self mutex failed %d", result);
    return -1;
  }

  written = work->written_bytes;
  work->written_bytes = 0;

  result = pthread_mutex_unlock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the self mutex failed %d", result);
    return -1;
  }

  return written;
}


int get_stop_state(struct thread_wur_data *work)
{
  int result;
  int stop;

  result = pthread_mutex_lock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the self mutex failed %d", result);
    return -1;
  }

  stop = work->stop;

  result = pthread_mutex_unlock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the self mutex failed %d", result);
    return -1;
  }

  return stop;
}

int set_stop_state(struct thread_wur_data *work, int stop)
{
  int result;

  result = pthread_mutex_lock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("Locking the self mutex failed %d", result);
    return -1;
  }

  work->stop = stop;

  result = pthread_mutex_unlock (&work->self_mutex);
  if (result != 0)
  {
    FV_LOGERRNO ("unlocking the self mutex failed %d", result);
    return -1;
  }

  return stop;
}

static int64 write_loop (int fd, const char* buf, const size_t buf_size, struct thread_wur_data *work)
{
  int result, fsync_res;
  off64_t offset, off_res;
  int64 bytes_written = 0;

  do
  {
    offset = get_update_offset(work);
    FV_LOGD("offset %lld",(long long int)offset);
    off_res = lseek64 (fd, offset, SEEK_SET);
    if (off_res < 0)
    {
      FV_LOGERRNO("seek on read loop failed %lld", (long long int)off_res);
      result = -1;
      goto error;
    }

    result = storage_write(fd, buf, buf_size);
    if (result < 0)
    {
      FV_LOGERRNO("Write on write loop failed %lld", (long long int)result);
      goto error;
    }

    fsync_res = fsync(fd);
    if (fsync_res < 0)
    {
      FV_LOGERRNO("fsync on write loop failed %lld", (long long int)fsync_res);
      goto error;
    }


    add_written_bytes(work, result);
    bytes_written += result;
    FV_LOGD("Wrote %8d at %16lld", result, (long long int)offset);
  }while (get_stop_state(work) == 0);

  return bytes_written;

error:
  return -1;
}

/* Handles when a thread is killed before its is done. */
static void write_worker_thread_cancel (int sig)
{
  FV_LOGE ("Signal %d to thread received, killing", sig);

  pthread_exit (NULL);
}

/* Read/Write thread. Will open a partition and do IO */
static void *write_worker_thread(void *work_u)
{
  struct thread_wur_data *work;
  int result;
  int fd = -1;
  struct sigaction action;
  struct timespec start, end;
  double delta;
  int64 written;
  char *buffer;
  work = (struct thread_wur_data *) work_u;

  FV_LOGD("INIT write thread, pid=%lld", (long long int)pthread_self());

  /* Register for the Abort signal to quit this thread. */
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  action.sa_handler = write_worker_thread_cancel;
  sigaction (SIGABRT, &action, NULL);

  /* Open the file and keep it ready. */
  fd = open(work->path, (O_SYNC | O_CREAT | O_WRONLY), 0666);

  buffer = memalign(ALIGNMENT_SIZE, WRITE_CHUNK_SIZE);

  /* Wait for all tasks to be ready to run. */
  result = fv_barrier_wait (&work->barrier);
  if (result != 0)
  {
    FV_LOGE("failed barrier wait for thread %d", result);
    goto cleanup;
  }

  if (fd < 0)
  {
    FV_LOGERRNO ("Opening file failed for thread %d", fd);
  }

  FV_LOGD("STARTED write thread %c", '.');

  if (fd < 0 || buffer == NULL)
    goto cleanup;

  clock_gettime(CLOCK_MONOTONIC, &start);
  written = write_loop(fd, buffer, WRITE_CHUNK_SIZE, work);
  clock_gettime(CLOCK_MONOTONIC, &end);
  if (written <= 0)
  {
    FV_LOGE("Write loop returned error %d", result);
    result = -1;
  }
  else
  {
    result = 0;
    delta = calc_delta_sec(&start, &end);
    (void) delta;
    FV_LOGD("Single thread throughput %8.2f MiBps", written / (1024.0 * 1024.0 * delta));
  }

cleanup:
  if (fd >= 0)
    close (fd);
  free(buffer);

  FV_LOGD("Finished write thread %c", '.');

  return 0;
}

static pthread_t write_threads[MAX_WRITE_THREADS];
static int spawn_wait_threads(struct thread_wur_data *work)
{
  int result;
  unsigned int i, launched_threads = 0;

  get_clear_written_bytes(work);
  set_stop_state(work, 0);
  result = fv_barrier_init(&work->barrier, MAX_WRITE_THREADS + 1);

  /* Launch the write threads. */
  for (i = 0; i < MAX_WRITE_THREADS; i++)
  {
    FV_LOGD("Creating thread %d", i);
    result = pthread_create(&write_threads[i], NULL, write_worker_thread, (void *)(work));
    if (result != 0)
    {
      FV_LOGERRNO ("Creating thread %d failed", i);
      goto error;
    }
    launched_threads = i;
  }

  result = fv_barrier_wait(&work->barrier);
  if (result != 0)
  {
    FV_LOGE("Failed to wait on barrier %d", result);
    goto error;
  }

  return 0;

error:
  /* Abort all the running threads and close their file descriptors. */
  for (i = 0; i < launched_threads; i++)
  {
    pthread_kill(write_threads[i], SIGABRT);
  }

  FV_LOGE ("Failed spawn threads %d<%d", launched_threads, MAX_WRITE_THREADS);

  return -1;
}

static int stop_threads(struct thread_wur_data *work)
{
  int res1, res2;
  unsigned int i;

  if (get_stop_state(work) == 1)
  {
    return 0;
  }

  set_stop_state(work, 1);

  /* Launch the write threads. */
  for (i = 0; i < MAX_WRITE_THREADS; i++)
  {
    res1 = pthread_join(write_threads[i], NULL);
    if (res1 != 0)
    {
      FV_LOGERRNO ("Join thread %d failed", i);
      break;
    }
  }

  res2 = fv_barrier_destroy(&work->barrier);

  if (res1 != 0 || res2 != 0)
    return -1;
  return 0;
}

static int run_get_info_command(char* command, __attribute__((unused))char* info_name)
{
  FILE *fp;
  char buffer[256];
  int result = -1;

  memset(buffer, 0, sizeof(buffer));

  fp = popen (command, "r");
  if (fp == NULL)
  {
    log_errno("Failed to run get information command");
    return -1;
  }

  while (fgets(buffer, sizeof(buffer), fp) != NULL)
  {
    if (strstr(buffer, "No such file or directory") != NULL)
    {
	  FV_LOGD("No such file or directory %s", command);
	  goto out;
    }
    else
    {
      buffer[strlen(buffer)-1] = 0x20;
      FV_LOGD("%s: %s", info_name, buffer);
      result =  0;
    }
  }

out:
  pclose(fp);
  return result;
}

static void print_debug_info(const char* info_path_list[], int info_path_count, __attribute__((unused)) char* info_name)
{
  char buffer[256]={0};
  struct stat statbuf;
  int ret;

  for (int i = 0; i < info_path_count; i++)
  {
    ret = stat(info_path_list[i],&statbuf);
    if (ret < 0)
    {
      FV_LOGD("File not found: %s\n", info_path_list[i]);
      continue;
    }
    else
    {
      ret = read_file(info_path_list[i],buffer,sizeof(buffer)); 
      FV_LOGD("%s: %s", info_name, buffer);
      break;
    }
  }
}

static void print_temperature_info(void)
{
  int i;
  FILE *fp;
  char command[256];
  char buffer[256];
  int result = -1;
  char thermal_zone_path[256];
  char *position;

  for (i = 0; i < TEMPERATURE_LIST_COUNT; i++)
  {
    memset(command, 0, sizeof(command));
    strncpy(command, "grep -r ", sizeof(command));
    strcat(command, temperature_list[i]);
    strcat(command, " /sys/class/thermal/thermal_zone*/type");

    fp = popen (command, "r");
    if (fp == NULL)
    {
      log_errno("Failed to get thermal zone");
      return;
    }
    if (fgets(buffer, sizeof(buffer), fp) != NULL)
      break;

    if(i == TEMPERATURE_LIST_COUNT - 1)
    {
      FV_LOGD("Temperature node was not found %d", i);
      goto cleanup;
    }
    pclose(fp);
  }

  position = strstr(buffer, "thermal_zone");
  if (position != NULL)
  {
    memset(command, 0, sizeof(command));
    memset(thermal_zone_path, 0, sizeof(thermal_zone_path));
    strncpy(command, "cat /sys/class/thermal/", sizeof(command));
    strncpy(thermal_zone_path, position, 14);
    strcat(command, thermal_zone_path);
    strcat(command, "/temp");
  }
  else
  {
    goto cleanup;
  }

  FV_LOGD("command: %s:", command);
  result = run_get_info_command(command, "temperature");
  if (result == 0)
  {
    FV_LOGD("Success to get temperature %s", command);
  }
  else
  {
    FV_LOGD("Failed to get temperature %s", command);
  }

cleanup:
  pclose(fp);
}

static void print_write_booster_debug_info(void)
{
  print_temperature_info();
  print_debug_info(wb_enable_list, WB_ENABLE_LIST_COUNT, "wb_enable");
  print_debug_info(wb_flush_en_flag_list, WB_FLUSH_ENABLE_FLAG_LIST_COUNT, "wb_flush_en");
  print_debug_info(wb_flush_during_h8_list, WB_FLUSH_H8_LIST_COUNT, "wb_flush_during_h8");
  print_debug_info(power_mode_list, POWER_MODE_LIST_COUNT, "power_mode");
  print_debug_info(scaling_cur_freq_list, SCALE_CUR_FREQ_LIST_COUNT, "scaling_cur_freq");
}

static void print_health_info(void)
{
  FV_LOGI("Check %s:", "health information");
  print_debug_info(eol_info_list, EOL_INFO_LIST_COUNT, "eol_info");
  print_debug_info(life_time_a_list, LIFE_TIME_A_LIST_COUNT, "life_time_estimation_a");
  print_debug_info(life_time_b_list, LIFE_TIME_B_LIST_COUNT, "life_time_estimation_b");
}

#define ACTIVE   1
#define IDLE     0
static off64_t wb_tlc_space = 0;
static int64 wb_buf_size_mb = WRITE_BOOSTER_DEFAULT_AVAIL_BUF_MB;
int idle_to_flush_boost_buffer(const struct timespec *abs_start, struct timespec *start, int *iteration, struct thread_wur_data *work)
{
  struct timespec next_tick, end;
  unsigned char* buffer = get_4MB_scratch_buffer();
  int wb_avail_buff;
  int64 wb_cur_buff;
  int wb_status;
  double time_idle;
  int result, file_truncated = 0;
  unsigned int sleep_for = 1;
  double delta;
  int fd;
  const char *filename = fv_workfile();

  int64 timeout_slc_flush_seconds = (wb_buf_size_mb * MAX_SECONDS_WAIT_SLC_FLUSH_1GB) / 1024;
  fd = open(filename, (O_DIRECT | O_RDWR), 0666);
  if (fd < 0)
  {
    FV_LOGERRNO("Could not open file for clock scale test %c", '.');
    return -1;
  }

  FV_LOGD("Started idle to flush with iteration %d", *iteration);

  do
  {
    next_tick.tv_sec = abs_start->tv_sec + *iteration + 1;
    next_tick.tv_nsec = abs_start->tv_nsec;

    /* Do some IO to flush out the turbo write buffer. */
    lseek (fd, 0, SEEK_SET);
    result = storage_read(fd, buffer, IDLE_READ_SIZE);
    if (result != IDLE_READ_SIZE)
    {
      FV_LOGERRNO ("Failed to read %d data from file", result);
      goto done;
    }

    /* Wait for the second window to finish. */
    do
    {
      usleep(sleep_for);
      clock_gettime(CLOCK_MONOTONIC, &end);
      delta = calc_delta_sec(&end, &next_tick);
      sleep_for = (unsigned int)(((delta) * 0.9) * 1000000); /* Zeno's Paradox? */
      FV_LOGD("DELTA %f SLEEP %u", delta, sleep_for);
    } while (delta > 0);

    wb_cur_buff = get_flash_write_booster_buffer_curr_size_kb();
    wb_avail_buff = get_flash_write_booster_buffer_wb_avail();
    wb_status = get_flash_write_booster_buffer_status();
    FV_LOGI("CSV:%11.6f,            , %2d, %8lld, %s,",
            calc_delta_sec(abs_start, &end),
            wb_avail_buff,
            (long long int)wb_cur_buff,
            wb_status_name[wb_status]);

    time_idle = calc_delta_sec(start, &end);

    print_write_booster_debug_info();

    *iteration = *iteration + 1;

    if (file_truncated == 0 &&
        time_idle > timeout_slc_flush_seconds / WAIT_SLC_FLUSH_TRUCATE_DIV)
    {
      int resft;
      int fsync_res;
      off64_t offset = 0;
      if (wb_tlc_space > 0)
        offset = work->max_offset - wb_tlc_space;

      if (offset <= 0)
        offset = IDLE_READ_SIZE;

      resft = ftruncate(fd, offset);
      if (resft != 0)
      {
        FV_LOGERRNO("Failed to truncate file %d %lld", resft, (long long int)offset);
      }
      else
      {
        fsync_res = fsync(fd);
        if (fsync_res < 0)
        {
          FV_LOGERRNO("fsync on write loop failed %lld", (long long int)fsync_res);
        }
        else
        {
          FV_LOGI("Took more than %lld to get WB to 10, truncate file to offset" \
                  " %lld from %lld (%lld) and keep trying",
                  (long long int)(timeout_slc_flush_seconds / WAIT_SLC_FLUSH_TRUCATE_DIV),
                  (long long int) offset, (long long int)work->max_offset,
                  (long long int)wb_tlc_space);
          file_truncated = 1;
          work->offset = offset;
        }
      }
    }

 /*
  * Wait until either the wb available buffer size reaches 100% of the total value,
  * or the wb buffer used is 0KB.
  */
  } while (time_idle < timeout_slc_flush_seconds &&
           (wb_avail_buff != 10 || wb_cur_buff == 0));

done:
  start->tv_sec = end.tv_sec;
  start->tv_nsec = end.tv_nsec;

  /* If write booster flushed the whole buffer return success, else return error. */
  if (wb_avail_buff == 10 && wb_cur_buff != 0)
  {
    int64 wb_avail_kb = get_flash_write_booster_buffer_curr_size_kb();
    result = 0;
    if (wb_tlc_space == 0)
    {
      wb_tlc_space = wb_avail_kb * 1024;
      if (wb_tlc_space <= 0)
      {
        FV_LOGE("Invalid Write Booster current buffer size %lld", (long long int) wb_tlc_space);
        result = -1;
      }
      else
      {
        FV_LOGI ("Write booster size = %lld", (long long int)wb_tlc_space);
        wb_tlc_space *= 3; /* The write booster buffer takes 3 times more space */
        wb_tlc_space *= 2; /* Give extra breathing room. */
      }
    }
    if (wb_buf_size_mb == WRITE_BOOSTER_DEFAULT_AVAIL_BUF_MB)
    {
      wb_buf_size_mb = wb_avail_kb / 1024;
      if (wb_buf_size_mb < MIN_WRITE_BOOSTER_BUFFER_SIZE_MB)
      {
        /* If the buffer is too small the timeout_slc_flush_seconds would be
           incorrect because of rounding down of int. */
        FV_LOGE("Invalid Write Booster current buffer size %lld Kb, expecting at lest %d MB",
                (long long int) wb_avail_kb, MIN_WRITE_BOOSTER_BUFFER_SIZE_MB);
        result = -1;
      }
      else
      {
        timeout_slc_flush_seconds = (wb_buf_size_mb * MAX_SECONDS_WAIT_SLC_FLUSH_1GB) / 1024 ;
        FV_LOGI("Will wait up to %lld seconds to flush the write booster buffer",
                (long long int)timeout_slc_flush_seconds);
      }
    }
  }
  else
  {
    result = -1;
  }

  close(fd);

  if (result != 0)
    FV_LOGE("Failed to flush out the Write Booster buffer after %f seconds", time_idle);

  return result;
}

int write_unmap_read_core_test(void)
{
  const char *pattern = get_4MB_pattern();
  const char *filename = fv_workfile();
  struct timespec abs_start, start, end, next_tick;
  int result, fd;
  int wb_avail_buff;
  int64 wb_cur_buff;
  int wb_status;
  struct write_unmap_read_data *d;
  struct thread_wur_data work_d;
  struct thread_wur_data *work;
  double delta;
  off64_t bytes_write, cycle_written = 0, max_byte_written;
  double throughput;
  double ema = 0, ema_max = 0, high_mibps = 0, low_mibps = DBL_MAX;
  double time_30pct_drop = -1;
  double bytes_30pct_drop = -1;
  int state; /* Either active or idle*/
  int iteration = 0;
  double bytes_read_discard = 0;
  uint64 total_bytes_written = 0;
  int pending_30pct = 1, active_error = 0;
  unsigned int write_booster_cycle = 0;
  unsigned int sleep_for = 1;

  /* Check the health information before write unmap test starts */
  print_health_info();

  /* Create a small file to allow enable idle time. */
  fd = open(filename, (O_CREAT | O_WRONLY), 0666);
  if (fd < 0)
  {
    FV_LOGERRNO("Could not open file for write unmap test %c", '.');
    return -1;
  }
  result = storage_write(fd, pattern, IDLE_READ_SIZE);
  if (result != IDLE_READ_SIZE)
  {
    FV_LOGERRNO ("Failed to create file for write unmap test %d", result);
    goto cleanup;
  }
  close(fd);

  max_byte_written = fv_available_space_bytes() * MAX_WRITES_AVAIL_SPACE_MULT;

  /* Initialize thread structure. */
  work = &work_d;
  work->buffer = pattern;
  work->write_size = WRITE_CHUNK_SIZE;
  work->path = filename;
  work->offset = 0;
  work->max_offset = fv_available_space_bytes() * 0.8;
  work->written_bytes = 0;
  work->stop = 0;
  work->error = 0;

  save_auto_hibern8_time();

  write_booster_flush_ctrl(true);
  result = pthread_mutex_init(&work->self_mutex, NULL);
  if (result != 0)
  {
    FV_LOGE("Failed to initalize self_mutex %d", result);
    goto cleanup;
  }

  FV_LOGI("CSV:Time, Throughput(MiBps), WB_Avail_Val, Active, written, cycle%c", ',');

  /* Start threads to do writes and monitor progress. */
  clock_gettime(CLOCK_MONOTONIC, &abs_start);
  start.tv_sec = abs_start.tv_sec;
  start.tv_nsec = abs_start.tv_nsec;

  /* Flush the Turbo Write buffer */
  result = idle_to_flush_boost_buffer(&abs_start, &start, &iteration, work);
  if (result != 0)
  {
    goto cleanup;
  }

  /* Initial state is active, start the threads and do IO.*/
  state = ACTIVE;
  result = -1;
  while (write_booster_cycle < WRITE_BOOSTER_CYCLES)
  {
    if (state == ACTIVE)
    {
      int wb_zero_count = 0;
      unsigned int zero_write_count = 0;
      int wb_life_elapsed = 0;

      wb_life_elapsed = get_flash_write_booster_life_consumed();
      if(wb_life_elapsed > MAX_WB_LIFE_TIME_USED)
        FV_LOGI("Exceed the maximum estimated WriteBooster Buffer life time 0x%x", wb_life_elapsed);

      if (work->offset == 0)
        FV_LOGI("File offset re-set to %lld", (long long int)work->offset);
      else
        FV_LOGI("File offset set to %lld", (long long int)work->offset);

      write_booster_flush_ctrl(false);
      spawn_wait_threads(work);

      do
      {
        next_tick.tv_sec = abs_start.tv_sec + iteration + 1;
        next_tick.tv_nsec = abs_start.tv_nsec;
        /* Wait for the second window to finish. */
        do
        {
          usleep(sleep_for);
          clock_gettime(CLOCK_MONOTONIC, &end);
          delta = calc_delta_sec(&end, &next_tick);
          sleep_for = (unsigned int)(((delta) * 0.9) * 1000000); /* Zeno's Paradox? */
          FV_LOGD("DELTA %f SLEEP %u", delta, sleep_for);
        } while (delta > 0);

        iteration++;
        bytes_write = get_clear_written_bytes(work);
        total_bytes_written += bytes_write;
        cycle_written += bytes_write;
        clock_gettime(CLOCK_MONOTONIC, &end);
        delta = calc_delta_sec(&start, &end);

        throughput = (bytes_write / delta) / 1024 / 1024;

        if (pending_30pct != 0)
        {
          if (throughput < ema * LOG_PERCENT_DROP)
          {
            bytes_30pct_drop = total_bytes_written;
            time_30pct_drop = calc_delta_sec(&abs_start, &end);
            pending_30pct = 0;
            FV_LOGI("Detected 30%% drop, %f < %f", throughput, ema * LOG_PERCENT_DROP);
          }
        }

        ema = (EMA_WEIGHT * throughput) + (1.0 - EMA_WEIGHT) * ema;
        if (ema > ema_max)
          ema_max = ema;

        if (throughput < low_mibps)
          low_mibps = throughput;
        if (throughput > high_mibps)
          high_mibps = throughput;

        wb_avail_buff = get_flash_write_booster_buffer_wb_avail();
        wb_cur_buff = get_flash_write_booster_buffer_curr_size_kb();
        wb_status = get_flash_write_booster_buffer_status();

        if (wb_avail_buff == 0 || wb_cur_buff == 0)
          wb_zero_count++;

        FV_LOGI("CSV:%11.6f, %11.6f, wb_avail_buff:%2d, wb_cur_buff:%8lld, wb_flush_status:%s, total bytes written:%10llu, %u/%d",
                calc_delta_sec(&abs_start, &end),
                throughput,
                wb_avail_buff,
                (long long int)wb_cur_buff,
                wb_status_name[wb_status],
                (long long unsigned)total_bytes_written,
                write_booster_cycle+1, WRITE_BOOSTER_CYCLES);

        print_write_booster_debug_info();

        start.tv_sec = end.tv_sec;
        start.tv_nsec = end.tv_nsec;

        if (bytes_write == 0.0)
        {
          zero_write_count++;
          if (zero_write_count >= MAX_SEC_WITH_NO_WRITES)
          {
            FV_LOGE("Failed to write any data in %u seconds", zero_write_count);
            active_error = 1;
            break;
          }
        }
        else
        {
          zero_write_count = 0;
        }
        if (wb_avail_buff < 0)
        {
          FV_LOGE("Failed to read Write booster available buffer sysfs entry %d", wb_avail_buff);
          active_error = 1;
          break;
        }
        /* If we are stress testing write booster, check if buffer is full and break. */
        if (wb_zero_count >= MIN_SECONDS_WITH_WB0)
          break;

      }while (cycle_written < max_byte_written);
      FV_LOGI("Done with active loop writen %lld", (long long int)(cycle_written));
      stop_threads(work);
      total_bytes_written += get_clear_written_bytes(work);

      if (active_error != 0)
      {
        result = -1;
        goto cleanup;
      }
      if (cycle_written >= max_byte_written)
      {
        FV_LOGE("Failed to bring the available write booster buffer to zero" \
                "after writing all available space %lld",
                (long long int) cycle_written);
        result = -1;
        goto cleanup;
      }

      if (wb_avail_buff == 0 || wb_cur_buff == 0)
      {
        write_booster_cycle++;
        if (write_booster_cycle < WRITE_BOOSTER_CYCLES)
        {
          cycle_written = 0;
          state = IDLE;
        }
      }
    }
    else
    {
      write_booster_flush_ctrl(true);
      result = idle_to_flush_boost_buffer(&abs_start, &start, &iteration, work);
      if (result != 0)
      {
        goto cleanup;
      }
      state = ACTIVE;
    }

    result = 0;
  }

  /* Done with the write booster portion of the test. Delete the file
   * and do reads back to back to make sure that the device erase does
   * not interfere with reads. */
  bytes_read_discard = fv_multithread_read_and_rm (filename, TOTAL_SECONDS_READ_AFTER_DISCARD);
  if (bytes_read_discard == 0)
  {
    FV_LOGE("Failed to remove file and concurrently read data%c", '.');
    result = -1;
  }

cleanup:
  remove(filename);
  pthread_mutex_destroy(&work->self_mutex);

  d = &write_unmap_read_data_inst;
  d->results[0].value = high_mibps;
  d->results[0].stdev = 0;
  d->results[0].num_samples = 1;

  d->results[1].value = time_30pct_drop;
  d->results[1].stdev = 0;
  d->results[1].num_samples = 1;

  d->results[2].value = bytes_30pct_drop;
  d->results[2].stdev = 0;
  d->results[2].num_samples = 1;

  d->results[3].value = ema_max;
  d->results[3].stdev = 0;
  d->results[3].num_samples = 1;

  d->results[4].value = low_mibps;
  d->results[4].stdev = 0;
  d->results[4].num_samples = 1;

  d->results[5].value = total_bytes_written / 1024.0 / 1024.0 / 1024.0;
  d->results[5].stdev = 0;
  d->results[5].num_samples = 1;

  d->results[6].value = bytes_read_discard / 1024.0 / 1024.0 / 1024.0;
  d->results[6].stdev = 0;
  d->results[6].num_samples = 1;

  return result;
}

void write_unmap_read_run (struct fv_testcase_data *tdata)
{
  int i;
  int res;
  struct write_unmap_read_data *data = (struct write_unmap_read_data *) tdata;
  struct fv_test_result *results = data->results;
  char pass;
  int wb_buf_size;

  for(i = 0; i < WRITE_UNMAP_READ_NUM_RESULTS; i++)
    results[i].test_ran = 1;

  wb_buf_size = get_flash_write_booster_shared_alloc_units();
  if (wb_buf_size > 0)
  {
    res = write_unmap_read_core_test();

    pass = (res == 0) ? 1 : 0;
  }
  else
  {
    FV_LOGI("Write Booster not supported by the device/driver, buf size %d", wb_buf_size);
    pass = RESULT_SKIP;
  }
  for(i = 0; i < WRITE_UNMAP_READ_NUM_RESULTS; i++)
    results[i].pass = pass;

}

struct fv_test_result *write_unmap_read_get_results(struct fv_testcase_data *tdata, int *count)
{
  struct write_unmap_read_data *data = (struct write_unmap_read_data *) tdata;
  struct fv_test_result *results = data->results;

  *count = WRITE_UNMAP_READ_NUM_RESULTS;

  return results;
}

void write_unmap_read_destroy(struct fv_testcase_data *data)
{
  /* nothing allocated at init, noting to free. */
  (void) data;
}

struct fv_testcase_data * write_unmap_read_init(void)
{
  int i;
  struct write_unmap_read_data *data;
  struct fv_test_result *results;

  data = &write_unmap_read_data_inst;
  results = data->results;
  data->tdata.run = write_unmap_read_run;
  data->tdata.get_results = write_unmap_read_get_results;
  data->tdata.destroy = write_unmap_read_destroy;

  for(i = 0; i < WRITE_UNMAP_READ_NUM_RESULTS; i++)
  {
    results[i].version = "1.0";
    results[i].description = "Write Booster";
    results[i].id = TEST_ID_WRITEB_UNMAP_READ,
    results[i].result_id = i + 1;
    results[i].units = "none";
    results[i].test_ran = 0;
    results[i].min = 0;
    results[i].max = 0;
    results[i].value = -1;
    results[i].stdev = 0;
    results[i].num_samples = 0;
    results[i].pass = 0;
    results[i].duration_sec = 0;
  }

  results[0].description = "Highest 1 second write performance";
  results[0].min = 10.0;
  results[0].units = "MiBps";
  results[0].value = 0.0;
  results[0].stdev = 0;
  results[0].num_samples = 0;

  results[1].description = "Time to first 30% drop in performance";
  results[1].min = 0.0;
  results[1].units = "seconds";
  results[1].value = 0.0;
  results[1].stdev = 0;
  results[1].num_samples = 0;

  results[2].description = "Data written before first 30% drop in performance";
  results[2].min = 0.0;
  results[2].units = "Bytes";
  results[2].value = 0.0;
  results[2].stdev = 0;
  results[2].num_samples = 0;

  results[3].description = "Highest exponential moving average throughput";
  results[3].min = 10.0;
  results[3].units = "MiBps";
  results[3].value = 0.0;
  results[3].stdev = 0;
  results[3].num_samples = 0;

  results[4].description = "Lowest throughput for 1 second window";
  results[4].min = 4.0;
  results[4].units = "MiBps";
  results[4].value = 0.0;
  results[4].stdev = 0;
  results[4].num_samples = 0;

  results[5].description = "Amount of data written for write booster test.";
  results[5].min = 1.0;
  results[5].units = "GiBytes";
  results[5].value = 0.0;
  results[5].stdev = 0;
  results[5].num_samples = 0;

  results[6].description = "Amount of data read in 180 seconds after file removal";
  results[6].min = 1.0;
  results[6].units = "GiBytes";
  results[6].value = 0.0;
  results[6].stdev = 0;
  results[6].num_samples = 0;

  return &data->tdata;
}
