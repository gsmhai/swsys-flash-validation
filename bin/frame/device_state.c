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
 * 2020-10-09   wek   Remove unused functions to get list of clock rates.
 * 2020-10-06   wek   Add method to get the write booster size.
 * 2017-08-11   wek   Add support for different paths for QSEE sample client.
 * 2016-06-15   wek   Add methods to get different device properties.
 * 2016-06-14   wek   Have a different flow for UFS vs Simulated device types.
 * 2016-06-14   wek   Move device specific functions to the device file.
 * 2016-06-13   wek   Functions to retrieve boot device.
 *
 * ===========================================================================
 */

#include <fcntl.h>
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/sysmacros.h>
#include <dirent.h>
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h> // Added for usleep
#include <pthread.h>

#include "fv_frame.h"
#include "fv_comdef.h"
#include "fv_log.h"
#include "device_state_ufs.h"
#include "device_state_sd.h"
#include "device_state_nvme.h"

#define DEVICE_BOOTDEVICE_SIZE 64
#define DEVICE_SERIALNO_SIZE 64
#define DEVICE_PRODUCT_MODEL_SIZE 64
#define DEVICE_BUILD_DESCRIPTION_SIZE 128
#define DEVICE_UNAME_SIZE 256 /* Measured at 100 bytes */
#define PROC_CMDLINE_SIZE 2048

#define BUILD_PROP_FILE "/build.prop"
struct device_properties {
	char bootdevice[DEVICE_BOOTDEVICE_SIZE];
	char serialno[DEVICE_SERIALNO_SIZE];
	char product_model[DEVICE_PRODUCT_MODEL_SIZE];
	char build_description[DEVICE_BUILD_DESCRIPTION_SIZE];
	char uname[DEVICE_UNAME_SIZE];
};

static struct device_properties device_prop;

static bool is_device_emmc(char *name)
{
	char cmd[128] = {0};
	char buff[16] = {0};
	FILE *fp;

	snprintf(cmd, sizeof(cmd),
           "cat /sys/bus/platform/devices/%s/mmc_host/mmc*/mmc*/type", name);
	fp = popen(cmd, "r");
	if (!fp) {
		log_errno("Failed to determine the device type");
		return false;
	}

	while (fgets(buff, sizeof(buff), fp)) {
		if (strcasestr(buff, "mmc")) {
			FV_LOGD("%s is an eMMC device", name);
			pclose(fp);
			return true;
		}
	}

	pclose(fp);
	FV_LOGD("%s is NOT an eMMC device", name);
	return false;
}

static bool get_bootdevice_from_label(const char *label, int *bootdevice)
{
	char link_path[256];
	char target[4096];
	ssize_t len;

	snprintf(link_path, sizeof(link_path), "/dev/disk/by-partlabel/%s", label);

	len = readlink(link_path, target, sizeof(target) - 1);
	if (len == -1) {
		return false;
	}
	target[len] = '\0';

	if (strstr(target, "mmcblk")) {
		FV_LOGD("Boot device (%s) resolved to EMMC %s", label, " ");
		*bootdevice = BOOTDEVICE_EMMC;
		return true;
	}
	if (strstr(target, "sd")) {
		FV_LOGD("Boot device (%s) resolved to UFS %s", label, " ");
		*bootdevice = BOOTDEVICE_UFS;
		return true;
	}
	if (strstr(target, "nvme")) {
		FV_LOGD("Boot device (%s) resolved to NVMe %s", label, " ");
		*bootdevice = BOOTDEVICE_NVME;
		return true;
	}
	return false;
}

static enum bootdevice_type get_bootdevice_type(void)
{
	DIR *soc;
	struct dirent *dir;
	int size = DEVICE_BOOTDEVICE_SIZE;
	int bootdevice = -1;

	/* Try primary "system" label */
	if (!get_bootdevice_from_label("system", &bootdevice)) {
		/* Fallback to "rootfs" label */
		if (!get_bootdevice_from_label("rootfs", &bootdevice)) {
			FV_LOGE("Boot device not found %s", " ");
			bootdevice = -1;
			goto out;
		}
	}

	/* NVMe devices live under /sys/class/nvme/, not /sys/bus/platform/devices.
	 * Route through flash_nvme_get_controller() so controller selection has a
	 * single source of truth. */
	if (bootdevice == BOOTDEVICE_NVME) {
		const char *nvme_ctrl = flash_nvme_get_controller();
		if (nvme_ctrl != NULL) {
			strncpy(device_prop.bootdevice, nvme_ctrl, size - 1);
			device_prop.bootdevice[size - 1] = '\0';
			FV_LOGD("NVMe device: %s", nvme_ctrl);
		} else {
			FV_LOGE("Failed to find a valid NVMe controller %d", 0);
			bootdevice = -1;
		}
		goto out;
	}

	soc = opendir("/sys/bus/platform/devices");
	if (!soc) {
		FV_LOGE("Failed to open soc directory, error=%d", errno);
		bootdevice = -1;
		goto out;
	}

	while ((dir = readdir(soc)) != NULL) {
		if ((bootdevice == BOOTDEVICE_UFS) && !!(strstr(dir->d_name, "ufs"))) {
			strncpy(device_prop.bootdevice, dir->d_name, size);
			FV_LOGD("UFSHC device: %s\n", dir->d_name);
			break;
		}
		if ((bootdevice == BOOTDEVICE_EMMC) &&
				(!!(strstr(dir->d_name, "mmc")) || !!(strstr(dir->d_name, "sdhci")))) {
			if (is_device_emmc(dir->d_name)) {
				strncpy(device_prop.bootdevice, dir->d_name, size);
				FV_LOGD("SDHCI device: %s\n", dir->d_name);
				break;
			}
		}
	}

	closedir(soc);

out:
	return bootdevice;
}

int read_file(const char *path, char *buffer, size_t size)
{
	int fd;
	int result;
	size_t len;

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		log_errno("Failed to open");
		FV_LOGW("Failed to open file %s", path);
		return -1;
	}

	result = read(fd, buffer, size);
	close(fd);

	if (result <= 0) {
		log_errno("Failed to read file");
		FV_LOGW("Failed to read from %s", path);
		return -1;
	}

	len = strlen(buffer);
	if (len >= size)
		len = size;

	/* Remove the new line at the end. */
	if (len > 0 && buffer[len - 1] == '\n')
		buffer[len - 1] = '\0';

	return len;
}

int write_file(const char *path, char *buffer, size_t size)
{
	int fd;
	int result;

	fd = open(path, O_WRONLY);
	if (fd < 0) {
		log_errno("Failed to open");
		FV_LOGI("Failed to open file %s", path);
		return -1;
	}

	result = write(fd, buffer, size);
	close(fd);

	if (result <= 0) {
		log_errno("Failed to write file");
		FV_LOGW("Failed to write to %s", path);
	}

	return result;
}

int write_file_and_verify(const char *path, char *data, size_t size)
{
	int result = 0;
	char *buffer;

	buffer = calloc(size, 1);
	if (buffer == NULL) {
		FV_LOGE("Can't allocate memory for read buffer %d", 0);
		return -1;
	}

	result = write_file(path, data, size);
	if (result < 0) {
		FV_LOGE("Failed to write data to file %d", result);
		result = -1;
		goto cleanup;
	}

	result = read_file(path, buffer, size);
	if (result < 0) {
		FV_LOGE("Failed to read data from file %d", result);
		result = -1;
		goto cleanup;
	}

	/* Check if what we read matches what we wrote. */
	result = memcmp(buffer, data, size);
	if (result != 0) {
		FV_LOGE("Data read is different from written data %d", result);
		result = -1;
		goto cleanup;
	}

cleanup:
	free(buffer);
	return result;
}

int find_first_valid_entry(const char *path_list[], int num_paths)
{
	int i, fd;

	for (i = 0; i < num_paths; i++) {
		fd = open(path_list[i], O_RDONLY);
		if (fd > 0) {
			FV_LOGI("Found valid path %s", path_list[i]);
			close(fd);
			return i;
		}
	}
	return -1;
}

int device_properties_init_prop(const char *prop_str, char *out, size_t size)
{
	FILE *fp;
	int result = 0;
	size_t len;
	char *command;

	len = strlen(prop_str) + 1 + 8; /* +1 for NULL character, +8 for "getprop "*/
	command = malloc(len);
	if (command == NULL) {
		FV_LOGE("Failed to allocate memory for getprop %s", prop_str);
		return -1;
	}

	switch (get_platform()) {
	case FV_LINUX_CHROME:
	case FV_LINUX_QLI:
		snprintf(command, len, "%s", prop_str);
		break;
	default:
		snprintf(command, len, "getprop %s", prop_str);
	}

	FV_LOGD("Running command %s", command);

	fp = popen(command, "r");
	if (fp == NULL) {
		FV_LOGE("Failed to 'getprop %s'", prop_str);
		log_errno("Failed to popen getprop, print errno");
		free(command);
		return -1;
	}

	if (fgets(out, size, fp) == NULL) {
		strncpy(out, "unknown, getprop mismatch", size);
		result = -1;
	}

	len = strlen(out);
	/* Remove the new line at the end. */
	if (len > 0 && out[len - 1] == '\n')
		out[len - 1] = '\0';

	pclose(fp);
	free(command);
	return result;
}

int device_properties_init_prop_LC(const char *prop_str, char *out,
					size_t size)
{
	int result = 0, cnt = 0;
	char cmdline_path[] = "/etc/lsb-release";
	char cmdline[PROC_CMDLINE_SIZE];
	char *st;

	result = read_file(cmdline_path, cmdline, sizeof(cmdline));
	if (result <= 0) {
		FV_LOGE("Unable to read file data from %s", cmdline_path);
		result = -1;
		strncpy(out, "unknown-getfail", size);
		goto cleanup;
	}

	st = strstr(cmdline, prop_str);
	if (st == NULL) {
		FV_LOGE("Unable to find %s in %s", prop_str, cmdline_path);
		strncpy(out, "unknown-notfound", size);
		result = -1;
		goto cleanup;
	}

	st = st + strlen(prop_str) + 1; //+ 1 to remove '='

	while (st[cnt] != '\0') {
		if (st[cnt] == '\n')
			break;
		cnt++;
	}

	st[cnt] = '\0';

	strncpy(out, st, size);

cleanup:
	return result;
}

int device_properties_init_uname(void)
{
	FILE *fp;
	int result = 0;

	fp = popen("uname -a", "r");
	if (fp == NULL) {
		log_errno("Failed to popen uname -a");
		return -1;
	}

	if (fgets(device_prop.uname, DEVICE_UNAME_SIZE, fp) == NULL) {
		strncpy(device_prop.uname, "unknown", DEVICE_UNAME_SIZE);
		result = -1;
	}
	pclose(fp);
	return result;
}

/*
 * This function uses values from /proc/cmdline to get information that are not
 * directly available using getprop
 */
int device_properties_init_prop_proc(const char *prop_str, char *out,
					 size_t size)
{
	int result = 0, cnt = 0;
	char cmdline_path[] = "/proc/cmdline";
	char cmdline[PROC_CMDLINE_SIZE];
	char *st;

	result = read_file(cmdline_path, cmdline, sizeof(cmdline));
	if (result <= 0) {
		FV_LOGE("Unable to read file data from %s", cmdline_path);
		result = -1;
		strncpy(out, "unknown-getfail", size);
		goto out;
	}

	st = strstr(cmdline, prop_str);
	if (st == NULL) {
		FV_LOGE("Unable to find %s in %s", prop_str, cmdline_path);
		strncpy(out, "unknown-notfound", size);
		result = -1;
		goto out;
	}

	st = st + strlen(prop_str) + 1; //+ 1 to remove '='

	while (st[cnt] != '\0') {
		if (st[cnt] == ' ')
			break;
		cnt++;
	}
	st[cnt] = '\0';

	strncpy(out, st, size);

out:
	return result;
}

#ifdef __ANDROID__
int device_properties_init(void)
{
	int result;

	result = 0;
	result |= device_properties_init_prop(
			"ro.boot.bootdevice", device_prop.bootdevice, DEVICE_BOOTDEVICE_SIZE);
	result |= device_properties_init_prop("ro.serialno", device_prop.serialno,
                                        DEVICE_SERIALNO_SIZE);
	result |= device_properties_init_prop(
			"ro.product.model", device_prop.product_model, DEVICE_PRODUCT_MODEL_SIZE);
	result |= device_properties_init_prop("ro.build.description",
			device_prop.build_description,
			DEVICE_BUILD_DESCRIPTION_SIZE);
	result |= device_properties_init_uname();

	return result;
}

#elif __gnu_linux__ /* Not android, LE device*/

#define TARGET_PROPERTY "VENDOR_TARGET"
static void device_properties_get_target(char *prop_str)
{
	FILE *fp;
	char *line = NULL;
	size_t len = 0;
	ssize_t read;

	fp = fopen(BUILD_PROP_FILE, "r");
	if (fp == NULL) {
		FV_LOGE("Failed to open file: %s, error=%d", BUILD_PROP_FILE, errno);
		return;
	}

	/* Read the file contents and find VENDOR_TARGET property*/
	while ((read = getline(&line, &len, fp)) != -1) {
		char *target, *t;

		if (!strstr(line, TARGET_PROPERTY))
			continue;

		target = strstr(line, "=");
		t = ++target;

		while (*t != '\n')
			t++;
		*t = '\0';
		strcpy(prop_str, target);
		break;
	}

	fclose(fp);

	if (line)
		free(line);
}

int device_properties_init(void)
{
	int result;
	int ret;

	result = 0;
	switch (get_platform()) {
	case FV_LINUX_CHROME:
		result |= device_properties_init_prop(
				"cat /sys/devices/soc0/serial_number",
				device_prop.serialno, DEVICE_SERIALNO_SIZE);
		result |= device_properties_init_prop("rootdev", device_prop.bootdevice,
                                          DEVICE_BOOTDEVICE_SIZE);
		result |= device_properties_init_prop_LC("CHROMEOS_RELEASE_BOARD",
				device_prop.product_model,
				DEVICE_PRODUCT_MODEL_SIZE);
		result |= device_properties_init_prop_LC("CHROMEOS_RELEASE_DESCRIPTION",
				device_prop.build_description,
				DEVICE_BUILD_DESCRIPTION_SIZE);
		break;

	case FV_LINUX_QLI:
		result |= device_properties_init_prop(
				"cat /sys/devices/soc0/serial_number",
				device_prop.serialno, DEVICE_SERIALNO_SIZE);
		ret = device_properties_init_prop_proc("androidboot.bootdevice",
				device_prop.bootdevice,
				DEVICE_BOOTDEVICE_SIZE);
		if (ret < 0)
			ret = get_bootdevice_type();
		result |= ret;
		result |= device_properties_init_prop("cat /sys/devices/soc0/machine",
				device_prop.product_model,
				DEVICE_PRODUCT_MODEL_SIZE);
		if (strstr(device_prop.product_model, "qcm6490"))
			strcpy(device_prop.product_model, "qcm6490");

		strcpy(device_prop.build_description, "QLI Target");
		break;

	default:
		result |= device_properties_init_prop_proc(
				"androidboot.serialno", device_prop.serialno, DEVICE_SERIALNO_SIZE);
		result |= device_properties_init_prop_proc("androidboot.bootdevice",
				device_prop.bootdevice,
				DEVICE_BOOTDEVICE_SIZE);
		result |= device_properties_init_prop("ro.product.name",
				device_prop.product_model,
				DEVICE_PRODUCT_MODEL_SIZE);

		/* Recent LE targets do not support getprop command, we can get the product details from BUILD_PROP_FILE file*/
		if (!strlen(device_prop.product_model)) {
			device_properties_get_target(device_prop.product_model);
		}

		result |= device_properties_init_prop("ro.build.version.release",
				device_prop.build_description,
				DEVICE_BUILD_DESCRIPTION_SIZE);
	}
	result |= device_properties_init_uname();

	return result;
}

#else /* Simulated Device */
int device_properties_init(void)
{
	strncpy(device_prop.bootdevice, "SIMULATED bootdevice",
					DEVICE_BOOTDEVICE_SIZE);
	strncpy(device_prop.serialno, "SIMULATED serial", DEVICE_SERIALNO_SIZE);
	strncpy(device_prop.product_model, "SIMULATED product model",
					DEVICE_PRODUCT_MODEL_SIZE);
	strncpy(device_prop.build_description, "SIMULATED build description",
					DEVICE_BUILD_DESCRIPTION_SIZE);
	strncpy(device_prop.uname, "SIMULATED uname", DEVICE_UNAME_SIZE);

	return 0;
}

#endif

/*
 * extract_nvme_ctrl_name() - derive the NVMe controller name from a device path
 *
 * Copies "nvme" and the trailing index digits from @dev_path into @ctrl_name,
 * stopping before the namespace separator, e.g. "/dev/block/nvme0n1p24" yields
 * "nvme0".
 */
static void extract_nvme_ctrl_name(const char *dev_path,
				   char *ctrl_name, size_t size)
{
	const char *p = strstr(dev_path, "nvme");
	int i = 0;

	ctrl_name[0] = '\0';
	if (!p || size < 2)
		return;

	while (i < 4 && p[i] && i < (int)(size - 1)) {
		ctrl_name[i] = p[i];
		i++;
	}

	while (p[i] >= '0' && p[i] <= '9' && i < (int)(size - 1)) {
		ctrl_name[i] = p[i];
		i++;
	}

	ctrl_name[i] = '\0';
}

/*
 * get_nvme_dev_for_workdir() - find the NVMe controller backing the CWD
 *
 * Resolves the block device backing the working directory via stat(".") and
 * the /sys/dev/block/<major>:<minor> symlink, avoiding any external tools.
 * If the backing device is a device-mapper volume, follows its sysfs slaves
 * to the underlying NVMe device.  Returns the controller name in a static
 * buffer, or NULL.
 */
static const char *get_nvme_dev_for_workdir(void)
{
	struct stat st;
	char sys_link[128];
	char link_target[256];
	int link_len;
	static char nvme_ctrl[32];
	const char *bare_dev;
	const char *last_slash;
	char slaves_path[256];
	DIR *slaves_dir;
	struct dirent *slave;

	nvme_ctrl[0] = '\0';

	if (stat(".", &st) != 0) {
		FV_LOGW("Failed to stat working directory %d", errno);
		return NULL;
	}

	snprintf(sys_link, sizeof(sys_link), "/sys/dev/block/%u:%u",
			major(st.st_dev), minor(st.st_dev));

	link_len = readlink(sys_link, link_target, sizeof(link_target) - 1);
	if (link_len < 0) {
		FV_LOGW("Failed to resolve block device %s", sys_link);
		return NULL;
	}
	link_target[link_len] = '\0';

	/* readlink yields e.g. "../../devices/.../block/nvme0n1/nvme0n1p2" or
	 * "../../devices/virtual/block/dm-0"; keep the trailing component. */
	last_slash = strrchr(link_target, '/');
	bare_dev = last_slash ? last_slash + 1 : link_target;

	FV_LOGD("Working directory block device: %s", bare_dev);

	/* Device path directly names an NVMe device. */
	if (strstr(bare_dev, "nvme") != NULL) {
		extract_nvme_ctrl_name(bare_dev, nvme_ctrl, sizeof(nvme_ctrl));
		if (nvme_ctrl[0] != '\0') {
			FV_LOGI("Detected NVMe device from working directory: %s", nvme_ctrl);
			return nvme_ctrl;
		}
	}

	/* Device-mapper volume: follow its slaves to the backing NVMe device. */
	if (strncmp(bare_dev, "dm-", 3) != 0)
		return NULL;

	snprintf(slaves_path, sizeof(slaves_path),
			"/sys/block/%s/slaves", bare_dev);
	FV_LOGD("Checking dm slaves at: %s", slaves_path);

	slaves_dir = opendir(slaves_path);
	if (!slaves_dir) {
		FV_LOGW("Failed to open dm slaves directory %s", slaves_path);
		return NULL;
	}

	while ((slave = readdir(slaves_dir)) != NULL) {
		if (strstr(slave->d_name, "nvme") == NULL)
			continue;

		extract_nvme_ctrl_name(slave->d_name, nvme_ctrl, sizeof(nvme_ctrl));
		if (nvme_ctrl[0] != '\0') {
			FV_LOGI("Detected NVMe device via dm slave %s: %s",
					slave->d_name, nvme_ctrl);
			closedir(slaves_dir);
			return nvme_ctrl;
		}
	}
	closedir(slaves_dir);

	return NULL;
}

static enum bootdevice_type bootdevice_saved_value = BOOTDEVICE_UNKNOWN;
static pthread_once_t bootdevice_once = PTHREAD_ONCE_INIT;

/*
 * detect_device_type() - resolve the boot device type (runs once)
 *
 * Detection precedence:
 *   1. androidboot.bootdevice string match (ufs / mmc / nvme / simulated).
 *   2. If the boot string is unset, probe sysfs for a present NVMe controller.
 *   3. Otherwise fall back to the block device backing the working directory.
 * The three NVMe avenues must stay mutually consistent as detection evolves.
 */
static void detect_device_type(void)
{
	const char *bootdev = device_properties_get_bootdevice();

	if (strstr(bootdev, "ufs") != NULL)
		bootdevice_saved_value = BOOTDEVICE_UFS;
	else if (strstr(bootdev, "sdhci") != NULL ||
		 strstr(bootdev, "sdcc") != NULL || strstr(bootdev, "mmc") != NULL)
		bootdevice_saved_value = BOOTDEVICE_EMMC;
	else if (strstr(bootdev, "nvme") != NULL)
		bootdevice_saved_value = BOOTDEVICE_NVME;
	else if (strstr(bootdev, "SIMULATED bootdevice") != NULL)
		bootdevice_saved_value = BOOTDEVICE_SIMULATED;
	else {
		const char *nvme_ctrl;
		const char *nvme_dev;

		if ((nvme_ctrl = flash_nvme_get_controller()) != NULL) {
			FV_LOGI("Detected NVMe boot device via sysfs controller %s", nvme_ctrl);
			bootdevice_saved_value = BOOTDEVICE_NVME;
			strncpy(device_prop.bootdevice, nvme_ctrl, DEVICE_BOOTDEVICE_SIZE - 1);
			device_prop.bootdevice[DEVICE_BOOTDEVICE_SIZE - 1] = '\0';
		} else if ((nvme_dev = get_nvme_dev_for_workdir()) != NULL) {
			bootdevice_saved_value = BOOTDEVICE_NVME;
			strncpy(device_prop.bootdevice, nvme_dev, DEVICE_BOOTDEVICE_SIZE - 1);
			device_prop.bootdevice[DEVICE_BOOTDEVICE_SIZE - 1] = '\0';
		}
	}
}

enum bootdevice_type get_device_type(void)
{
	pthread_once(&bootdevice_once, detect_device_type);

	return bootdevice_saved_value;
}

const char *device_properties_get_bootdevice(void)
{
	return device_prop.bootdevice;
}

const char *device_properties_get_serialno(void)
{
	return device_prop.serialno;
}

const char *device_properties_get_product_model(void)
{
	return device_prop.product_model;
}

const char *device_properties_get_build_description(void)
{
	return device_prop.build_description;
}

const char *device_properties_get_uname(void)
{
	return device_prop.uname;
}

static uint32_t seed = 1;

/* Get the clock speed of the current active device. 1 high, 0 low, -1 error.*/
int get_clk_rate(void)
{
	/* If it is a simulated device, return some random value. */
	if (get_device_type() == BOOTDEVICE_SIMULATED)
		return (fast_rand32(&seed) & 0x1);

	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_clk_rate();

	if (get_device_type() == BOOTDEVICE_EMMC)
		return flash_sd_clk_rate();

	return -1;
}

/* Get runtime state.
 * @return  1 when active, 0 when suspended.
 */
int get_runtime_status(void)
{
	enum bootdevice_type dev = get_device_type();

	/* If it is a simulated device, return some random value. */
	if (dev == BOOTDEVICE_SIMULATED)
		return (fast_rand32(&seed) & 0x1);

	if (dev == BOOTDEVICE_UFS)
		return flash_ufs_get_runtime_status();

	if (dev == BOOTDEVICE_EMMC)
		return flash_sd_get_runtime_status();

	if (dev == BOOTDEVICE_NVME)
		return flash_nvme_get_runtime_status();

	return 0;
}

/* Get runtime state.
 * @return  1 when active, 0 when suspended.
 */
int get_clk_status(void)
{
	enum bootdevice_type dev = get_device_type();

	/* If it is a simulated device, return some random value. */
	if (dev == BOOTDEVICE_SIMULATED)
		return (fast_rand32(&seed) & 0x1);

	if (dev == BOOTDEVICE_UFS)
		return flash_ufs_get_clk_status();

	if (dev == BOOTDEVICE_EMMC)
		return flash_sd_get_clk_status();

	return 0;
}

int device_get_flash_errors(void)
{
	int result;
	switch (get_device_type()) {
	case BOOTDEVICE_SIMULATED:
		result = 0;
		break;
	case BOOTDEVICE_UFS:
		result = flash_ufs_get_errors();
		break;
	case BOOTDEVICE_EMMC:
		result = flash_sd_get_errors();
		break;
	case BOOTDEVICE_NVME:
		result = flash_nvme_get_errors();
		break;
	default:
		result = 1;
		break;
	}

	if (result != 0)
		FV_LOGE("Error reported by the driver %d", result);

	return result;
}

/* Get the write booster buffer status.
 * 10 means the buffer is empty.
 * 5 means it is half full.
 * 0 means it is full.
 *
 * -1 means error happened while reading the file.
 */
int get_flash_write_booster_buffer_wb_avail(void)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_write_booster_buffer_wb_avail();

	return -1;
}

/* Get the write booster shared allocation units in KB
 *
 * -1 means error happened while reading the file.
 */
int get_flash_write_booster_shared_alloc_units(void)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_write_booster_shared_alloc_units();

	return -1;
}

/* Get the number of Bytes currently in the write booster buffer.
 *
 * -1 means error happened while reading the file.
 */
int64 get_flash_write_booster_buffer_curr_size_kb(void)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_write_booster_buffer_curr_size_kb();

	return -1;
}

int get_flash_write_booster_buffer_status(void)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_write_booster_buffer_status();

	return -1;
}

int get_flash_write_booster_life_consumed(void)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_write_booster_life_consumed();

	return -1;
}

int device_get_flash_error_cnt(uint64 *pa_err_cnt, uint64 *dl_err_cnt,
				uint64 *dme_err_cnt)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_error_cnt(pa_err_cnt, dl_err_cnt, dme_err_cnt);

	*pa_err_cnt = 0;
	*dl_err_cnt = 0;
	*dme_err_cnt = 0;

	return 0;
}

int device_get_flash_ber_exceeded(uint8 *ber_th_exceeded)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_ber_exceeded(ber_th_exceeded);

	*ber_th_exceeded = 0;

	return 1;
}

int device_read_err_hist(void)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_read_err_hist();

	return 0;
}

int device_get_pa_tfs_fec_error_count(uint64 *local_fec_err_cnt,
				      uint64 *peer_fec_err_cnt)
{
	if (get_device_type() == BOOTDEVICE_UFS)
		return flash_ufs_get_pa_tfs_fec_error_count(local_fec_err_cnt,
							    peer_fec_err_cnt);

	return -1;
}

/* Check if clock scale is supported on target*/
int check_clkscale_support(void)
{
	const char *product_model;
	enum bootdevice_type dev;

	/* Clock scale is not supported on LC targets, don't run this test. */
	product_model = device_properties_get_product_model();
	if (strcmp(product_model, "bubs") == 0 ||
			strcmp(product_model, "trogdor") == 0 ||
			strcmp(product_model, "herobrine") == 0 ||
			strcmp(product_model, "senor") == 0 ||
			strcmp(product_model, "sdx75") == 0 ||
			strcmp(product_model, "sdx85") == 0 ||
			strncmp(product_model, "cinder", 6) == 0 || // Lemans
			strcmp(product_model, "piglin") == 0) {
		FV_LOGI("clock scale not supported for %s, skipping the test",
						product_model);
		return 0;
	}

	dev = get_device_type();

	if (dev == BOOTDEVICE_UFS)
		return flash_ufs_check_clkscale_enable();

	if (dev == BOOTDEVICE_NVME)
		return flash_nvme_check_clkscale_enable();

	if (dev == BOOTDEVICE_EMMC && get_platform() == FV_LINUX_QLI)
		return 0;

	return 1;
}

/* Check if clock gating is supported on the target*/
int check_clkgate_support(void)
{
	enum bootdevice_type dev = get_device_type();

	if (dev == BOOTDEVICE_UFS)
		return flash_ufs_check_clkgate_enable();

	if (dev == BOOTDEVICE_NVME)
		return flash_nvme_check_clkgate_enable();

	return 1;
}

/* Check if runtime suspend/resume operation is supported on target*/
int check_runtime_pm_enable(void)
{
	enum bootdevice_type dev = get_device_type();

	if (dev == BOOTDEVICE_UFS)
		return flash_ufs_check_runtime_pm_enable();

	if (dev == BOOTDEVICE_NVME)
		return flash_nvme_check_runtime_pm_enable();

	return 1;
}

#if defined __gnu_linux__ || __ANDROID__

#ifdef __ANDROID__
#define QSEECOM_PATH "system"
#else
#define QSEECOM_PATH "usr"
#endif

#define NUMBER_OF_CLIENT_PATHS 3
const char *qsee_paths[NUMBER_OF_CLIENT_PATHS] = {
		"/vendor/bin/qseecom_sample_client",
		"/system/bin/qseecom_sample_client",
		"/usr/bin/qseecom_sample_client",
};

const char *smci_paths[NUMBER_OF_CLIENT_PATHS] = {
		"/vendor/bin/smcinvoke_vendor_client",
		"/system/bin/smcinvoke_vendor_client",
		"/usr/bin/smcinvoke_vendor_client",
};

static const char *rpmb_get_client_path(const char *client_paths[])
{
	static char client_found = 0;
	static int client_path_index = 0;

	if (client_found == 0) {
		struct stat statval;
		int res;
		int i;

		for (i = 0; i < NUMBER_OF_CLIENT_PATHS; i++) {
			res = stat(client_paths[i], &statval);
			/* If returns success and the file is a regular file or symlink then
			 * we have found sample client.
			 */
			if (res == 0 && (S_ISREG(statval.st_mode) || S_ISLNK(statval.st_mode)))
				break;

			FV_LOGD("Client app not found at %s, trying another path",
							client_paths[i]);
		}
		if (i >= NUMBER_OF_CLIENT_PATHS) {
			FV_LOGE("Failed to find valid Client app at %s", client_paths[i]);
			return "/ERROR_client_app_not_found";
		} else {
			client_found = 1;
			client_path_index = i;
			FV_LOGI("Found valid client app at %s", client_paths[i]);
		}
	}

	return client_paths[client_path_index];
}

#define NUMBER_OF_RPMB_APPS_PATH 3
const char *rpmb_app_paths[NUMBER_OF_RPMB_APPS_PATH] = {
		"/vendor/firmware_mnt/image",
		"/firmware/image",
		"/lib/firmware/qcom/qcm6490",
};

static char rpmb_app_path[80];

/*
 * RPMB FW paths are changed between LA and LE.
 * This function will search for the firmware in the folders mentioned in
 * rpmb_app_paths
 */
static char *rpmb_get_app_path(const char *app_name)
{
	struct stat statval;
	int res;
	int i;
	for (i = 0; i < NUMBER_OF_RPMB_APPS_PATH; i++) {
		/* If returns success and the file is a regular file or symlink then
		 * we have found sample client.
		 */
		sprintf(rpmb_app_path, "%s/%s.mbn", rpmb_app_paths[i], app_name);
		FV_LOGD("RPMB App path: %s", rpmb_app_path);

		res = stat(rpmb_app_path, &statval);
		if (res == 0 && (S_ISREG(statval.st_mode) || S_ISLNK(statval.st_mode))) {
			FV_LOGI("app found at %s", rpmb_app_paths[i]);
			break;
		}

		FV_LOGD("app not found at %s, trying another path", rpmb_app_paths[i]);
	}

	if (i >= NUMBER_OF_RPMB_APPS_PATH) {
		FV_LOGE("Failed to find app at %s", rpmb_app_paths[i]);
		return NULL;
	}

	return rpmb_app_path;
}

#define NUMBER_OF_RPMB_SAMPLE_APPS 5

const char *rpmb_app_names[NUMBER_OF_RPMB_SAMPLE_APPS] = {
		"rpmbsanity64", "smplap64", "sampleap", "sampleapp", "smplap32",
};

size_t rpmb_app_name_index = 0;

static const char *rpmb_get_app_name(void)
{
	if (rpmb_app_name_index >= NUMBER_OF_RPMB_SAMPLE_APPS)
		return NULL;

	return rpmb_app_names[rpmb_app_name_index];
}

static const int rpmb_get_app_name_next(void)
{
	rpmb_app_name_index++;
	if (rpmb_app_name_index >= NUMBER_OF_RPMB_SAMPLE_APPS)
		return -1;

	return rpmb_app_name_index;
}

int run_check_provisioned_command(char *command)
{
	FILE *fp;
	char buffer[256];
	int result = -1;
	int number_of_bytes_read = 0;

	FV_LOGI("Checking if RPMB is provisioned by running '%s'", command);

	fp = popen(command, "r");
	if (fp == NULL) {
		log_errno("Failed to popen the RPMB sample app");
		return -1;
	}

	while (fgets(buffer, sizeof(buffer), fp) != NULL) {
		if (strstr(buffer, "RPMB_KEY_PROVISIONED_AND_OK") != NULL)
			result = 0;
		/* This extra else if, will take care in handling of older targets(msm8916)
		 * that doesn't have an option (option 2) to check RPMB Provision Status for
		 * cmd 14. RPMB Provision status is known by running cmd 17.
		 */
		else if (strstr(buffer, "Invalid RPMB provision keytype") != NULL &&
             rpmb_run_sample_app() == 0)
			result = 0;
		FV_LOGI("Output of RPMB command: %s", buffer);
		number_of_bytes_read += strlen(buffer);
	}
	pclose(fp);

	if (number_of_bytes_read < 27) {
		FV_LOGE("Output of RPMB too small: %s", buffer);
		result = -1;
	}
	return result;
}

int rpmb_check_provisioned(void)
{
	int result = -1;
	char command[128];
	const char *app;
	const char *qsee_path, *smci_path;

	if (get_platform() == FV_LINUX_CHROME) {
		FV_LOGI("%s() RPMB Provisioned Not Applicable on LC target.", __func__);
		return 1;
	}

	/* RPMB is a UFS/eMMC security partition; it does not exist on NVMe. */
	if (get_device_type() == BOOTDEVICE_NVME) {
		FV_LOGI("%s() RPMB Test Not Applicable on NVMe target.", __func__);
		return 1;
	}

	qsee_path = rpmb_get_client_path(qsee_paths);
	/* For checking if the RPMB is provisioned, the app name can be ANYTHING,
	 * this parameter is not used for commands 14 and 15.
	 */
	app = rpmb_get_app_name();
	if (app == NULL) {
		FV_LOGE(
				"No valid RPMB App available. TZ RPMB sample app is part of TZ Build%c",
				'.');
		return -1;
	}
	snprintf(command, sizeof(command), "echo 2 | %s -v %s 14 1", qsee_path, app);

	result = run_check_provisioned_command(command);
	if (result != 0) {
		FV_LOGE("Run check provisioned command failed, trying the next command %d",
						result);
	} else {
		return 0;
	}

	if (get_platform() == FV_LINUX_QLI) {
		snprintf(command, sizeof(command),
             "echo 2 | /usr/bin/rpmbClient smci -p 1");
		result = run_check_provisioned_command(command);
	} else {
		smci_path = rpmb_get_client_path(smci_paths);
		snprintf(command, sizeof(command), "echo 2 | %s -R 14", smci_path);
		result = run_check_provisioned_command(command);
	}

	return result;
}

int rpmb_provision_test_key(void)
{
	FILE *fp;
	char buffer[128];
	int result = -1;
	char command[128];
	const char *app;
	const char *qsee_path = rpmb_get_client_path(qsee_paths);

	/* For provisioning the test key, the app name can be ANYTHING,
	 * this parameter is not used for commands 14 and 15.
	 */
	app = rpmb_get_app_name();
	if (app == NULL) {
		FV_LOGE(
				"No valid RPMB App available. TZ RPMB sample app is part of TZ Build%c",
				'.');
		return -1;
	}
	snprintf(command, sizeof(command), "echo 1 | %s -v %s 14 1", qsee_path, app);

	fp = popen(command, "r");
	if (fp == NULL) {
		log_errno("Failed to popen the RPMB sample app for provisioning test key");
		return -1;
	}
	while (fgets(buffer, sizeof(buffer), fp) != NULL) {
		if (strstr(buffer, "RPMB key provisioning completed") != NULL) {
			pclose(fp);
			return 0;
		}
	}

	const char *smci_path = rpmb_get_client_path(smci_paths);
	snprintf(command, sizeof(command), "echo 1 | %s -R 14", smci_path);

	fp = popen(command, "r");
	if (fp == NULL) {
		log_errno("Failed to popen the RPMB sample app for provisioning test key");
		return -1;
	}
	while (fgets(buffer, sizeof(buffer), fp) != NULL) {
		if (strstr(buffer, "RPMB key provisioning completed") != NULL) {
			result = 0;
		}
	}
	pclose(fp);

	return result;
}

static int rpmb_sample_app_can_run(void)
{
	FILE *fp;
	char buffer[128];
	int result = -1;
	char command[128];
	const char *app;
	const char *qsee_path = rpmb_get_client_path(qsee_paths);

	app = rpmb_get_app_name();
	snprintf(command, sizeof(command), "%s -v %s 0 1", qsee_path, app);

	FV_LOGI("Command: %s", command);

	fp = popen(command, "r");
	if (fp == NULL) {
		log_errno("Failed to popen the RPMB sample app for IO");
		return -1;
	}

	while (fgets(buffer, sizeof(buffer), fp) != NULL) {
		FV_LOGI("output of RPMB IO: %s", buffer);

		/* Check for RPMB app execution failure first */
		if (strstr(buffer, "fail") != NULL) {
			FV_LOGE("RPMB app execution failed: %s", buffer);
			break;
		}

		if (strstr(buffer, "qsc_run_get_version PASSED") != NULL) {
			pclose(fp);
			return 0;
		}
	}

	pclose(fp);

	const char *smci_path = rpmb_get_client_path(smci_paths);
	char *app_path = rpmb_get_app_path(app);
	if (!app_path) {
		log_errno("Failed to find app_path");
		return -1;
	}

	snprintf(command, sizeof(command), "%s -i %s 17 1", smci_path, app_path);
	FV_LOGI("Command: %s", command);

	fp = popen(command, "r");
	if (fp == NULL) {
		log_errno("Failed to popen the RPMB sample app for IO");
		return -1;
	}

	while (fgets(buffer, sizeof(buffer), fp) != NULL) {
		FV_LOGI("output of RPMB IO: %s", buffer);
		if (strstr(buffer, "SUCCEEDED for 1 iterations") != NULL)
			result = 0;
	}
	pclose(fp);

	return result;
}

int rpmb_search_sample_app(void)
{
	int result = -1;
	int index;
	int count = 0;
	const char *app;

	if (get_platform() == FV_LINUX_CHROME) {
		FV_LOGI("%s() RPMB Test Not Applicable on LC target.", __func__);
		return 1;
	}

	/* RPMB is a UFS/eMMC security partition; it does not exist on NVMe. */
	if (get_device_type() == BOOTDEVICE_NVME) {
		FV_LOGI("%s() RPMB Test Not Applicable on NVMe target.", __func__);
		return 1;
	}

	do {
		app = rpmb_get_app_name();
		FV_LOGD("Checking if %s is the right RPMB App.", app);
		result = rpmb_sample_app_can_run();
		/* If we get success, we have found the Sample App */
		if (result == 0)
			break;
		FV_LOGI("Failed to run RPMB App %s, trying next.", app);
		index = rpmb_get_app_name_next();
		count++;
	} while (index >= 0);

	if (result == 0)
		FV_LOGI("Using app %s for future RPMB operations.", app);
	else
		FV_LOGE("Didn't find a suitable app after checking %d options", count);

	return result;
}

int rpmb_run_sample_app(void)
{
	FILE *fp;
	char buffer[128];
	int result = -1;
	char command[128];
	const char *app;
	const char *qsee_path = rpmb_get_client_path(qsee_paths);
	const char *smci_path = rpmb_get_client_path(smci_paths);

	app = rpmb_get_app_name();

	if (app == NULL) {
		FV_LOGE(
				"No valid RPMB App available. TZ RPMB sample app is part of TZ Build%c",
				'.');
		return -1;
	}

	char *app_path = rpmb_get_app_path(app);
	if (!app_path) {
		log_errno("Failed to find app_path for IO via SMCI");
		result = -1;
		goto qseecom;
	}

	snprintf(command, sizeof(command), "%s -i %s 17 10", smci_path, app_path);
	FV_LOGI("Trying SMCI path: %s", command);
	fp = popen(command, "r");
	if (fp == NULL) {
		log_errno("Failed to popen the RPMB sample app for IO via SMCI");
		result = -1; // Keep result as -1 to indicate failure
	} else {
		while (fgets(buffer, sizeof(buffer), fp) != NULL) {
			FV_LOGD("output of RPMB IO (SMCI): %s", buffer);
			if (strstr(buffer, "SUCCEEDED for 10 iterations") != NULL) {
				result = 0; // Success with SMCI
				break;
			}
		}
		pclose(fp);
	}

qseecom:
	// If SMCI failed, try QSEE path
	if (result != 0) {
		FV_LOGI("SMCI path failed, trying QSEE path. %d", result);
		snprintf(command, sizeof(command), "%s -v %s 17 10", qsee_path, app);
		FV_LOGI("Trying QSEE path: %s", command);
		fp = popen(command, "r");
		if (fp == NULL) {
			log_errno("Failed to popen the RPMB sample app for IO via QSEE");
			result = -1; // Still failed
		} else {
			while (fgets(buffer, sizeof(buffer), fp) != NULL) {
				FV_LOGD("output of RPMB IO (QSEE): %s", buffer);
				if (strstr(buffer, "qsc_run_crypto_test PASSED") != NULL) {
					result = 0; // Success with QSEE
					break;
				}
			}
			pclose(fp);
		}
	}

	usleep(1000000);
	return result;
}

#else /* Not Linux */
int rpmb_check_provisioned(void)
{
	FV_LOGW("RPMB CHECK PROVISION DUMMY %d", 0);
	return 1;
}

int rpmb_provision_test_key(void)
{
	FV_LOGW("RPMB PROVISION TEST KEY DUMMY %d", 0);
	return 0;
}

int rpmb_search_sample_app(void)
{
	FV_LOGW("RPMB SEARCH APP DUMMY %d", 0);
	return 0;
}

int rpmb_run_sample_app(void)
{
	FV_LOGW("RPMB RUN APP DUMMY %d", 0);
	return 0;
}

#endif
