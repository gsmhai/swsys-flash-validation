/*
 * Copyright (c) 2016 Qualcomm Technologies, Inc.  All Rights Reserved.
 * Qualcomm Proprietary and Confidential.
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
 * 2016-06-03   wek   Yet another test framework.
 *
 * ===========================================================================
 */

#ifndef __FV_TESTS_H__
#define __FV_TESTS_H__

#include "fv_test_result.h"

struct fv_testcase_data;

struct fv_testcase_data {
	/* Run the test case. */
	void (*run)(struct fv_testcase_data *data);

	/* Get the test results from the executed test.
	 *
	 * param data      [in]Test data structure.
	 * param count     Number of elements in the array.
	 *
	 * return   Pointer to an array with the results.
	 */
	struct fv_test_result *(*get_results)(struct fv_testcase_data *data,
                                        int *count);

	/* Tear down the test, free any allocated memory.
	 * On return the *data pointer is no longer valid.
	 */
	void (*destroy)(struct fv_testcase_data *data);
};

struct fv_testcase_data *template_init(void);
struct fv_testcase_data *clkscale_init(void);
struct fv_testcase_data *tamio_init(void);
struct fv_testcase_data *suspend_init(void);
struct fv_testcase_data *clkgate_init(void);
struct fv_testcase_data *rpmb_concur_init(void);
struct fv_testcase_data *read_qboot_init(void);
struct fv_testcase_data *read_lboot_init(void);
struct fv_testcase_data *discard_qboot_init(void);
struct fv_testcase_data *discard_fsg_init(void);
struct fv_testcase_data *clkscale_writes_init(void);
struct fv_testcase_data *write_unmap_read_init(void);

#endif /* __FV_TESTS_H__ */
