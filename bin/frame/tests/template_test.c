/*
 * Copyright (c) 2016-2017 Qualcomm Technologies, Inc.  All Rights Reserved.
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
2017-01-16   wek   The test actually does something, catches boot failures
2016-06-09   wek   A test that does nothing to use as a template for others

===========================================================================*/

#include "fv_tests.h"

#define TEMPLATE_NUM_RESULTS 2

struct template_data
{
  struct fv_testcase_data tdata;
  /* Any private data may follow. */
  struct fv_test_result results[TEMPLATE_NUM_RESULTS];
};

struct template_data template_data_inst;

int template_core_test(void)
{
  return 0;
}

void template_run (struct fv_testcase_data *tdata)
{
  int i;
  int res;
  struct template_data *data = (struct template_data *) tdata;
  struct fv_test_result *results = data->results;
  char pass;

  for(i = 0; i < TEMPLATE_NUM_RESULTS; i++)
    results[i].test_ran = 1;

  res = template_core_test();

  pass = (res == 0) ? 1 : 0;
  for(i = 0; i < TEMPLATE_NUM_RESULTS; i++)
    results[i].pass = pass;

  results[0].value = 0;
  results[0].stdev = 0;
  results[0].num_samples = 0;

  results[1].value = 0;
  results[1].stdev = 0;
  results[1].num_samples = 0;
}

struct fv_test_result *template_get_results(struct fv_testcase_data *tdata, int *count)
{
  struct template_data *data = (struct template_data *) tdata;
  struct fv_test_result *results = data->results;

  *count = TEMPLATE_NUM_RESULTS;

  return results;
}

void template_destroy(struct fv_testcase_data *data)
{
  /* nothing allocated at init, noting to free. */
  (void) data;
}

struct fv_testcase_data * template_init(void)
{
  int i;
  struct template_data *data;
  struct fv_test_result *results;

  data = &template_data_inst;
  results = data->results;
  data->tdata.run = template_run;
  data->tdata.get_results = template_get_results;
  data->tdata.destroy = template_destroy;

  for(i = 0; i < TEMPLATE_NUM_RESULTS; i++)
  {
    results[i].version = "1.0";
    results[i].description = "Template test. Should always pass";
    results[i].id = TEST_ID_TEMPLATE;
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

  results[0].description = "Check if tests started with no storage error. Failure on this test indicate errors on storage part before starting the test.";
  results[1].description = "Check if tests started with no storage error. Failure on this test indicate errors on storage part before starting the test.";

  return &data->tdata;
}
