/*
 * Copyright (c) 2016-2020 Qualcomm Technologies, Inc.  All Rights Reserved.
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
 * 2020-10-06   wek   Add method to get the write booster size.
 * 2016-06-15   wek   Add methods to get different device properties.
 * 2016-06-10   wek   Make simple fast random functions available.
 * 2016-06-09   wek   Basic implementation to get UFS Clock gating status.
 * 2016-06-09   wek   Enable getting the runtime status for UFS.
 * 2016-06-09   wek   Read the available space from disk for max file size.
 * 2016-06-08   wek   Lay down a function to get the UFS speed.
 * 2016-06-03   wek   Yet another test framework.
 *
 * ===========================================================================
 */

#ifndef __FV_FRAME_H__
#define __FV_FRAME_H__

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include <unistd.h>
#include "fv_comdef.h"

#define ALIGNMENT_SIZE 4096
#define PARTITION_BY_NAME_LENGTH 64
#define DISK_PATH_LENGTH 64
const char *fv_workdir(void);

#define PARTITION_BY_NAME_PATH "/dev/block/bootdevice/by-name/"
#define PARTITION_BY_NAME_PATH_NVME "/dev/block/by-name/"
#define PARTITION_BY_PART_LABEL "/dev/disk/by-partlabel/"
#define SYS_BLOCK_PATH "/sys/block/"
#ifdef __ANDROID__
#define DEV_DISK_PATH "/dev/block/"
#elif __gnu_linux__ /* Not android, LE device*/
#define DEV_DISK_PATH "/dev/"
#endif

/* Returns the path to a file to read/write. */
const char *fv_workfile(void);
/* Available space in the file system. */
off64_t fv_available_space_bytes(void);

/* To be called on error to print the errno with error string.
 *
 * @param error message to print.
 */
void log_errno(const char *message);

/* Get the clock rate as level. 0 is the lowest level, 1 typically the
 * highest
 */
int get_clk_rate(void);

/* Get the runtime status, if suspended or active. */
int get_runtime_status(void);

/* Return if clock is turned on or off. */
int get_clk_status(void);

/* Generate a 31 bit new random number based on a given seed.
 *
 * @param seed  Seed for the random number. The value of the seed is kept by
 *              the caller to allow the same sequence to be generated on
 *              concurrent scenarios.
 */
uint32_t fast_rand32(uint32_t *seed);

/* Generate a 64 bit new random number based on a given seed.
 *
 * @param seed  Seed for the random number. The value of the seed is kept by
 *              the caller to allow the same sequence to be generated on
 *              concurrent scenarios.
 */
uint64_t fast_rand64(uint64_t *seed);

/* Return the time in seconds between start and end */
double calc_delta_sec(const struct timespec *start, const struct timespec *end);

/* Gets a pre-generated 4MB size random pattern buffer. */
const void *get_4MB_pattern(void);

/* Gets a 4MB size scratch buffer. */
void *get_4MB_scratch_buffer(void);

enum bootdevice_type {
	BOOTDEVICE_UNKNOWN, /* Temporary, to know we need to probe. */
	BOOTDEVICE_UFS,
	BOOTDEVICE_EMMC,
	BOOTDEVICE_NVME,
	BOOTDEVICE_SIMULATED,
	BOOTDEVICE_MAX, /* Max value of ENUM, always at the end.*/
};

/* Gets the boot device type. */
enum bootdevice_type get_device_type(void);

/* Returns 0 if RPMB is provisioned, -1 if not. */
int rpmb_check_provisioned(void);

/* Provision a test key to RPMB. return 0 on success, -1 on error. */
int rpmb_provision_test_key(void);

/* Try the different options for the sample app, searching for a valid
 * and working version.
 */
int rpmb_search_sample_app(void);

/* Run the RPMB Sample app to do some IO operations. */
int rpmb_run_sample_app(void);

/* Initialize the structure to hold device properties (getprop).
 * Must be called before any device_properties_* functions.
 */
int device_properties_init(void);

/* Get the string for the boot device.
 *
 * Returns the boot device, e.g "624000.ufshc".
 *
 * @return Returns null terminated string with boot device.
 */
const char *device_properties_get_bootdevice(void);

/* Get a string of the device serial number */
const char *device_properties_get_serialno(void);

/* Get a string of the device product model */
const char *device_properties_get_product_model(void);

/* Get a string of the device build description */
const char *device_properties_get_build_description(void);

/* Get a string of the device uname -a command */
const char *device_properties_get_uname(void);

/* Get if any errors have happend on the device. */
int device_get_flash_errors(void);

/* Get the write booster available buffer 10=100% available 0=WB Buffer completely filled. */
int get_flash_write_booster_buffer_wb_avail(void);

/* Get the write booster shared allocation units in KB. */
int get_flash_write_booster_shared_alloc_units(void);

/* Get the write booster current buffer size in kilo bytes */
int64 get_flash_write_booster_buffer_curr_size_kb(void);

/* Get the write booster flush status */
int get_flash_write_booster_buffer_status(void);

/* Get the write booster life consumed */
int get_flash_write_booster_life_consumed(void);

/* Get the number of PA, DL and DME errors from UFS driver */
int device_get_flash_error_cnt(uint64 *pa_err_cnt, uint64 *dl_err_cnt,
                               uint64 *dme_err_cnt);

/* Get the PHY BER threshold exceeded from UFS driver */
int device_get_flash_ber_exceeded(uint8 *ber_th_exceeded);

/* Read the UFS error history. */
int device_read_err_hist(void);

/* Read PA_TFS_FECErrorCount after each test for both local and peer ends. */
int device_get_pa_tfs_fec_error_count(uint64 *local_fec_err_cnt,
                                      uint64 *peer_fec_err_cnt);

/* Reads the data in the given path into the buffer. */
int read_file(const char *path, char *buffer, size_t size);

/* Writes the data in the buffer to the given path. */
int write_file(const char *path, char *buffer, size_t size);

/* Writes the data to the given path, and confirms the data is written successfully */
int write_file_and_verify(const char *path, char *data, size_t size);

/* Checks the list of paths for a valid/existent entry.
 *
 * return The index for the first valid entry, -1 if non are found or error.
 */
int find_first_valid_entry(const char *path_list[], int num_paths);

/* Check if clock scale is supported on target*/
int check_clkscale_support(void);

/* Check if clock gating is supported on target*/
int check_clkgate_support(void);

/* Check if runtime suspend/resume operation is supported on target*/
int check_runtime_pm_enable(void);

enum fv_platform_t {
	FV_LINUX_ALL,    /* Run all the test cases */
	FV_LINUX_CHROME, /* Linux Chrome does not support Clock scaling or RPMB */
	FV_LINUX_QLI,    /* QLI Targets */
	FV_PLATFORM_MAX,
};

/* Set architecture */
void set_platform(enum fv_platform_t platform);

/*get architecture */
enum fv_platform_t get_platform(void);

#endif /* __FV_FRAME_H__ */
