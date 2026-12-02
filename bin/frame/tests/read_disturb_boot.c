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
2016-07-13   wek   Add test case to re-read the Linux boot partition.
2016-06-21   wek   Read the xbl partition many times to check read disturb

===========================================================================*/


#include <fcntl.h>
#include <linux/fs.h>
#include <malloc.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "fv_tests.h"
#include "fv_frame.h"
#include "fv_log.h"
#include "io_sum.h"

#define READ_BOOT_NUM_RESULTS 3
#define READ_BOOT_NUM_ITERATIONS 100000
#define MAX_BOOT_SIZE  (16 * 1024 * 1024)

#define NUM_PATHS_TO_CHECK  3


struct read_boot_data
{
  struct fv_testcase_data tdata;
  /* Any private data may follow. */
  const char *path[NUM_PATHS_TO_CHECK]; /* path to the partition to read. */
  struct fv_test_result results[READ_BOOT_NUM_RESULTS];
};

struct read_boot_data read_qboot_data_inst;
struct read_boot_data read_lboot_data_inst;

int read_boot_core_test(struct fv_test_result *results, const char *path[])
{
  int fd, result = -1, res, i;
  unsigned char* buffer = NULL;
  unsigned char* orig_data = NULL;
  unsigned long numblocks;
  uint32 loop_count = 0;
  float bytes_read = 0;
  int boot_size;
  double total_read_time = 0;

  for (i = 0; i < NUM_PATHS_TO_CHECK; i++)
  {
    if (path[i] == NULL)
      continue;

    fd = open(path[i], (O_DIRECT | O_RDWR), 0666);
    if (fd < 0)
    {
      FV_LOGD("Could not open file %s for read disturb test, trying next option", path[i]);
    }
    else
    {
      FV_LOGI("Successfully open %s for read_disturb test.", path[i]);
      break;
    }
  }
  if (fd < 0)
  {
    FV_LOGE("No partitions were found in for read_disturb test, this build changed partition names %d.", NUM_PATHS_TO_CHECK);
    goto cleanup;
  }

  res = ioctl(fd, BLKGETSIZE, &numblocks);
  if (res < 0)
  {
    log_errno("Failed to get partition size");
    goto cleanup;
  }

  FV_LOGI("Size of the boot partition in bytes %lu", numblocks * 512);
  if (numblocks > MAX_BOOT_SIZE / 512)
  {
    FV_LOGI("boot Partition is too large, making it %uMB",
            MAX_BOOT_SIZE / 1024 / 1024);
    numblocks = MAX_BOOT_SIZE / 512;
  }
  boot_size = numblocks * 512;

  buffer = memalign(ALIGNMENT_SIZE, boot_size);
  if (buffer == NULL)
  {
    FV_LOGE("Failed to allocate %d bytes for read disturb boot", boot_size);
    goto cleanup;
  }
  orig_data = memalign(ALIGNMENT_SIZE, boot_size);
  if (orig_data == NULL)
  {
    FV_LOGE("Failed to allocate 2x %d bytes for read disturb boot", boot_size);
    goto cleanup;
  }

  res = storage_read (fd, orig_data, boot_size);
  if (res != boot_size)
  {
    FV_LOGE("Couldn't read Boot original data %d, %d.", res, boot_size);
    goto cleanup;
  }

  /* Verify the "randomness" of boot (xbl/sbl) image. */
  {
    unsigned int count_ff = 0;
    unsigned int count_00 = 0;
    unsigned int count = 0;
    int i;
    for (i = 0; i < boot_size; i++)
    {
      if (orig_data[i] == 0xFF)
        count_ff++;
      else if (orig_data[i] == 0x00)
        count_00++;
      else
        count++;
    }

    if (count_ff == 0 || count_00 == 0 || count == 0)
    {
      FV_LOGE("Boot data not random, count0xFF %u count0x00 %u others %u",
              count_ff, count_00, count);
      goto cleanup;
    }
  }

  for (loop_count = 0; loop_count < READ_BOOT_NUM_ITERATIONS; loop_count++)
  {
    struct timespec end, start;
    lseek (fd, 0, SEEK_SET);
    result = clock_gettime(CLOCK_MONOTONIC, &start);
    res = storage_read (fd, buffer, boot_size);
    result = clock_gettime(CLOCK_MONOTONIC, &end);
    total_read_time += calc_delta_sec(&start, &end);
    if (res != boot_size)
    {
      FV_LOGE("Couldn't read Boot data %d, %d, %d.",
              res, boot_size, loop_count);
      goto cleanup;
    }

    bytes_read += boot_size;
    if (memcmp (buffer, orig_data, boot_size) != 0)
    {
      FV_LOGE("Data read back didn't match %d, %d.", boot_size, loop_count);
      goto cleanup;
    }

    if ((loop_count % 1000) == 0)
    {
      FV_LOGI("Read Disturb boot iteration %u/%u (%.2f%%)", loop_count,
              READ_BOOT_NUM_ITERATIONS,
              loop_count/(READ_BOOT_NUM_ITERATIONS/100.0));
    }
  }

  result = 0;

cleanup:
  results[0].value = loop_count;
  results[1].value = (bytes_read / 1024 / 1024);
  if (total_read_time > 0)
    results[2].value = (bytes_read / total_read_time) / (1000.0 * 1000.0);
  else
    results[2].value = 0;

  free(buffer);
  free(orig_data);
  close (fd);
  return result;
}


void read_boot_run (struct fv_testcase_data *tdata)
{
  int i;
  int res;
  struct read_boot_data *data = (struct read_boot_data *) tdata;
  struct fv_test_result *results = data->results;
  char pass;
  const char *product_model;

  /*XBL and SBL not there on LC devices, don't run this test. */
  product_model = device_properties_get_product_model();
  if ((strcmp(product_model, "bubs") == 0 ||
      strcmp(product_model, "trogdor") == 0 ||
      strcmp(product_model, "herobrine") == 0 ||
      strcmp(product_model, "senor") == 0 ||
      strcmp(product_model, "piglin") == 0) && (results[0].id == TEST_ID_READ_DISTURB_QBOOT))
  {
    FV_LOGI ("XBL and SBL not there for %s, skipping the test", product_model);

    for(i = 0; i < READ_BOOT_NUM_RESULTS; i++)
      results[i].pass = 2;
    results[0].stdev = 0;
    results[0].num_samples = 0;
  }
  else
  {
    for(i = 0; i < READ_BOOT_NUM_RESULTS; i++)
      results[i].test_ran = 1;

    res = read_boot_core_test(results, data->path);

    pass = (res == 0) ? 1 : 0;
    for(i = 0; i < READ_BOOT_NUM_RESULTS; i++)
      results[i].pass = pass;

    results[0].stdev = 0;
    results[0].num_samples = 1;

    results[1].stdev = 0;
    results[1].num_samples = 1;

    results[2].stdev = 0;
    results[2].num_samples = 1;
 }
}

struct fv_test_result *read_boot_get_results(struct fv_testcase_data *tdata, int *count)
{
  struct read_boot_data *data = (struct read_boot_data *) tdata;
  struct fv_test_result *results = data->results;

  *count = READ_BOOT_NUM_RESULTS;

  return results;
}

void read_boot_destroy(struct fv_testcase_data *data)
{
  /* nothing allocated at init, noting to free. */
  (void) data;
}

struct fv_testcase_data *read_boot_init_generic(struct read_boot_data *data)
{
  int i;
  struct fv_test_result *results;

  results = data->results;
  data->tdata.run = read_boot_run;
  data->tdata.get_results = read_boot_get_results;
  data->tdata.destroy = read_boot_destroy;

  for(i = 0; i < READ_BOOT_NUM_RESULTS; i++)
  {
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


struct fv_testcase_data *read_qboot_init(void)
{
  struct read_boot_data *data;
  struct fv_test_result *results;
  int i;
  struct stat statval;

  data = &read_qboot_data_inst;
  results = data->results;

  if (stat(PARTITION_BY_NAME_PATH, &statval) == 0) {
     data->path[0] = PARTITION_BY_NAME_PATH"xbl";
     data->path[1] = PARTITION_BY_NAME_PATH"sbl1";
     data->path[2] = PARTITION_BY_NAME_PATH"xbl_a";
  }
  else {
     data->path[0] = PARTITION_BY_PART_LABEL"xbl";
     data->path[1] = PARTITION_BY_PART_LABEL"sbl1";
     data->path[2] = PARTITION_BY_PART_LABEL"xbl_a";
  }

  for(i = 0; i < READ_BOOT_NUM_RESULTS; i++)
  {
    results[i].version = "1.1";
    results[i].id = TEST_ID_READ_DISTURB_QBOOT;
    results[i].result_id = i + 1;
  }

  results[0].description = "Number of times the SBL partition was read";
  results[0].units = "iterations";
  results[0].min = READ_BOOT_NUM_ITERATIONS;

  results[1].description = "Total number of MBytes read from SBL partition";
  results[1].units = "MBytes";
  results[1].min = (READ_BOOT_NUM_ITERATIONS * 4096.0) / 1024.0 / 1024.0;

  results[2].description = "Average read MBps for re-read SBL";
  results[2].units = "MBps";
  results[2].min = 1.0;

  return read_boot_init_generic(data);
}


struct fv_testcase_data *read_lboot_init(void)
{
  struct read_boot_data *data;
  struct fv_test_result *results;
  int i;
  struct stat statval;

  data = &read_lboot_data_inst;
  results = data->results;

  if (stat(PARTITION_BY_NAME_PATH, &statval) == 0) {
     data->path[0] = PARTITION_BY_NAME_PATH"boot";
     data->path[1] = PARTITION_BY_NAME_PATH"boot_a";
     data->path[2] = NULL;
  } else if (stat("/dev/mmcblk1p2", &statval) ==0) {
	  if(stat("/dev/mmcblk1p4", &statval) == 0) {
	     data->path[0] = "/dev/mmcblk1p2";
	     data->path[1] = "/dev/mmcblk1p4";
	     data->path[2] = NULL;
	  }
  }
  else {
     data->path[0] = PARTITION_BY_PART_LABEL"boot";
     data->path[1] = PARTITION_BY_PART_LABEL"boot_a";
     if (get_platform() == FV_LINUX_QLI)
	 data->path[2] = PARTITION_BY_PART_LABEL"efi";
     else
	 data->path[2] = NULL;
  }

  for(i = 0; i < READ_BOOT_NUM_RESULTS; i++)
  {
    results[i].version = "1.1";
    results[i].id = TEST_ID_READ_DISTURB_LBOOT;
    results[i].result_id = i + 1;
  }

  results[0].description = "Number of times the Linux boot partition was read";
  results[0].units = "iterations";
  results[0].min = READ_BOOT_NUM_ITERATIONS;

  results[1].description = "Total number of MBytes read from linux boot partition";
  results[1].units = "MBytes";
  results[1].min = (READ_BOOT_NUM_ITERATIONS * 4096.0) / 1024.0 / 1024.0;

  results[2].description = "Average read MBps for re-read linux boot";
  results[2].units = "MBps";
  results[2].min = 1.0;

  return read_boot_init_generic(data);
}
