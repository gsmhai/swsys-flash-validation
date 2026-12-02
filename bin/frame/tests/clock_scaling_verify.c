/*
 * Copyright (c) 2016-2021 Qualcomm Technologies, Inc.  All Rights Reserved.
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
 * 2020-10-29   wek   Fail the test if it takes too long to scale.
 * 2020-10-07   wek   Keep track of the number of reads/writes going to storage
 * 2019-01-23   wek   Allow checking the clock more often when doing large IO.
 * 2016-06-09   wek   Verify clock scaling happens and data remains good.
 *
 * ===========================================================================
 */

#include <malloc.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include "fv_tests.h"
#include "fv_frame.h"
#include "fv_log.h"
#include "io_sum.h"
#include "device_state_ufs.h"

#define CLKSCALE_NUM_RESULTS 2
#define CLKSCALE_TRANSITION_THRESHOLD 1000
#define MIN_WRITE_SIZE 4096
#define MAX_WRITE_SIZE (4096 * 1024)
#define MAX_WRITE_ITER (16)
#define MAX_MICROSEC_SLEEP 180000
#define MAX_TIME_NO_TOGGLE_SEC 30.0
#define WARN_TIME_NO_TOGGLE_SEC 10.0
#define CLKSCALE_NO_CHANGE_MAX_COUNT  10000 /* Max number of "retries" to
                                             * change the clock scale
                                             */
#define CLKSCALE_NO_CHANGE_PRINT_COUNT  500 /* Print a warning if it did
                                             * this many IO operations without
                                             * switching the clocks
                                             */

struct clkscale_data {
	struct fv_testcase_data tdata;
	/* Any private data may follow. */
	struct fv_test_result results[CLKSCALE_NUM_RESULTS];
};

static struct clkscale_data clkscale_data_inst;

int clkscale_core_test(void)
{
	int fd, result = -1;
	/* Transitions for clock from high <-> low. */
	unsigned int high_low = 0;
	unsigned int low_high = 0;
	int prev_state, curr_state = -1;
	char *buffer;
	const char *pattern;
	const char *filename = fv_workfile();
	useconds_t usec_sleep = 100;
	unsigned int num_io = 1, i;
	size_t io_size = MIN_WRITE_SIZE;
	int printed_progress = 0;
	int no_change_count = 0;
	int timeout_warn_printed = 0;
	struct timespec current_time, toggle_start_time;
	int max_gear;
	int gear_limit_support;

	gear_limit_support = check_gear_limit_support();

	if (!gear_limit_support) {
		max_gear = 1;
	} else {
		max_gear = flash_ufs_read_max_gear();
	}

	fd = open(filename, (O_CREAT | O_DIRECT | O_RDWR), 0666);
	if (fd < 0) {
		log_errno("Could not open file for clock scale test");
		return -1;
	}

	/* Write some pattern to disk. */
	pattern = get_4MB_pattern();
	buffer = get_4MB_scratch_buffer();
	result = storage_write(fd, pattern, MAX_WRITE_SIZE);
	if (result != MAX_WRITE_SIZE) {
		log_errno("Could not write the file for clock_scale test");
		goto cleanup;
	}
	result = -1; /* Reset the test result. */

	for (int gear = 1; gear < max_gear + 1; gear++) {
		if (gear_limit_support) {
			result = flash_ufs_limit_hs_gear(gear);
			if (result < 0) {
				FV_LOGE("Failed to limit hs gear to %d with error %d", gear, result);
				goto cleanup;
			}
			FV_LOGI("Clock scaling under gear %d", gear);
		}

		high_low = 0;
		low_high = 0;

		clock_gettime(CLOCK_MONOTONIC, &toggle_start_time);
		prev_state = get_clk_rate();
		while (high_low <= CLKSCALE_TRANSITION_THRESHOLD &&
				low_high <= CLKSCALE_TRANSITION_THRESHOLD) {
			if (printed_progress == 0) {
				printed_progress = 1;
				FV_LOGI("Low to High count %d/%d (%.2f%%)", high_low,
						CLKSCALE_TRANSITION_THRESHOLD,
						(high_low * 100.0) / (CLKSCALE_TRANSITION_THRESHOLD));
			}
			/* Check if we transitioned from high to low, or low to high */
			curr_state = get_clk_rate();
			if (prev_state != curr_state &&
					no_change_count >= CLKSCALE_NO_CHANGE_PRINT_COUNT) {
				FV_LOGW("Did %d read operations with no scaling, your storage device may have issues in doing clock scaling", no_change_count);
			}

			if (prev_state == curr_state) {
				double no_togle_time;
				no_change_count++;
				clock_gettime(CLOCK_MONOTONIC, &current_time);
				no_togle_time = calc_delta_sec(&toggle_start_time, &current_time);
				if (no_togle_time >= MAX_TIME_NO_TOGGLE_SEC) {
					FV_LOGE("Failed to trigger a clock scale after %f seconds. Did %d read operations with no scaling",
							no_togle_time, no_change_count);
					result = -1;
					goto cleanup;
				} else if (no_togle_time >= WARN_TIME_NO_TOGGLE_SEC && timeout_warn_printed == 0) {
					FV_LOGW("Clocks have not scaled after %f seconds. Did %d read operations"
							"with no scaling. Your storage device may have issues in doing clock scaling",
							no_togle_time, no_change_count);
					timeout_warn_printed = 1;
				}
			} else {
				no_change_count = 0;
				timeout_warn_printed = 0;
				clock_gettime(CLOCK_MONOTONIC, &toggle_start_time);
			}

			if (prev_state > curr_state) {
				high_low++;
			} else if (prev_state < curr_state) {
				printed_progress = 0;
				low_high++;
			}
			prev_state = curr_state;
			if (no_change_count >= CLKSCALE_NO_CHANGE_MAX_COUNT) {
				double no_togle_time;
				clock_gettime(CLOCK_MONOTONIC, &current_time);
				no_togle_time = calc_delta_sec(&toggle_start_time, &current_time);
				FV_LOGE("Failed to trigger a clock scale. Did %d read operations with no scaling after %f seconds", no_change_count, no_togle_time);
				result = -1;
				goto cleanup;
			}

			/* Need to speed up, change time and iterations to do so */
			if (curr_state == 0) {
				usec_sleep = (usec_sleep >= 2) ? usec_sleep / 2 : 1;
				num_io = (num_io >= MAX_WRITE_ITER / 2) ?  MAX_WRITE_ITER : num_io * 2;
				io_size = (io_size < MAX_WRITE_SIZE) ? io_size * 2 : MAX_WRITE_SIZE;
			} else /* Need to slow down. */
			{
				usec_sleep = (usec_sleep >= MAX_MICROSEC_SLEEP) ?
					MAX_MICROSEC_SLEEP : usec_sleep * 2;
				num_io = (num_io >= 2) ? num_io / 2 : 1;
				io_size = (io_size > MIN_WRITE_SIZE) ? io_size / 2 : MIN_WRITE_SIZE;
			}

			FV_LOGD("Sleep time %u, io_size %u (h%d, l%d)",
					(unsigned int)usec_sleep, (unsigned int) io_size,
					high_low, low_high);

			/* Read as fast as possible to busy the device */
			int cmp;
			for (i = 0; i < num_io; i++) {
				lseek(fd, 0, SEEK_SET);
				storage_read(fd, buffer, io_size);
			}

			/* Check if what we read matches what we wrote. */
			cmp = memcmp(buffer, pattern, io_size);
			if (cmp != 0) {
				FV_LOGE("Data read is different from written data %d", cmp);
				goto cleanup;
			}
			usleep(usec_sleep);
		}
		if (gear_limit_support) {
			result = flash_ufs_limit_hs_gear(0);
			if (result < 0) {
				FV_LOGE("Failed to restore gear limit to %d with error %d", 0, result);
				goto cleanup;
			}
		}
	}

	result = 0;
cleanup:
	if (result != 0) {
		FV_LOGE("Current clock state %s", curr_state ? "High" : "Low");
		FV_LOGE("Sleeping for %llu uS, writing %llu bytes", (long long unsigned)usec_sleep, (long long unsigned)io_size);
	}
	clkscale_data_inst.results[0].value = high_low;
	clkscale_data_inst.results[1].value = low_high;

	close(fd);
	return result;
}

void clkscale_run(struct fv_testcase_data *tdata)
{
	int i;
	int res;
	struct clkscale_data *data = (struct clkscale_data *)tdata;
	struct fv_test_result *results = data->results;
	char pass;

	if (check_clkscale_support() == 0) {
		FV_LOGI("Clock scaling is not supported!! Skipping the test %s", " ");
		for (i = 0; i < CLKSCALE_NUM_RESULTS; i++) {
			results[i].pass = RESULT_SKIP;
			results[i].num_samples = 0;
			results[i].stdev = 0;
		}
		return;
	}

	for (i = 0; i < CLKSCALE_NUM_RESULTS; i++)
		results[i].test_ran = 1;

	res = clkscale_core_test();

	pass = (res == 0) ? 1 : 0;
	for (i = 0; i < CLKSCALE_NUM_RESULTS; i++)
		results[i].pass = pass;

	results[0].stdev = 0;
	results[0].num_samples = 1;

	results[1].stdev = 0;
	results[1].num_samples = 1;
}

struct fv_test_result *clkscale_get_results(struct fv_testcase_data *tdata,
					    int *count)
{
	struct clkscale_data *data = (struct clkscale_data *)tdata;
	struct fv_test_result *results = data->results;

	*count = CLKSCALE_NUM_RESULTS;

	return results;
}

void clkscale_destroy(struct fv_testcase_data *data)
{
	/* nothing allocated at init, noting to free. */
	(void)data;
}

struct fv_testcase_data *clkscale_init(void)
{
	int i;
	struct clkscale_data *data;
	struct fv_test_result *results;

	data = &clkscale_data_inst;
	results = data->results;
	data->tdata.run = clkscale_run;
	data->tdata.get_results = clkscale_get_results;
	data->tdata.destroy = clkscale_destroy;

	for (i = 0; i < CLKSCALE_NUM_RESULTS; i++) {
		results[i].version = "1.1";
		results[i].description = "";
		results[i].id = TEST_ID_CLOCK_SCALE;
		results[i].result_id = i + 1;
		results[i].units = "Transitions";
		results[i].test_ran = 0;
		results[i].min = CLKSCALE_TRANSITION_THRESHOLD;
		results[i].max = FLT_MAX;
		results[i].value = -1;
		results[i].stdev = 0;
		results[i].num_samples = 0;
		results[i].pass = 0;
		results[i].duration_sec = 0;
	}

	results[0].description = "Clock scale from high to low";
	results[1].description = "Clock scale from low to high";

	return &data->tdata;
}
