/*
 * Copyright (c) 2016,2021,2022 Qualcomm Technologies, Inc.
 * All Rights Reserved.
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
2021-11-09   wek   Write logic to allow skipping of test.
2016-07-13   wek   ID each individual test case.
2016-06-29   wek   Leave 64MB of free space when filling the file system.
2016-06-21   wek   Lift the alignment define from here to header file.
2016-06-15   wek   Include error from the Flash driver for pass/fail result.
2016-06-15   wek   Add methods to get different device properties.
2016-06-14   wek   Move device specific functions to the device file.
2016-06-13   wek   Keep all the test results in a structure.
2016-06-13   wek   Include the clock gating test to test suite.
2016-06-10   wek   Make simple fast random functions available.
2016-06-09   wek   Basic implementation to get UFS Clock gating status.
2016-06-09   wek   Enable getting the runtime status for UFS.
2016-06-09   wek   Read the available space from disk for max file size.
2016-06-08   wek   Lay down a function to get the UFS speed.
2016-06-03   wek   Yet another test framework. Based on Tamio.

===========================================================================*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <signal.h>
#include <sys/stat.h>
#include <stdbool.h>

#ifndef __ANDROID__
  #include <sys/statvfs.h>
#else
  #include <sys/vfs.h>
  #define statvfs statfs
#endif

#include <sys/vfs.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include "fv_log.h"
#include "fv_tests.h"
#include "fv_frame.h"
#include "io_sum.h"

#define FLASHVAL_VERSION  "1.6.6"
#define MAX_PA_ERR_CNT  3 /* Value should  match the same field in adbdevice.py */
#define MAX_DL_ERR_CNT  3 /* Value should  match the same field in adbdevice.py */
#define SKIP_TEST_MAX_COUNT 11

#define PASS_STR  "PASS"
#define FAIL_STR  "FAIL"
#define SKIP_STR  "SKIPED"

#define LEN_ERRNO_STR      20 /* Length of buffers to hold the string for errornum. */

enum fv_platform_t fv_platform;

void log_errno (__attribute__ ((unused)) const char * message)
{
  char errno_str[LEN_ERRNO_STR];
  FV_LOGD("%s", message);

  errno_str[0] = 0;
  strerror_r (errno, errno_str, LEN_ERRNO_STR);
  FV_LOGD("Errno %d: %s", errno, errno_str);
}

void set_platform(enum fv_platform_t platform)
{
  fv_platform = platform;
}

enum fv_platform_t get_platform(void)
{
  return fv_platform;
}
/* Get the working directory. */
const char * fv_workdir(void)
{
  return "./temp";
}


const char * fv_workfile(void)
{
  return "./temp/flashvaltest.bin";
}

off64_t fv_available_space_bytes(void)
{
  int result;
  struct statvfs fs_stat;
  const char *path;
  off64_t size;

  path = fv_workdir();
  result = statvfs(path, &fs_stat);
  if (result != 0)
  {
    log_errno("Failed to get stat for FS");
    return -1;
  }

  size = (fs_stat.f_bsize * fs_stat.f_bavail);

  return size;
}

off64_t fv_block_size_fs(void)
{
  int result;
  struct statvfs fs_stat;
  const char *path;
  static off64_t bs = 0;

  if(bs != 0)
	  return bs;

  path = fv_workdir();
  result = statvfs(path, &fs_stat);
  if ((result != 0) || (fs_stat.f_bsize == 0))
  {
    log_errno("Failed to get block size for FS!!, defaulting to 4096");
    bs = 4096;
    goto out;
  }

  bs = fs_stat.f_bsize;

out:
  return bs;
}

/* Linear Congruential Generators for Random Numbers. */
uint32_t fast_rand32(uint32_t *seed)
{
  uint64_t val = *seed;
  val = (1103515245 * val + 12345);
  *seed = val;
  return val;
}

uint64_t fast_rand64(uint64_t *seed)
{
  uint64_t val = *seed;
  val = (3935559000370003845LL * val + 3037000493LL);
  *seed = val;
  return val & 0x7FFFFFFFFFFFFFFFLL;
}


#define SIZE_4MB     (4 * 1024 * 1024)
void *pattern_4MB;
void *scratch_4MB;

const void *get_4MB_pattern(void)
{
  return pattern_4MB;
}

int init_4MB_buffers(void)
{
  size_t i;
  uint64_t seed = 99098;

  scratch_4MB = memalign(ALIGNMENT_SIZE, SIZE_4MB);
  if (scratch_4MB == NULL)
    return -1;

  pattern_4MB = memalign(ALIGNMENT_SIZE, SIZE_4MB);
  if (pattern_4MB == NULL)
  {
    free(scratch_4MB);
    return -1;
  }

  uint64_t *buf = (uint64_t *)pattern_4MB;
  for(i = 0; i < SIZE_4MB/sizeof(uint64_t); i++)
    buf[i] = fast_rand64(&seed);

  /* Make sure the random pattern is not filled with zeros.  */
  for(i = 0; i < SIZE_4MB/sizeof(uint64_t); i++)
  {
    /* One byte set to a value not zero we call it success. */
    if (buf[i] != 0)
      goto success;
  }

  /* if we hit here, the buffer is filled with zeros, return error */
  return -1;

success:
  return 0;
}

void *get_4MB_scratch_buffer(void)
{
  return scratch_4MB;
}

void destroy_4MB_buffers(void)
{
  free (scratch_4MB);
  free (pattern_4MB);
}

static int fv_setup(void)
{
  const char *dir;
  dir = fv_workdir();
  return mkdir (dir, 0777);
}

static int fv_cleanup(void)
{
  const char *dir;
  char *command;
  unsigned int length;
  dir = fv_workdir();
  length = strlen(dir) + 16;
  command = malloc(length);
  if (command == NULL)
  {
    FV_LOGE("Can't allocate memory for rm command %d", 0);
    return -1;
  }

  snprintf(command, length, "rm -rf %s", dir);

  system (command);
  free(command);
  return 0;
}

const char *get_status_string(int status)
{
  switch(status)
  {
  case 1:
    return PASS_STR;
  case 2:
    return SKIP_STR;
  case 0:
  default:
    return FAIL_STR;
  }
  return FAIL_STR;
}

#define RESULTS_FILE_PATH      "./fv_test_results.csv"
#define RESULTS_FILE_TEMP_PATH RESULTS_FILE_PATH"_temp"
int save_test_results_temp(struct fv_test_result *test_res, size_t size)
{
  size_t i;
  FILE *fp;
  int result;
  char *entry_str;
  size_t write_size;
  int str_size;
  const char *status_str;

  fp = fopen(RESULTS_FILE_TEMP_PATH, "w");
  if (fp == NULL)
  {
    log_errno("Can't create output file.");
    return -1;
  }

  str_size = asprintf(&entry_str, "version,description,test_id,result_id,units,"
                      "minimum,maximum,value,stdev,num_samples,"
                      "test_ran,duration_sec,status\n");
  if (str_size > 0)
  {
    write_size = fwrite(entry_str, 1, str_size, fp);
    if (write_size == 0)
    {
      log_errno("Failed to write to results output file");
    }
    else
    {
      uint64 block_size = fv_block_size_fs();
      storage_add_bytes_written ((write_size + block_size)/block_size);
    }
    free (entry_str);
    entry_str = NULL;
  }
  else
  {
    log_errno("Failed to write header in output file");
    result = -1;
  }


  for (i = 0; i < size; i++)
  {
    struct fv_test_result *entry;
    char max_str[16];
    char stddev_str[16];
    entry = &test_res[i];
    if (entry->max == FLT_MAX)
      max_str[0] = '\0';
    else
      snprintf (max_str, sizeof(max_str), "%f", entry->max);

    if(entry->num_samples <= 1)
      stddev_str[0] = '\0';
    else
      snprintf (stddev_str, sizeof(stddev_str), "%f", entry->stdev);

    status_str = get_status_string(entry->pass);
    str_size = asprintf(&entry_str, "%s,%s,%d,%d.%u,%s,%f,%s,%f,%s,%u,%u,%f,%s\n",
                        entry->version,
                        entry->description,
                        entry->id,
                        entry->id, entry->result_id, /* Result id. */
                        entry->units,
                        entry->min,
                        max_str,
                        entry->value,
                        stddev_str,
                        entry->num_samples,
                        entry->test_ran,
                        entry->duration_sec,
                        status_str);

    if (str_size > 0)
    {
      write_size = fwrite(entry_str, 1, str_size, fp);
      if (write_size == 0)
      {
        log_errno("Failed to write to results output file");
      }
      else
      {
        uint64 block_size = fv_block_size_fs();
        storage_add_bytes_written ((write_size + block_size)/block_size);
      }
    }
    else
    {
      log_errno("Failed to create/write test results into buffer");
      result = -1;
    }

    free (entry_str);
  }

  fclose (fp);
  return result;
}

int save_test_results(struct fv_test_result *test_res, size_t size)
{
  int result;

  result = save_test_results_temp(test_res, size);

  /* rename the file */
  if (rename(RESULTS_FILE_TEMP_PATH, RESULTS_FILE_PATH) == -1)
  {
    log_errno("Failed to replace the result output file");
    result = -1;
  }

  /* Write it again to save the space for the file. */
  if(save_test_results_temp(test_res, size) == -1)
    result = -1;

  return result;
}

double calc_delta_sec(const struct timespec *start, const struct timespec *end)
{
  double stime = (double)start->tv_sec + (double)start->tv_nsec/(1000.0 * 1000.0 * 1000.0);
  double etime = (double)end->tv_sec + (double)end->tv_nsec/(1000.0 * 1000.0 * 1000.0);
  return (etime - stime);
}

typedef struct fv_testcase_data * (*fv_init_test)(void);

static fv_init_test fv_any_storage_tests[] = {
  template_init, /*0 */
  rpmb_concur_init,
  clkscale_init,
  clkgate_init,
  suspend_init,
  tamio_init,
  read_qboot_init,
  read_lboot_init,
  discard_qboot_init,
  discard_fsg_init,
  clkscale_writes_init,  /* 10 */
  write_unmap_read_init,
};

void usage(const char *exe)
{
  printf("Flash Validation version %s\n", FLASHVAL_VERSION);
  printf("Usage: %s\n", exe);
  printf("   or: %s -n [number]\n", exe);
  printf("Runs all the tests in Flash validation test suite\n");
  printf("Use -n option to run a single test case. Command line arguments:\n");
  printf("  -C         Platform is Chrome (LC)\n");
  printf("  -Q         Platform is QLI\n");
  printf("  -h         Print help\n");
  printf("  -n [num]   Run only test number[num]\n");
  printf("  -s [num]   Skip test number [num]. Can be used multiple times.\n");
  printf("  -V         Print version number and exit\n");
  printf("\n");
  printf("Tests:\n");
  printf("  0  Checks the driver error state. No IO activity\n");
  printf("  1  RPMB Concurrency\n");
  printf("  2  Clock Scaling\n");
  printf("  3  Clock Gating/Hibernate\n");
  printf("  4  Flash Suspend\n");
  printf("  5  Concurrent IO/Performance\n");
  printf("  6  Read Disturb Enhanced Flash (XBL/SBL)\n");
  printf("  7  Read Disturb MLC/TLC Flash\n");
  printf("  8  Discard Enhanced Flash (XBL/SBL)\n");
  printf("  9  Discard MLC/TLC\n");
  printf(" 10  Clock Scaling with Writes\n");
  printf(" 11  Write Booster cycles\n");
}

static int skip[SKIP_TEST_MAX_COUNT];
/* Init the Skip test structure. */
void skip_test_init(void)
{
  int i;
  for (i = 0; i < SKIP_TEST_MAX_COUNT; i++)
  {
    skip[i] = -1;
  }
  return;
}

/* Add a test that needs to be skipped */
int skip_test_add(int test_id)
{
  int i;
  for (i = 0; i < SKIP_TEST_MAX_COUNT; i++)
  {
    if (skip[i] == -1)
    {
      skip[i] = test_id;
      FV_LOGI("Test[%d] will be skipped!!", i+1);
      return i;
    }
  }
  return -1;
}

/* Return the number of tests that will be skipped */
int skip_test_count(void)
{
  int i;
  int count = 0;
  for (i = 0; i < SKIP_TEST_MAX_COUNT; i++)
  {
    if (skip[i] != -1)
      count++;
  }
  return count;
}

/* Check if we should skip a test.
 * return   1 if it should be skipped, 0 if test should run. */
int skip_test_check(int test_id)
{
  int i;
  for (i = 0; i < SKIP_TEST_MAX_COUNT; i++)
  {
    if (skip[i] == -1)
      return 0;
    else if (skip[i] == test_id)
      return 1;
  }
  return 0;
}

int main (int argc, char **argv)
{
  int result = 0, filter_id = -1;
  size_t total_tests = sizeof(fv_any_storage_tests)/sizeof(fv_init_test);
  size_t num_tests = 0;
  size_t i;
  int count;
  struct fv_testcase_data *test_data[total_tests];
  struct fv_testcase_data *tdata;
  struct fv_test_result *results;
  struct fv_test_result *all_results;
  size_t total_results = 0, result_count = 0;
  char pass = 1;
  struct timespec start_time, end_time;
  const char *status_str;
  int c;
  double io_gb_prev = 0, io_read_gb_prev = 0, io_write_gb_prev = 0;
  char keep_run = 0;

  skip_test_init();

  /* Ignore the Hangup signal in case ADB quits.*/
  signal(SIGHUP, SIG_IGN);
  FV_LOGI("Binary will ignore Hangup signal, if ADB disconnects the binary"
          " will still be running %d", 0);

  while ((c = getopt (argc, argv, "CQhn:s:kV")) != -1)
  {
    switch (c)
    {
    case 'C':
      set_platform(FV_LINUX_CHROME);
      break;
    case 'Q':
      set_platform(FV_LINUX_QLI);
      break;
    case 'h':
      usage(argv[0]);
      return 0;
      break;
    case 'n':
      filter_id = atoi(optarg);
      break;
    case 's':
      result = skip_test_add(atoi(optarg));
      if (result < 0)
      {
        FV_LOGE("Tried to skip too many test, max test that can be skipped %d", SKIP_TEST_MAX_COUNT);
        abort();
      }
      break;
    case 'k':
      keep_run = 1;
      FV_LOGI("Keep running the other test when a test fails %d", keep_run);
      break;
    case 'V':
      FV_LOGI("Flash Validation version %s", FLASHVAL_VERSION);
      return 0;
      break;
    case '?':
      usage(argv[0]);
      if (optopt == 'n')
        fprintf (stderr, "Option -%c requires an argument.\n", optopt);
      else
        fprintf (stderr, "Unknown option -%c character `\\x%x'.\n", optopt,
                 optopt);
      return -1;
    default:
      abort ();
    }
  }

  FV_LOGI("Flash Validation version %s", FLASHVAL_VERSION);
  if (filter_id != -1)
  {
    if (skip_test_count() > 0)
    {
      FV_LOGE("Inconsistent command line arguments. Requested to run a single test (-n %d) and to skip a test (-s)", filter_id);
      return -1;
    }
    FV_LOGI("Filter test with ID %d\n", filter_id);
  }

  fv_cleanup();
  init_4MB_buffers();
  device_properties_init();

  FV_LOGD("Current Speed/rate level: %d", get_clk_rate());
  FV_LOGD("Current clock gating: %d", get_clk_status());
  FV_LOGD("Current runtime status: %d", get_runtime_status());

  result = rpmb_search_sample_app();
  FV_LOGD("RPMB Sample app %s", result == 1 ? "NA": result == 0 ?"Found":"NOT Found");

  result = rpmb_check_provisioned();
  FV_LOGD("Is RPMB provisioned %s", result == 1 ? "NA": result == 0 ? "YES":"NO");
  FV_LOGI("Device parameters\nbootdevice:%s\nserial:%s\nProduct Model:%s\n"
	  "build description:%s\nuname:%s",
	  device_properties_get_bootdevice(),
	  device_properties_get_serialno(),
	  device_properties_get_product_model(),
	  device_properties_get_build_description(),
	  device_properties_get_uname());

  /* Initalize all the tests. */
  for(i = 0; i < total_tests; i++)
  {
    tdata = fv_any_storage_tests[i]();
    results = tdata->get_results(tdata, &count);

    if (filter_id != -1 && results[0].id != (unsigned int)filter_id)
    {
      tdata->destroy(tdata);
    }
    else
    {
      total_results += count;
      test_data[num_tests] = tdata;
      num_tests++;
    }
  }

  /* Allocate the memory for all the results. */
  all_results = malloc(sizeof(struct fv_test_result) * total_results);
  if (all_results == 0)
  {
    FV_LOGE("failed to allocate memory for all results %d", 0);
    goto cleanup;
  }

  /* Fill all the results indicating the test results failed/have not run. */
  result_count = 0;
  for(i = 0; i < num_tests; i++)
  {
    int j;
    tdata = test_data[i];
    results = tdata->get_results(tdata, &count);

    for (j = 0; j < count; j++)
    {
      struct fv_test_result *res;
      res = &(results[j]);
      /* Copy the results to a structure so they can be re-printed. */
      memcpy (&all_results[result_count], res, sizeof(struct fv_test_result));
      result_count++;
      if (result_count > total_results)
      {
        FV_LOGE("Total number of results grew between calls %zu > %zu",
                result_count, total_results);
        goto cleanup;
      }
    }
  }

  /* Save the full report before any test is executed. */
  save_test_results(all_results, total_results);

  /* Execute each test */
  result_count = 0;
  for(i = 0; i < num_tests && (pass == 1 || keep_run == 1); i++)
  {
    int j;
    int flash_error, err_count_status, phy_ber_status;
    uint64 pa_err_cnt, dl_err_cnt, dme_err_cnt;
    uint8 ber_th_exceeded;
    double delta;
    tdata = test_data[i];
    fv_cleanup();
    fv_setup();

    results = tdata->get_results(tdata, &count);

    clock_gettime(CLOCK_MONOTONIC, &start_time);
    if (skip_test_check(i) == 0)
    {
      FV_LOGI("Test %zu", i);
      tdata->run(tdata);
    }
    else
    {
      FV_LOGI("Test %zu skipped", i);
    }
    clock_gettime(CLOCK_MONOTONIC, &end_time);
    delta = calc_delta_sec(&start_time, &end_time);
    flash_error = device_get_flash_errors();
    if (flash_error != 0)
    {
      FV_LOGE("Test %zu index failed.", i);
      pass = 0;
    }
    err_count_status = device_get_flash_error_cnt (&pa_err_cnt, &dl_err_cnt, &dme_err_cnt);
    if (err_count_status != 0)
    {
      FV_LOGE("Failed to read the error count, test at %zu index failed.", i);
      pass = 0;
      flash_error = 1;
    }

    phy_ber_status = device_get_flash_ber_exceeded (&ber_th_exceeded);
    if (phy_ber_status < 0)
    {
      FV_LOGE("Failed to read PHY BER threshold exceeded, test at %zu index failed.", i);
      pass = 0;
      flash_error = 1;
    }
    else if(phy_ber_status == 0)
    {
      if (ber_th_exceeded == 1)
      {
		FV_LOGE("PHY BER excceeds threshold for test %zu", i);
		pass = 0;
      }
      else
      {
        if (dl_err_cnt > MAX_DL_ERR_CNT)
        {
          FV_LOGE("DL error count over the limit DL error count = %llu for test %zu",
			      (long long unsigned) dl_err_cnt, i);
          pass = 0;
        }
      }
    }
    else if(phy_ber_status == 1)
    {
      if (pa_err_cnt > MAX_PA_ERR_CNT || dl_err_cnt > MAX_DL_ERR_CNT)
      {
        FV_LOGE("PA/DL error count over the limit PA error count = %llu DL error count = %llu for test %zu",
                (long long unsigned) pa_err_cnt, (long long unsigned) dl_err_cnt, i);
        pass = 0;
      }
    }

    {
      uint64 io_bytes, read_bytes, written_bytes;
      double io_gb, read_gb, write_gb;
      io_bytes = (storage_total_io_bytes(&read_bytes, &written_bytes) * 1.0);
      io_gb = (io_bytes * 1.0) / (1024*1024*1024);
      read_gb = (read_bytes * 1.0) / (1024*1024*1024);
      write_gb = (written_bytes * 1.0) / (1024*1024*1024);
      FV_LOGI("The last test did %.2f GB of reads. All tests have done %.2f GB of read.",
              (read_gb - io_read_gb_prev), read_gb);
      FV_LOGI("The last test did %.2f GB of writes. All tests have done %.2f GB of writes.",
              (write_gb - io_write_gb_prev), write_gb);
      FV_LOGI("The last test did %.2f GB of IO. All tests have done %.2f GB of IO.",
              (io_gb - io_gb_prev), io_gb);
      io_gb_prev = io_gb;
      io_read_gb_prev = read_gb;
      io_write_gb_prev = write_gb;
    }

    results = tdata->get_results(tdata, &count);
    FV_LOGI("done get results %zu", i);
    for (j = 0; j < count; j++)
    {
      struct fv_test_result *res;
      res = &(results[j]);
      /* Copy the results to a structure so they can be re-printed. */
      memcpy (&all_results[result_count], res, sizeof(struct fv_test_result));
      if (flash_error != 0)
      {
	if (all_results[result_count].pass != RESULT_SKIP)
		all_results[result_count].pass = 0;
      }
      else if (skip_test_check(i) == 1)
      {
        all_results[result_count].pass = RESULT_SKIP;
      }
      if (all_results[result_count].duration_sec <= 0)
      {
        all_results[result_count].duration_sec = delta;
      }

      status_str = get_status_string(res->pass);
      FV_LOGI("%s, %s, %d, %d.%u, %s, %f, %f, %f, %f, %u, %u, %f, %s",
              res->version,
              res->description,
              res->id,
              res->id, res->result_id, /* Result id. */
              res->units,
              res->min,
              res->max,
              res->value,
              res->stdev,
              res->num_samples,
              res->test_ran,
              res->duration_sec,
              status_str);

      if (all_results[result_count].pass != RESULT_PASS && all_results[result_count].pass != RESULT_SKIP)
        pass = 0;

      result_count++;
      if (result_count > total_results)
      {
        FV_LOGE("Total number of results grew between calls %zu > %zu",
                result_count, total_results);
        goto cleanup;
      }
    }
    save_test_results(all_results, total_results);
  }

  for(i = 0; i < total_results; i++)
  {
    struct fv_test_result *res;
    res = &(all_results[i]);
    FV_LOGI("%s, %s, %d, %d.%u, %s, %f, %f, %f, %f, %u, %u, %f, %s",
            res->version,
            res->description,
            res->id,
            res->id, res->result_id, /* Result id. */
            res->units,
            res->min,
            res->max,
            res->value,
            res->stdev,
            res->num_samples,
            res->test_ran,
            res->duration_sec,
            get_status_string(res->pass));
  }

cleanup:

  /* Done with the test, cleanup all test data. */
  for(i = 0; i < num_tests; i++)
  {
    tdata = test_data[i];
    tdata->destroy(tdata);
  }

  fv_cleanup();

  destroy_4MB_buffers();
  free (all_results);

  return result;
}
