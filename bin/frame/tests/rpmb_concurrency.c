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
 * 2016-06-14   wek   Do RPMB with some IO concurrently.
 *
 * ===========================================================================
 */

#include <malloc.h>
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <pthread.h>
#include <signal.h>
#include "fv_tests.h"
#include "fv_frame.h"
#include "fv_log.h"
#include "io_sum.h"

#define RPMB_CONCUR_NUM_RESULTS 1
#define RPMB_CONCUR_RUNS 10
#define MIN_WRITE_SIZE 4096
#define MAX_WRITE_SIZE (4096 * 1024)
#define MAX_FILE_OFFSET (16 * 1024 * 1024)
#define RPMB_CONCUR_SEED 1087

struct rpmb_concur_data {
	struct fv_testcase_data tdata;
	/* Any private data may follow. */
	struct fv_test_result results[RPMB_CONCUR_NUM_RESULTS];
};

struct rpmb_concur_data rpmb_concur_data_inst;

static uint32_t seed = RPMB_CONCUR_SEED;

static int write_verify(int fd, int size)
{
	int cmp;
	char *buffer = get_4MB_scratch_buffer();
	const char *pattern = get_4MB_pattern();
	int write_size, read_size;
	off_t offset, curr_pos;

	FV_LOGD("Write/Read verify pattern of size %u", (unsigned int)size);

	offset = fast_rand32(&seed) & 0x7FFFFFFF;

	/* On 32 or 64 bit architecture the if below should always be false,
	 * but we are taking a belt and suspenders approach to avoid giving
	 * a negative offset (say in places where offset is less than 32 bits).
	 */
	if (offset < 0)
		offset = offset * -1;

	/* Generate a random offset that is 4K aligned. */
	offset = offset % MAX_FILE_OFFSET;
	offset = offset / MIN_WRITE_SIZE;
	offset = offset * MIN_WRITE_SIZE;

	curr_pos = lseek(fd, offset, SEEK_SET);
	if (curr_pos < 0) {
		FV_LOGE("Failed to seek for write %ld, offset %ld", curr_pos, offset);
		log_errno("lseek failed");
		return -1;
	}

	write_size = storage_write(fd, pattern, size);
	if (write_size != size) {
		FV_LOGE("Couldn't write to file at offset %ld, len %d", offset, write_size);
		if (write_size < 0)
			log_errno("read failed");
		return -1;
	}

	curr_pos = lseek(fd, offset, SEEK_SET);
	if (curr_pos < 0) {
		FV_LOGE("Failed to seek for read %ld, offset %ld", curr_pos, offset);
		log_errno("lseek failed");
		return -1;
	}

	read_size = storage_read(fd, buffer, size);
	if (read_size != size) {
		FV_LOGE("Failed to read back whole chunk at offset %ld, read val %d",
						curr_pos, read_size);
		if (read_size < 0)
			log_errno("read failed");
		return -1;
	}

	/* Check if what we read matches what we wrote. */
	cmp = memcmp(buffer, pattern, size);
	if (cmp != 0) {
		FV_LOGE("Data read is different from written data %d", cmp);
		return -1;
	}
	return 0;
}

static void rpmb_thread_cancel(int sig)
{
	FV_LOGE("\nSignal %d to thread received, killing", sig);

	pthread_exit(NULL);
}

static void *rpmb_thread_call(void *data)
{
	struct sigaction action;
	int *rpmb_done = (int *)data;
	int result;

	*rpmb_done = 0;

	/* Register for the Abort signal to quit this thread. */
	sigemptyset(&action.sa_mask);
	action.sa_flags = 0;
	action.sa_handler = rpmb_thread_cancel;
	sigaction(SIGABRT, &action, NULL);

	result = rpmb_run_sample_app();
	if (result == 0) {
		*rpmb_done = 1;
	} else {
		FV_LOGE("Sample app failed %d", result);
		*rpmb_done = -1;
	}
	return 0;
}

int rpmb_concur_core_test(void)
{

	int fd, result = -1;
	/* Transitions for clock from high <-> low. */
	const char *filename = fv_workfile();
	unsigned int i;
	int rpmb_completed = 1;
	pthread_t rpmb_thread;
	int rpmb_prov;

	rpmb_provision_test_key();
	rpmb_prov = rpmb_check_provisioned();
	if (rpmb_prov != 0) {
		FV_LOGE("RPMB is not provisioned, can't run RPMB test %d", rpmb_prov);
		return -1;
	}

	fd = open(filename, (O_CREAT | O_DIRECT | O_RDWR | O_SYNC), 0666);
	if (fd < 0) {
		log_errno("Could not open file for RPMB test");
		return -1;
	}

	/* Before running concurrency test, find a suitable RPMB sample app.*/
	result = rpmb_search_sample_app();
	if (result != 0)
		goto cleanup;

	for (i = 0; i < RPMB_CONCUR_RUNS; i++) {
		int pt_res;
		FV_LOGI("Iteration %d/%d (%.2f%%)", i, RPMB_CONCUR_RUNS,
						(i * 100.0) / (RPMB_CONCUR_RUNS));

		rpmb_completed = 0;
		pt_res =
				pthread_create(&rpmb_thread, NULL, rpmb_thread_call, &rpmb_completed);
		if (pt_res != 0) {
			log_errno("Failed to create RPMB thread");
			goto cleanup;
		}

		do {
			unsigned int write_levels = MAX_WRITE_SIZE / MIN_WRITE_SIZE;
			int write_size;

			write_size = (fast_rand32(&seed) % write_levels) + 1;
			write_size *= MIN_WRITE_SIZE;
			if (write_verify(fd, write_size) != 0) {
				result = -1;
				goto cleanup;
			}
		} while (rpmb_completed == 0);

		/* Check if RPMB failed. */
		if (rpmb_completed == -1) {
			result = -1;
			goto cleanup;
		}
	}

	result = 0;
cleanup:
	rpmb_concur_data_inst.results[0].value = i;

	close(fd);
	return result;
}

void rpmb_concur_run(struct fv_testcase_data *tdata)
{
	int i;
	int res;
	struct rpmb_concur_data *data = (struct rpmb_concur_data *)tdata;
	struct fv_test_result *results = data->results;
	char pass;
	const char *product_model;

	for (i = 0; i < RPMB_CONCUR_NUM_RESULTS; i++)
		results[i].test_ran = 1;

	/* RPMB is a UFS/eMMC security partition; it does not exist on NVMe. */
	if (get_device_type() == BOOTDEVICE_NVME) {
		FV_LOGI("RPMB not supported on NVMe target, skipping the test %s", "");
		for (i = 0; i < RPMB_CONCUR_NUM_RESULTS; i++)
			results[i].pass = 2;
		results[0].stdev = 0;
		results[0].num_samples = 0;
		return;
	}

	/* RPMB is not supported on msm8909w and LC devices, don't run this test. */
	product_model = device_properties_get_product_model();
	if (strcmp(product_model, "msm8909w") == 0 ||
			strcmp(product_model, "8x09 LW") == 0 ||
			strcmp(product_model, "bubs") == 0 ||
			strcmp(product_model, "trogdor") == 0 ||
			strcmp(product_model, "herobrine") == 0 ||
			strcmp(product_model, "senor") == 0 ||
			strcmp(product_model, "sdx75") == 0 ||
			strcmp(product_model, "sdx85") == 0 ||
			strncmp(product_model, "cinder", 6) == 0 ||
			strcmp(product_model, "piglin") == 0) {
		FV_LOGI("RPMB not supported for %s, skipping the test", product_model);

		for (i = 0; i < RPMB_CONCUR_NUM_RESULTS; i++)
			results[i].pass = 2;
		results[0].stdev = 0;
		results[0].num_samples = 0;
	} else /* The target should support RPMB, run the test. */
	{
		res = rpmb_concur_core_test();

		pass = (res == 0) ? 1 : 0;
		for (i = 0; i < RPMB_CONCUR_NUM_RESULTS; i++)
			results[i].pass = pass;

		results[0].stdev = 0;
		results[0].num_samples = 1;
	}
}

struct fv_test_result *rpmb_concur_get_results(struct fv_testcase_data *tdata,
                                               int *count) {
	struct rpmb_concur_data *data = (struct rpmb_concur_data *)tdata;
	struct fv_test_result *results = data->results;

	*count = RPMB_CONCUR_NUM_RESULTS;

	return results;
}

void rpmb_concur_destroy(struct fv_testcase_data *data)
{
	/* nothing allocated at init, noting to free. */
	(void)data;
}

struct fv_testcase_data *rpmb_concur_init(void)
{
	int i;
	struct rpmb_concur_data *data;
	struct fv_test_result *results;

	data = &rpmb_concur_data_inst;
	results = data->results;
	data->tdata.run = rpmb_concur_run;
	data->tdata.get_results = rpmb_concur_get_results;
	data->tdata.destroy = rpmb_concur_destroy;

	for (i = 0; i < RPMB_CONCUR_NUM_RESULTS; i++) {
		results[i].version = "1.4";
		results[i].description = "";
		results[i].id = TEST_ID_RPMB_CONCURRENCY;
		results[i].result_id = i + 1;
		results[i].units = "Runs";
		results[i].test_ran = 0;
		results[i].min = RPMB_CONCUR_RUNS;
		results[i].max = FLT_MAX;
		results[i].value = -1;
		results[i].stdev = 0;
		results[i].num_samples = 0;
		results[i].pass = 0;
		results[i].duration_sec = 0;
	}

	results[0].description = "Do RPMB operations with regular IO";

	return &data->tdata;
}
