/*
 * Copyright (c) 2016,2020 Qualcomm Technologies, Inc.  All Rights Reserved.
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
 * 2020-10-07   wek   Keep track of the number of reads/writes going to storage
 * 2016-09-07   wek   Test the IOCTL for block discard (replaces factory reset)
 *
 * ===========================================================================
 */

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include "fv_frame.h"
#include "fv_log.h"
#include "fv_test_result.h"
#include "fv_tests.h"
#include "io_sum.h"

#ifndef BLKSECDISCARD
#define BLKSECDISCARD _IO(0x12, 125)
#endif

#ifndef BLKDISCARD
#define BLKDISCARD _IO(0x12, 119)
#endif

#define DISCARD_NUM_RESULTS 7
#define DISCARD_NUM_ITERATIONS_REGULAR 10000
#define DISCARD_NUM_ITERATIONS_ENHANCED 1000
#define NUM_PATHS_TO_CHECK 4
#define UFS_TPRZ_DISABLED 2

struct discard_data {
	struct fv_testcase_data tdata;
	/* Any private data may follow. */
	struct fv_test_result results[DISCARD_NUM_RESULTS];
	uint32 iterations;
	const char *path[NUM_PATHS_TO_CHECK]; /* path to the partition to read. */
};

struct discard_data discard_qboot_data_inst;
struct discard_data discard_fsg_data_inst;

int write_pattern(int fd, unsigned long partition_size)
{
	const unsigned char *pattern = get_4MB_pattern();
	unsigned long written = 0;
	int size = (4 * 1024 * 1024);
	int result;

	lseek(fd, 0, SEEK_SET);

	if ((unsigned long)size > partition_size)
		size = partition_size;

	while (written < partition_size) {
		if (written > partition_size - size)
			size = partition_size - written;

		result = storage_write(fd, pattern, size);
		if (result != size) {
			FV_LOGE("Failed to write pattern to partition %d, %d, %lu.", result, size,
							partition_size);
			FV_LOGE("Errno from write API (%d) %s", errno, strerror(errno));
			return -1;
		}
		written += size;
	}

	return 0;
}

/* param fd              File descriptor to read from.
 * param partition_size  Ammount of data to read.
 * param total_read_time total time spent reading.
 */
int read_verify_pattern(int fd, unsigned long partition_size,
			double *total_read_time)
{
	const unsigned char *pattern = get_4MB_pattern();
	unsigned char *buffer = get_4MB_scratch_buffer();
	unsigned long bytes_read = 0;
	int size = (4 * 1024 * 1024);
	int result;

	lseek(fd, 0, SEEK_SET);

	if ((unsigned long)size > partition_size)
		size = partition_size;
	while (bytes_read < partition_size) {
		struct timespec end, start;
		if (bytes_read > partition_size - size)
			size = partition_size - bytes_read;

		memset(buffer, 0, size);
		clock_gettime(CLOCK_MONOTONIC, &start);
		result = storage_read(fd, buffer, size);
		clock_gettime(CLOCK_MONOTONIC, &end);
		*total_read_time += calc_delta_sec(&start, &end);
		if (result != size) {
			FV_LOGE("Failed to read pattern %d, %d, %lu", result, size,
							partition_size);
			FV_LOGE("Errno from read API (%d) %s", errno, strerror(errno));
			return -1;
		}
		bytes_read += size;

		result = memcmp(pattern, buffer, size);
		if (result != 0) {
			FV_LOGE("Read pattern did not match write pattern %d.", result);
			return -1;
		}
	}

	return 0;
}

int flash_ufs_get_provision_type(const char *link_path, int *provision_type)
{
	char buffer[64] = {0};
	int result;
	char abs_path[128], provision_path[128], scsi_device_path[128];
	char *pos;
	char disk_name[16], scsi_device_name[16];
	DIR *diriter;
	struct dirent *entry;

	FV_LOGD("link path: %s", link_path);
	result = readlink(link_path, abs_path, sizeof(abs_path));
	if (result < 0) {
		FV_LOGE("Failed to read link path %d", result);
		return -1;
	}

	pos = strstr(abs_path, "sd");
	if (pos == NULL) {
		FV_LOGI("Failed to find %s in the absolute path", pos);
		return -1;
	}
	strncpy(disk_name, pos, 3);
	disk_name[3] = '\0';
	snprintf(scsi_device_path, sizeof(scsi_device_path),
           "/sys/block/%s/device/scsi_device", disk_name);
	FV_LOGD("scsi device path: %s", scsi_device_path);

	diriter = opendir(scsi_device_path);
	if (diriter == NULL) {
		FV_LOGE("Failed to open scsi device path path %d", result);
		return -1;
	}

	entry = readdir(diriter);
	while (entry != NULL) {
		if (entry->d_name[0] != '.')
			strncpy(scsi_device_name, entry->d_name, sizeof(scsi_device_name));

		entry = readdir(diriter);
	}

	snprintf(provision_path, sizeof(provision_path),
           "/sys/bus/scsi/devices/%s/unit_descriptor/provisioning_type",
           scsi_device_name);
	FV_LOGD("Provision type path is %s", provision_path);

	result = read_file(provision_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read prvision tpye file %d", result);
		return -1;
	}

	*provision_type = atoi(buffer + 2);
	FV_LOGI("Provision tpye is %d", *provision_type);
	return 0;
}

/* param fd              File descriptor to read from.
 * param partition_size  Ammount of data to read.
 * param total_read_time total time spent reading.
 */
int read_verify_zeros(int fd, unsigned long partition_size,
		      double *total_read_time, int provision_type)
{
	unsigned char *buffer = get_4MB_scratch_buffer();
	unsigned long bytes_read = 0;
	int size = (4 * 1024 * 1024);
	int non_zero_count = 0;
	int result;
	int i;

	lseek(fd, 0, SEEK_SET);

	if ((unsigned long)size > partition_size)
		size = partition_size;
	while (bytes_read < partition_size) {
		struct timespec end, start;
		if (bytes_read > partition_size - size)
			size = partition_size - bytes_read;

		memset(buffer, 0, size);
		clock_gettime(CLOCK_MONOTONIC, &start);
		result = storage_read(fd, buffer, size);
		clock_gettime(CLOCK_MONOTONIC, &end);
		*total_read_time += calc_delta_sec(&start, &end);
		if (result != size) {
			FV_LOGE("Failed to read pattern %d, %d, %lu", result, size,
							partition_size);
			FV_LOGE("Errno from read API (%d) %s", errno, strerror(errno));
			return -1;
		}
		bytes_read += size;

		/* The data we read should be filled with zeros. */
		for (i = 0; i < size; i++) {
			if (buffer[i] != 0) {
				if ((get_device_type() == BOOTDEVICE_UFS) &&
						(provision_type == UFS_TPRZ_DISABLED)) {
					non_zero_count++;
				} else {
					FV_LOGE("Data read back was not all zeros %d.", (int)buffer[i]);
					return -1;
				}
			}
		}
	}

	if (non_zero_count != 0) {
		FV_LOGI("Data read back was not all zeros, data size is %d, the non-zero count is %d, the zero count is %d.",
						size, non_zero_count, size - non_zero_count);
	}

	return 0;
}

double compute_mpbs(double total_time, unsigned long total_bytes)
{
	double value = 0;
	if (total_time > 0)
		value = ((total_bytes * 1.0) / total_time) / (1000.0 * 1000.0);

	return value;
}

int getenforce(void)
{
	char *path = "/sys/fs/selinux/enforce";
	FILE *fp;
	int ret, val = -1;

	fp = fopen(path, "r");
	if (!fp) {
		FV_LOGW("Failed to open %s", path);
		return -1;
	}

	ret = fscanf(fp, "%d", &val);
	if (ret < 0)
		FV_LOGW("Failed to read: %s", path);

	fclose(fp);
	return (ret < 0) ? -1 : val;
}

int setenforce(unsigned int on)
{
	char *path = "/sys/fs/selinux/enforce";
	FILE *fp;
	int ret;

	fp = fopen(path, "w");
	if (!fp) {
		FV_LOGW("Failed to open %s", path);
		return errno;
	}

	ret = fprintf(fp, "%d", on);
	if (ret < 0)
		FV_LOGW("Failed to write to %s", path);

	fclose(fp);
	return (ret < 0) ? -1 : 0;
}

int discard_core_test(uint32 iterations, const char *path[],
		      struct fv_test_result *results)
{
	int fd, res, result = -1, i;
	uint32 loop_count = 0;
	unsigned long bytes_discard = 0;
	double total_discard_time = 0, total_write_time = 0;
	double zeros_read_time = 0, pattern_read_time = 0;
	unsigned long numblocks;
	unsigned long partition_size;
	uint64_t param[2];
	uint32 used_regular_discard = 0;
	int provision_type = 0;
	int selinux_status;

	for (i = 0; i < NUM_PATHS_TO_CHECK; i++) {
		if (path[i] == NULL)
			continue;

		fd = open(path[i], (O_DIRECT | O_RDWR), 0666);
		if (fd < 0) {
			FV_LOGI("Could not open file %s for discard test, trying next option",
							path[i]);
			log_errno("open failed");
		} else {
			FV_LOGI("Successfully open %s for discard test.", path[i]);
			break;
		}
	}
	if (fd < 0) {
		FV_LOGE("No partitions were found in for discard test, this build changed partition names %d.",
						NUM_PATHS_TO_CHECK);
		goto cleanup;
	}

	if (get_device_type() == BOOTDEVICE_UFS) {
		if (flash_ufs_get_provision_type(path[i], &provision_type) != 0) {
			FV_LOGE("Failed to read the provision type, the partition is %s",
							path[i]);
			return -1;
		}
	}

	res = ioctl(fd, BLKGETSIZE, &numblocks);
	if (res < 0) {
		log_errno("Failed to get partition size");
		goto cleanup;
	}
	partition_size = numblocks * 512;
	param[0] = 0;              /* Offset */
	param[1] = partition_size; /* Number of bytes to discard */

	FV_LOGI("Starting Discard test with iterations %d", iterations);

	selinux_status = getenforce();
	if (selinux_status == 1)
		setenforce(0);

	for (loop_count = 0; loop_count < iterations; loop_count++) {
		struct timespec end, start;
		/* Write some data */
		clock_gettime(CLOCK_MONOTONIC, &start);
		res = write_pattern(fd, partition_size);
		clock_gettime(CLOCK_MONOTONIC, &end);
		total_write_time += calc_delta_sec(&start, &end);
		if (res != 0)
			goto cleanup;

		/* Read data back make sure it was written correctly. */
		res = read_verify_pattern(fd, partition_size, &pattern_read_time);
		if (res != 0)
			goto cleanup;

		/* Issue discard */
		clock_gettime(CLOCK_MONOTONIC, &start);
		res = ioctl(fd, BLKSECDISCARD, param);
		clock_gettime(CLOCK_MONOTONIC, &end);
		total_discard_time += calc_delta_sec(&start, &end);

		/* Secure discard fails on some UFS devices, do the same as Factory Data
		 * Reset, and fall back to Discard. For UFS the end behavior should be
		 * the same.
		 */
		if (res < 0 && get_device_type() == BOOTDEVICE_UFS) {
			used_regular_discard++;
			if ((loop_count % 50) == 0)
				FV_LOGI("Secure Discard not supported, trying regular discard %d/%d",
								loop_count, iterations);
			clock_gettime(CLOCK_MONOTONIC, &start);
			res = ioctl(fd, BLKDISCARD, param);
			clock_gettime(CLOCK_MONOTONIC, &end);
			total_discard_time += calc_delta_sec(&start, &end);
		}
		if (res < 0) {
			log_errno("Failed to issue discard ioctl");
			goto cleanup;
		}

		/* Read data back */
		res =
				read_verify_zeros(fd, partition_size, &zeros_read_time, provision_type);
		if (res != 0)
			goto cleanup;

		bytes_discard += partition_size;

		if ((loop_count % 50) == 0) {
			FV_LOGI("Discard test iteration %u/%u (%.2f%%)", loop_count, iterations,
							loop_count / (iterations / 100.0));
			FV_LOGI("MBPS Discard:%f Write:%f readData:%f Read after Discard:%f",
							compute_mpbs(total_discard_time, bytes_discard),
							compute_mpbs(total_write_time, bytes_discard),
							compute_mpbs(pattern_read_time, bytes_discard),
							compute_mpbs(zeros_read_time, bytes_discard));
		}
	}

	if (selinux_status == 1)
		setenforce(1);

	result = 0;

cleanup:
	results[0].value = loop_count;
	results[1].value = (bytes_discard / 1024 / 1024);
	results[2].value = compute_mpbs(total_discard_time, bytes_discard);
	results[3].value = compute_mpbs(total_write_time, bytes_discard);
	results[4].value = compute_mpbs(pattern_read_time, bytes_discard);
	results[5].value = compute_mpbs(zeros_read_time, bytes_discard);
	results[6].value = used_regular_discard;
	close(fd);

	return result;
}

void discard_run(struct fv_testcase_data *tdata)
{
	int i;
	int res;
	struct discard_data *data = (struct discard_data *)tdata;
	struct fv_test_result *results = data->results;
	char pass;
	const char *product_model;

	/*XBL and SBL not there on LC devices, don't run this test. */
	product_model = device_properties_get_product_model();
	if ((strcmp(product_model, "bubs") == 0 ||
       strcmp(product_model, "trogdor") == 0 ||
       strcmp(product_model, "herobrine") == 0 ||
       strcmp(product_model, "piglin") == 0 ||
       strcmp(product_model, "senor") == 0 ||
       strcmp(product_model, "sdx75") == 0 ||
       strcmp(product_model, "sdx85") == 0 ||
       strcmp(product_model, "Dialga") == 0) &&
			(results[0].id == TEST_ID_DISCARD_QBOOT)) {
		FV_LOGI("XBL and SBL not there for %s, skipping the test", product_model);

		for (i = 0; i < DISCARD_NUM_RESULTS; i++)
			results[i].pass = 2;
		results[0].stdev = 0;
		results[0].num_samples = 0;
	} else if (get_device_type() == BOOTDEVICE_NVME) {
		FV_LOGI("Discard test not applicable for NVMe, skipping the test %d", 0);

		for (i = 0; i < DISCARD_NUM_RESULTS; i++)
			results[i].pass = 2;
		results[0].stdev = 0;
		results[0].num_samples = 0;
	} else /* The target should support discard, run the test. */
	{
		for (i = 0; i < DISCARD_NUM_RESULTS; i++)
			results[i].test_ran = 1;

		res = discard_core_test(data->iterations, data->path, results);

		pass = (res == 0) ? 1 : 0;
		for (i = 0; i < DISCARD_NUM_RESULTS; i++) {
			results[i].pass = pass;
			results[i].stdev = 0;
			results[i].num_samples = 1;
		}
	}
}

struct fv_test_result *discard_get_results(struct fv_testcase_data *tdata,
					   int *count)
{
	struct discard_data *data = (struct discard_data *)tdata;
	struct fv_test_result *results = data->results;

	*count = DISCARD_NUM_RESULTS;

	return results;
}

void discard_destroy(struct fv_testcase_data *data)
{
	/* nothing allocated at init, noting to free. */
	(void)data;
}

struct fv_testcase_data *discard_init_generic(struct discard_data *data)
{
	int i;
	struct fv_test_result *results;

	results = data->results;
	data->tdata.run = discard_run;
	data->tdata.get_results = discard_get_results;
	data->tdata.destroy = discard_destroy;

	for (i = 0; i < DISCARD_NUM_RESULTS; i++) {
		results[i].result_id = i + 1;
		results[i].test_ran = 0;
		results[i].max = 0;
		results[i].value = -1;
		results[i].stdev = 0;
		results[i].num_samples = 0;
		results[i].pass = 0;
		results[i].duration_sec = 0;
	}

	return &data->tdata;
}

struct fv_testcase_data *discard_qboot_init(void)
{
	int i;
	struct discard_data *data;
	struct fv_test_result *results;
	struct stat statval;

	data = &discard_qboot_data_inst;
	results = data->results;
	data->iterations = DISCARD_NUM_ITERATIONS_ENHANCED;

	if (stat(PARTITION_BY_NAME_PATH, &statval) == 0) {
		data->path[0] = PARTITION_BY_NAME_PATH "xblbak";
		data->path[1] = PARTITION_BY_NAME_PATH "sbl1bak";
		data->path[2] = PARTITION_BY_NAME_PATH "xbl_b";
		data->path[3] = NULL;
	} else {
		data->path[0] = PARTITION_BY_PART_LABEL "xblbak";
		data->path[1] = PARTITION_BY_PART_LABEL "sbl1bak";
		data->path[2] = PARTITION_BY_PART_LABEL "xbl_b";
		data->path[3] = NULL;
	}

	for (i = 0; i < DISCARD_NUM_RESULTS; i++) {
		results[i].version = "1.1";
		results[i].description = "Discard QBOOT test";
		results[i].id = TEST_ID_DISCARD_QBOOT;
		results[i].min = 0;
		results[i].value = -1;
		results[i].stdev = 0;
		results[i].pass = 0;
		results[i].duration_sec = 0;
	}

	results[0].description = "Number of discard ioctl issued on qboot";
	results[0].units = "Count";
	results[0].min = DISCARD_NUM_ITERATIONS_ENHANCED;

	results[1].description = "Number of Megabytes discarded on qboot";
	results[1].units = "MBytes";
	results[1].min = 4;

	results[2].description = "Throughput of the discard operation on qboot";
	results[2].units = "MBps";
	results[2].min = 4.0;

	results[3].description = "Throughput of the write operation on qboot";
	results[3].units = "MBps";
	results[3].min = 1.0;

	results[4].description =
			"Throughput of the read after write operation on qboot";
	results[4].units = "MBps";
	results[4].min = 4.0;

	results[5].description =
			"Throughput of the read after discard operation on qboot";
	results[5].units = "MBps";
	results[5].min = 4.0;

	results[6].description = "Number of times plain discard IOCTL was used on qboot. Non zero means Secure Discard failed";
	results[6].units = "MBps";
	results[6].min = 0;

	return discard_init_generic(data);
}

struct fv_testcase_data *discard_fsg_init(void)
{
	int i;
	struct discard_data *data;
	struct fv_test_result *results;
	struct stat statval;

	data = &discard_fsg_data_inst;
	results = data->results;
	data->iterations = DISCARD_NUM_ITERATIONS_REGULAR;

	if (get_platform() == FV_LINUX_CHROME) {
		FV_LOGI("Setting %s to RW", "mmcblk1boot0");
		system("echo 0 > /sys/block/mmcblk1boot0/force_ro");
		system("dd if=/var/lib/rmtfs/boot/modem_fsg of=/dev/mmcblk1boot0 bs=512 count=1707");
	}

	if (stat(PARTITION_BY_NAME_PATH, &statval) == 0) {
		data->path[0] = PARTITION_BY_NAME_PATH "fsg";
		data->path[1] = PARTITION_BY_NAME_PATH "boot_b";
		data->path[2] = NULL;
		data->path[3] = NULL;
	} else if (stat("/dev/mmcblk1boot0", &statval) == 0)
		data->path[0] = "/dev/mmcblk1boot0";
	else {
		data->path[0] = PARTITION_BY_PART_LABEL "fsg";
		data->path[1] = PARTITION_BY_PART_LABEL "boot_b";
		if (get_platform() == FV_LINUX_QLI) {
			data->path[2] = PARTITION_BY_PART_LABEL "hyp_b";
			data->path[3] = PARTITION_BY_PART_LABEL "uefi_b";
		} else {
			data->path[2] = NULL;
			data->path[3] = NULL;
		}
	}

	for (i = 0; i < DISCARD_NUM_RESULTS; i++) {
		results[i].version = "1.1";
		results[i].description = "Discard FSG test";
		results[i].id = TEST_ID_DISCARD_FSG;
		results[i].min = 0;
		results[i].value = -1;
		results[i].stdev = 0;
		results[i].pass = 0;
		results[i].duration_sec = 0;
	}

	results[0].description = "Number of discard ioctl issued on fsg";
	results[0].units = "Count";
	results[0].min = DISCARD_NUM_ITERATIONS_REGULAR;

	results[1].description = "Number of Megabytes discarded on fsg";
	results[1].units = "MBytes";
	results[1].min = 4;

	results[2].description = "Throughput of the discard operation on fsg";
	results[2].units = "MBps";
	results[2].min = 4.0;

	results[3].description = "Throughput of the write operation on fsg";
	results[3].units = "MBps";
	results[3].min = 1.0;

	results[4].description =
			"Throughput of the read after write operation on fsg";
	results[4].units = "MBps";
	results[4].min = 4.0;

	results[5].description =
			"Throughput of the read after discard operation on fsg";
	results[5].units = "MBps";
	results[5].min = 4.0;

	results[6].description = "Number of times plain discard IOCTL was used on fsg. Non zero means Secure Discard failed";
	results[6].units = "MBps";
	results[6].min = 0;

	return discard_init_generic(data);
}
