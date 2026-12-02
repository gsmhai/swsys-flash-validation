/*
 * Copyright (c) 2026 Qualcomm Technologies, Inc.  All Rights Reserved.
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
 * 2026-05-15         Create. NVMe device state functions.
 *
 *===========================================================================*/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <pthread.h>

#include "fv_log.h"
#include "fv_frame.h"
#include "fv_comdef.h"

/*
 * NVMe sysfs layout:
 *   /sys/class/nvme/nvme<N>/                             - NVMe controller
 *   /sys/class/nvme/nvme<N>/state                        - controller state
 *   /sys/class/nvme/nvme<N>/device/                      - underlying PCIe device
 *   /sys/class/nvme/nvme<N>/device/power/runtime_status  - PCIe runtime PM status
 *   /sys/class/nvme/nvme<N>/device/power/control         - PCIe runtime PM control
 *
 * The bootdevice string for NVMe contains "nvme" (e.g. "nvme0").
 */

#define NVME_CTRL_NAME_SIZE  16
/* Number of controller indices to probe.  Keep in sync with
 * _get_nvme_controller() in adbscripts/adbdevice/adbdevice.py. */
#define NVME_CTRL_PROBE_MAX  2

static char nvme_ctrl[NVME_CTRL_NAME_SIZE];
static pthread_once_t nvme_ctrl_once = PTHREAD_ONCE_INIT;

static void nvme_probe_controller(void)
{
	char path[128];
	struct stat st;
	const char *bootdev;
	int index;

	bootdev = device_properties_get_bootdevice();
	if (bootdev != NULL && strncmp(bootdev, "nvme", 4) == 0) {
		snprintf(path, sizeof(path), "/sys/class/nvme/%s/state", bootdev);
		if (stat(path, &st) == 0) {
			strncpy(nvme_ctrl, bootdev, sizeof(nvme_ctrl) - 1);
			nvme_ctrl[sizeof(nvme_ctrl) - 1] = '\0';
			FV_LOGI("Found valid NVMe controller \"%s\"", nvme_ctrl);
			return;
		}
	}

	for (index = 0; index < NVME_CTRL_PROBE_MAX; index++) {
		snprintf(path, sizeof(path), "/sys/class/nvme/nvme%d/state", index);
		if (stat(path, &st) == 0) {
			snprintf(nvme_ctrl, sizeof(nvme_ctrl), "nvme%d", index);
			FV_LOGI("Found valid NVMe controller \"%s\"", nvme_ctrl);
			return;
		}
	}

	FV_LOGE("Failed to find a valid NVMe controller in %d indices",
			NVME_CTRL_PROBE_MAX);
}

/*
 * flash_nvme_get_controller() - discover and cache the NVMe controller name
 *
 * The controller does not always enumerate as nvme0, so probe a small range of
 * indices and keep the first one whose sysfs state node exists.  Returns the
 * name (e.g. "nvme0") in a static buffer, or NULL if none is found.
 */
const char *flash_nvme_get_controller(void)
{
	pthread_once(&nvme_ctrl_once, nvme_probe_controller);

	return (nvme_ctrl[0] != '\0') ? nvme_ctrl : NULL;
}

/*
 * flash_nvme_get_runtime_status() - report the device runtime PM status
 *
 * Return: 1 when active, 0 when suspended, -1 on error.
 */
int flash_nvme_get_runtime_status(void)
{
	char buffer[64] = {0};
	char path[128];
	int result;
	const char *ctrl = flash_nvme_get_controller();

	if (ctrl == NULL) {
		FV_LOGE("No valid NVMe controller for runtime status %d", 0);
		return -1;
	}

	snprintf(path, sizeof(path),
			"/sys/class/nvme/%s/device/power/runtime_status", ctrl);
	result = read_file(path, buffer, sizeof(buffer) - 1);
	if (result < 0) {
		FV_LOGE("Failed to read NVMe runtime status file %d", result);
		return -1;
	}

	FV_LOGD("NVMe runtime status: %s", buffer);
	return (strncmp("active", buffer, strlen("active")) == 0) ? 1 : 0;
}

/*
 * flash_nvme_get_errors() - report the controller error state
 *
 * Reads the controller state from sysfs.  Return: 0 when "live", 1 for any
 * other state, -1 on read failure.
 */
int flash_nvme_get_errors(void)
{
	char buffer[64] = {0};
	char path[128];
	int result;
	const char *ctrl = flash_nvme_get_controller();

	if (ctrl == NULL) {
		FV_LOGE("No valid NVMe controller for state %d", 0);
		return -1;
	}

	snprintf(path, sizeof(path), "/sys/class/nvme/%s/state", ctrl);
	result = read_file(path, buffer, sizeof(buffer) - 1);
	if (result < 0) {
		FV_LOGE("Failed to read NVMe state file %s", path);
		return -1;
	}

	FV_LOGD("NVMe device state: %s", buffer);

	if (strncmp("live", buffer, strlen("live")) == 0)
		return 0;

	FV_LOGE("NVMe device state indicates error: %s", buffer);
	return 1;
}

/*
 * flash_nvme_check_clkscale_enable() - clock scaling is not applicable to NVMe
 *
 * Clock scaling is managed by the PCIe subsystem.  Return 0 so the test is
 * skipped.
 */
int flash_nvme_check_clkscale_enable(void)
{
	FV_LOGD("NVMe clock scaling not supported %d", 0);
	return 0;
}

/*
 * flash_nvme_check_clkgate_enable() - clock gating is not applicable to NVMe
 *
 * Clock gating is managed by the PCIe subsystem.  Return 0 so the test is
 * skipped.
 */
int flash_nvme_check_clkgate_enable(void)
{
	FV_LOGD("NVMe clock gating not supported %d", 0);
	return 0;
}

/*
 * flash_nvme_check_runtime_pm_enable() - report whether runtime PM is enabled
 *
 * Reads the PCI power/control node.  Return: 1 when "auto" (enabled), 0 when
 * "on" (disabled), -1 on error.
 */
int flash_nvme_check_runtime_pm_enable(void)
{
	char buffer[64] = {0};
	char path[128];
	int result;
	const char *ctrl = flash_nvme_get_controller();

	if (ctrl == NULL) {
		FV_LOGE("No valid NVMe controller for runtime PM %d", 0);
		return -1;
	}

	snprintf(path, sizeof(path),
			"/sys/class/nvme/%s/device/power/control", ctrl);
	result = read_file(path, buffer, sizeof(buffer) - 1);
	if (result < 0) {
		FV_LOGE("Failed to read NVMe runtime PM control file %d", result);
		return -1;
	}

	FV_LOGD("NVMe runtime PM control: %s", buffer);
	return (strncmp("on", buffer, strlen("on")) == 0) ? 0 : 1;
}
