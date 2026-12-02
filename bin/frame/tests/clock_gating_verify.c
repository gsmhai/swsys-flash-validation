/*
 * Copyright (c) 2016,2020 Qualcomm Technologies, Inc.  All Rights Reserved.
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
2016-06-13   wek   Verify clock gating happens and data is OK.

===========================================================================*/

#include <malloc.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include "fv_tests.h"
#include "fv_frame.h"
#include "fv_log.h"
#include "io_sum.h"

#define CLKGATE_NUM_RESULTS 1
#define CLKGATE_TRANSITION_THRESHOLD   500
#define MIN_WRITE_SIZE  4096
#define MAX_WRITE_SIZE  (4096 * 1024)
#define CLKGATE_SEED  5319
#define CLOCK_SCALE_ATTEMPTS_LIMIT 10000
#define CLKGATE_MAX_WAIT_TIME_SEC  600  /* Max number of seconds to wait for
                                           the clock to gate */
struct clkgate_data
{
  struct fv_testcase_data tdata;
  /* Any private data may follow. */
  struct fv_test_result results[CLKGATE_NUM_RESULTS];
};

struct clkgate_data clkgate_data_inst;

static int read_verify (int fd, size_t size)
{
  int cmp;
  FV_LOGD("Read verify pattern of size %u", (unsigned int)size);
  char* buffer = get_4MB_scratch_buffer();
  const char *pattern = get_4MB_pattern();
  lseek (fd, 0, SEEK_SET);
  storage_read (fd, buffer, size);
  /* Check if what we read matches what we wrote. */
  cmp = memcmp (buffer, pattern, size);
  if (cmp != 0)
  {
    FV_LOGE("Data read is different from written data %d", cmp);
    return -1;
  }
  return 0;
}

int clkgate_core_test(void)
{

  int fd, result = -1;
  /* Transitions for clock from high <-> low. */
  unsigned int high_low = 0;
  unsigned int low_high = 0;
  int prev_state, curr_state;
  const char *buffer;
  const char *filename = fv_workfile();
  useconds_t usec_sleep = 100;
  int curr_rate;
  float total_sleep_time = 0;

  fd = open(filename, (O_CREAT | O_DIRECT | O_RDWR), 0666);
  if (fd < 0)
  {
    log_errno("Could not open file for clock gating test");
    return -1;
  }

  buffer = get_4MB_pattern();
  result = storage_write (fd, buffer, MAX_WRITE_SIZE);
  if (result != MAX_WRITE_SIZE)
  {
    log_errno("Could not write the file for clock gating test");
    goto cleanup;
  }

  prev_state = get_clk_status();
  while (high_low <= CLKGATE_TRANSITION_THRESHOLD &&
         low_high <= CLKGATE_TRANSITION_THRESHOLD)
  {
    /* Print progress only when it did some IO activity, this way the logs
     * aren't filled with irrelevant data. */
    if(curr_state == 0)
    {
      FV_LOGI ("Iteration %d/%d (%.2f%%)", high_low,
               CLKGATE_TRANSITION_THRESHOLD,
               (high_low * 100.0) / (CLKGATE_TRANSITION_THRESHOLD));
    }

    /* Check if we transitioned high to low, or low to high.*/
    curr_state = get_clk_status();
    if (curr_state != prev_state)
      total_sleep_time = 0.0;

    if (prev_state > curr_state)
      high_low++;
    else if (prev_state < curr_state)
      low_high++;

    prev_state = curr_state;

    if (total_sleep_time >= CLKGATE_MAX_WAIT_TIME_SEC)
    {
      FV_LOGI("Failed to get the clock to gate. Waited %f seconds.", total_sleep_time);
      goto cleanup;
    }

    if(curr_state == 0)
    {
      int limit;

      if (get_platform() == FV_LINUX_CHROME)
	limit = 1;
      else
	limit = CLOCK_SCALE_ATTEMPTS_LIMIT;

      /* In clock gating state, do IO to bring the to active. */
      curr_rate = get_clk_status();
      /* Switch rate as well. */
      if (curr_rate == 0)
      {
        /* If the previous rate was 0, then bump it up. */
        while (get_clk_status() == 0 && limit > 0)
        {
          limit--;
          if (read_verify (fd, MAX_WRITE_SIZE) != 0)
            goto cleanup;
        }
      }
      else /* If previous rate was 1, then bump it down. */
      {
        while (get_clk_status() != 0 && limit > 0)
        {
          limit--;
          if (read_verify (fd, MIN_WRITE_SIZE) != 0)
            goto cleanup;
          usec_sleep = 300000;  /* Clock gating time is 300ms in the driver, anything less than this is very aggressive */
          usleep(usec_sleep);
        }
      }
    }
    else /* In active state, wait for clock gating. */
    {
      usec_sleep = 300000;  /* Clock gating time is 300ms in the driver, anything less than this is very aggressive */
      usleep(usec_sleep);
      total_sleep_time += (1.0*usec_sleep) / 1000000.0;
    }
  }

  result = 0;
cleanup:
  clkgate_data_inst.results[0].value = low_high;

  close (fd);
  return result;
}

void clkgate_run (struct fv_testcase_data *tdata)
{
  int i;
  int res;
  struct clkgate_data *data = (struct clkgate_data *) tdata;
  struct fv_test_result *results = data->results;
  char pass;

  if (check_clkgate_support() == 0)
  {
    FV_LOGI("Clock gating is not supported!! Skipping the test %s"," ");
    for(i = 0; i < CLKGATE_NUM_RESULTS; i++)
    {
      results[i].pass = RESULT_SKIP;
      results[i].num_samples = 0;
      results[i].stdev = 0;
    }
    return;
  }

  for(i = 0; i < CLKGATE_NUM_RESULTS; i++)
    results[i].test_ran = 1;

  res = clkgate_core_test();

  pass = (res == 0) ? 1 : 0;
  for(i = 0; i < CLKGATE_NUM_RESULTS; i++)
    results[i].pass = pass;

  results[0].stdev = 0;
  results[0].num_samples = 1;
}

struct fv_test_result *clkgate_get_results(struct fv_testcase_data *tdata, int *count)
{
  struct clkgate_data *data = (struct clkgate_data *) tdata;
  struct fv_test_result *results = data->results;

  *count = CLKGATE_NUM_RESULTS;

  return results;
}

void clkgate_destroy(struct fv_testcase_data *data)
{
  /* nothing allocated at init, noting to free. */
  (void) data;
}

struct fv_testcase_data * clkgate_init(void)
{
  int i;
  struct clkgate_data *data;
  struct fv_test_result *results;

  data = &clkgate_data_inst;
  results = data->results;
  data->tdata.run = clkgate_run;
  data->tdata.get_results = clkgate_get_results;
  data->tdata.destroy = clkgate_destroy;

  for(i = 0; i < CLKGATE_NUM_RESULTS; i++)
  {
    results[i].version = "1.1";
    results[i].description = "";
    results[i].id = TEST_ID_CLOCK_GATE;
    results[i].result_id = i + 1;
    results[i].units = "Transitions";
    results[i].test_ran = 0;
    results[i].min = CLKGATE_TRANSITION_THRESHOLD;
    results[i].max = FLT_MAX;
    results[i].value = -1;
    results[i].stdev = 0;
    results[i].num_samples = 0;
    results[i].pass = 0;
    results[i].duration_sec = 0;
  }

  results[0].description = "Verify in and out of clock gating";

  return &data->tdata;
}
