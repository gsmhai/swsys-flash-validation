/*
 * Copyright (c) 2016 Qualcomm Technologies, Inc.  All Rights Reserved.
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
2016-06-03   wek   Yet another test framework.

===========================================================================*/

#ifndef __FV_TEST_RESULT_H__
#define __FV_TEST_RESULT_H__

#include "fv_comdef.h"
#include <float.h>

#define RESULT_FAIL  0
#define RESULT_PASS  1
#define RESULT_SKIP  2  /* This test was skipped. */

enum fv_test_id
{
  TEST_ID_TEMPLATE, /* 0 */
  TEST_ID_RPMB_CONCURRENCY,
  TEST_ID_CLOCK_SCALE,
  TEST_ID_CLOCK_GATE,
  TEST_ID_SUSPEND_STORAGE,
  TEST_ID_TAMIO, /* 5 */
  TEST_ID_READ_DISTURB_QBOOT, /* 6 */
  TEST_ID_READ_DISTURB_LBOOT,
  TEST_ID_DISCARD_QBOOT,
  TEST_ID_DISCARD_FSG,
  TEST_ID_CLOCK_SCALE_WRITES,
  TEST_ID_WRITEB_UNMAP_READ,
};

struct fv_test_result
{
  const char *version;
  const char *description;
  enum fv_test_id id;
  unsigned int result_id;
  const char *units;
  float min;
  float max;
  float value;
  float stdev;
  unsigned int num_samples;
  char  test_ran;
  double duration_sec;
  char  pass;
};


#endif /*  __FV_TEST_RESULT_H__ */
