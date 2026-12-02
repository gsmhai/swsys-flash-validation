/*
 * Copyright (c) 2016-2021 Qualcomm Technologies, Inc. All Rights Reserved.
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
 * 2021-09-07   wek   Reduce the spacing to parse dl error in waipio.
 * 2020-10-09   wek   Remove unused functions to get list of clock rates.
 * 2020-10-06   wek   Add method to get the write booster size.
 * 2019-06-03   wek   Update path for UFS error state file.
 * 2017-04-19   wek   Update possible paths to get clock information.
 * 2016-08-09   wek   Create. Move UFS specifics to a single file.
 *
 * ===========================================================================
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fv_log.h"
#include "fv_frame.h"
#include "fv_comdef.h"

static int flash_ufs_get_spec_version(void);

#define UFS_ERR_HIST_LIST_COUNT 4
static const char *ufs_err_hist_list[UFS_ERR_HIST_LIST_COUNT] = {
	"/sys/devices/platform/soc/1d84000.ufshc/qcom/err_hist",
	"/sys/devices/platform/soc/4804000.ufshc/qcom/err_hist",
	"/sys/bus/platform/devices/1d84000.ufshc/qcom/err_hist",
	"/sys/bus/platform/devices/4804000.ufshc/qcom/err_hist",
};

#define UFS_CLK_RATE_LIST_COUNT 5
#define UFS_CLK_RATE_INDEX_NEW_MODE 1 /* New mode to determine the high/low (1/0 instead of frequency) */
#define CLKSCALE_ENABLE_LIST_COUNT 4
#define UFS_HS_GEAR_MAX_LIST_COUNT 4
#define UFS_POWER_MODE_LIST_COUNT 4

static const char *hs_gear_max_list[UFS_HS_GEAR_MAX_LIST_COUNT] = {
	"/sys/bus/platform/devices/1d84000.ufshc/qcom/cap_hs_gear_max",
	"/sys/bus/platform/devices/4804000.ufshc/qcom/cap_hs_gear_max",
	"/sys/bus/platform/devices/1d84000.ufs/qcom/cap_hs_gear_max",
	"/sys/bus/platform/devices/1d44000.ufshc/qcom/cap_hs_gear_max",
};

#define UIC_DIR_LOCAL 0
#define UIC_DIR_PEER  1

/* PA_LocalVerInfo (0x15A9): Local version info, bits [3:0] = UniPro version. */
#define UFS_ATTR_PA_LOCAL_VER_INFO      0x15A9
/* PA_TFS_FECErrorCount (0x15C3): TFS FEC error counter, available when UniPro >= 3.0. */
#define UFS_ATTR_PA_TFS_FEC_ERROR_COUNT 0x15C3

#define UFS_BSG_PATH_LIST_COUNT 2
static const char *ufs_bsg_path_list[UFS_BSG_PATH_LIST_COUNT] = {
	"/dev/ufs-bsg0",
	"/dev/bsg/ufs-bsg0",
};

/* Get the clock speed of the current active device. 1 high, 0 low, -1 error.*/
int flash_ufs_clk_rate(void)
{
	char buffer[64] = {0};
	int result;
	long int rate;
	static int index = -1;
	const char *clk_rate_list[UFS_CLK_RATE_LIST_COUNT] = {
			"/sys/bus/platform/devices/4804000.ufshc/qcom/bus_speed_mode",
			"/sys/bus/platform/devices/1d84000.ufshc/qcom/bus_speed_mode",
			"/sys/kernel/debug/clk/gcc_ufs_phy_axi_clk_src/clk_rate",
			"/sys/kernel/debug/clk/ufs_axi_clk_src/clk_rate",
			"/sys/kernel/debug/clk/ufs_axi_clk_src/rate"};

	if (index == -1) {
		FV_LOGD("Valid ufs clk_rate path not known, searching for one in %d",
						UFS_CLK_RATE_LIST_COUNT);
		index = find_first_valid_entry(clk_rate_list, UFS_CLK_RATE_LIST_COUNT);
	}

	if (index == -1) {
		FV_LOGE("Failed to find valid clock rate file %d", index);
		return -1;
	}

	result = read_file(clk_rate_list[index], buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read clock rate file %d", result);
		return -1;
	}

	if (index > UFS_CLK_RATE_INDEX_NEW_MODE) {
		/* The original code was using the index of the clock rate list to return
		 * a 0 to X value to indicate the rate, 0 being the lowest. On newer
		 * targets (SDM845) the lowest value of the clock falls on index 1. The
		 * tests assume 0 is the lowest state. To resolve this we will use the
		 * value of the rate instead of the index in the array. Looking at SDM820,
		 * SDM835 and SDM845 we can tell there are only two rates, those 100MHz or
		 * lower and 200MHz or higher. So, we will say if the frequency is below
		 * 150MHz, then the clock is low. If the frequency is higher, then it is
		 * high.
		 */
		rate = atol(buffer);
		if (rate <= 100000000)
			return 0;

		return 1;
	}

	if (strncmp("0", buffer, 1) == 0)
		return 0;

	return 1;
}

int flash_ufs_get_runtime_status(void)
{
	char buffer[64] = {0};
	int result;
	const char *bootdev = device_properties_get_bootdevice();
	char path[128];

	snprintf(path, sizeof(path),
           "/sys/bus/platform/devices/%s/power/runtime_status", bootdev);
	result = read_file(path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read runtime status file %d", result);
		return -1;
	}

	FV_LOGD("Current suspend/runtime state: %s", buffer);

	if (strncmp("active", buffer, 6) == 0)
		return 1;

	return 0;
}

#define UFS_CLK_GATE_LIST_COUNT 5
int flash_ufs_get_clk_status(void)
{
	char buffer[64] = {0};
	int result;
	static int index = -1;
	const char *clk_gate_list[UFS_CLK_GATE_LIST_COUNT] = {
			"/sys/bus/platform/devices/1d84000.ufshc/qcom/clk_status",
			"/sys/bus/platform/devices/4804000.ufshc/qcom/clk_status",
			"/sys/kernel/debug/clk/gcc_ufs_phy_axi_clk_src/clk_enable_count",
			"/sys/kernel/debug/clk/ufs_axi_clk_src/clk_enable_count",
			"/sys/kernel/debug/clk/ufs_axi_clk_src/enable"};

	if (index == -1) {
		FV_LOGD("Valid ufs clk_gate path not known, searching for one in %d",
						UFS_CLK_GATE_LIST_COUNT);
		index = find_first_valid_entry(clk_gate_list, UFS_CLK_GATE_LIST_COUNT);
	}

	if (index == -1) {
		FV_LOGE("Failed to find valid clock gate file %d", index);
		return -1;
	}

	result = read_file(clk_gate_list[index], buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read clock gate state file %d", result);
		return -1;
	}

	FV_LOGD("Current clock enable state: %s", buffer);

	if (strncmp("0", buffer, 1) == 0)
		return 0;

	return 1;
}

#define UFS_ERR_STATE_LIST_COUNT 8
int flash_ufs_get_errors(void)
{
	char buffer[8];
	int result;
	int index;
	static const char *err_state_path = NULL;
	static char err_state_built_path[128];
	static const char *err_state_list[UFS_ERR_STATE_LIST_COUNT] = {
			"/sys/bus/platform/devices/1d84000.ufshc/qcom/err_state",
			"/sys/bus/platform/devices/4804000.ufshc/qcom/err_state",
			"/sys/kernel/debug/1d84000.ufshc/err_state",
			"/sys/kernel/debug/4804000.ufshc/err_state",
			"/sys/kernel/debug/ufshcd0/err_state",
			"/sys/kernel/debug/ufshcd/1d84000.ufs/saved_err",
			"/sys/kernel/debug/ufshcd/1d84000.ufshc/saved_err",
			"/sys/kernel/debug/ufshcd/1d44000.ufshc/saved_err",
	};

	if (err_state_path == NULL) {
		const char *bootdev = device_properties_get_bootdevice();

		snprintf(err_state_built_path, sizeof(err_state_built_path),
             "/sys/kernel/debug/%s/err_state", bootdev);
		result = read_file(err_state_built_path, buffer, sizeof(buffer));
		if (result > 0) {
			err_state_path = err_state_built_path;
			FV_LOGI("Found valid UFS error state file at %s", err_state_path);
		}
	}

	if (err_state_path == NULL) {
		FV_LOGD("Valid ufs err_state path not known, searching for one in %d",
						UFS_ERR_STATE_LIST_COUNT);
		index = find_first_valid_entry(err_state_list, UFS_ERR_STATE_LIST_COUNT);
		if (index >= 0 && index < UFS_ERR_STATE_LIST_COUNT)
			err_state_path = err_state_list[index];
	}

	if (err_state_path == NULL) {
		FV_LOGE("Failed to find valid err_state file %d", index);
		return -1;
	}

	result = read_file(err_state_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read error state file %s", err_state_path);
		return -1;
	}

	if (buffer[0] == '0')
		return 0;
	return 1;
}

/* Converts an decimal ascii string to a uint64 value.
 *
 * param  ascii   NULL terminated string containing the number.
 * param  value[out]  Converted value.
 *
 * returns  0 on success, -1 on error
 */
static int hex_atoi(const char *ascii, uint64 *value)
{
	unsigned int multiplier = 16;
	int i = 0;
	char v;
	uint64 result = 0;
	uint64 val;

	/* Check for empty string. */
	if (ascii[0] == '\0')
		return -1;

	while (ascii[i] != '\0') {
		result = result * multiplier;
		v = ascii[i];
		if (v >= '0' && v <= '9')
			val = (v - 48); /* 48 is the ascii value for 0. */
		else if (v >= 'A' && v <= 'F')
			val = (v - 'A' + 10); /* 64 ascii value for A, +10 because 0xA=10 */
		else if (v >= 'a' && v <= 'f')
			val = (v - 'a' + 10); /* 98 ascii value for a, +10 because 0xa=10 */
		else if (v != ' ')
			return -1;

		/* Check for overflow. */
		if (result > UINT64_MAX - val)
			return -1;

		result += val;
		i++;
	}
	*value = result;
	return 0;
}

#define UFS_WB_STATE_LIST_COUNT 5
int flash_ufs_get_write_booster_buffer_wb_avail(void)
{
	char buffer[16];
	int result;
	int index;
	uint64 val = 0;
	static int spec_version = 0;
	static const char *wb_state_path = NULL;
	static int paths_searched = 0;
	static char wb_state_built_path[128];
	static const char *wb_state_list[UFS_WB_STATE_LIST_COUNT] = {
			"/sys/bus/platform/devices/ufshcd0/attributes/wb_avail_buf",
			"/sys/bus/platform/devices/1d84000.ufshc/attributes/wb_avail_buf",
			"/sys/bus/platform/devices/4804000.ufshc/attributes/wb_avail_buf",
			"/sys/bus/platform/devices/1d84000.ufs/attributes/wb_avail_buf",
			"/sys/bus/platform/devices/1d44000.ufshc/attributes/wb_avail_buf",
	};

	if (spec_version == 0)
		spec_version = flash_ufs_get_spec_version();

	if (spec_version < 0x0310 && spec_version != 0x0220) {
		return -1;
	}

	if (paths_searched == 0) {
		if (wb_state_path == NULL) {
			const char *bootdev = device_properties_get_bootdevice();

			snprintf(wb_state_built_path, sizeof(wb_state_built_path),
               "/sys/bus/platform/devices/%s/attributes/wb_avail_buf", bootdev);
			result = read_file(wb_state_built_path, buffer, sizeof(buffer));
			if (result > 0) {
				wb_state_path = wb_state_built_path;
				FV_LOGI("Found valid UFS write booster avail_buf file at %s",
								wb_state_path);
			}
		}

		if (wb_state_path == NULL) {
			FV_LOGD("Valid ufs write booster available buffer path not known, searching for one in %d",
							UFS_WB_STATE_LIST_COUNT);
			index = find_first_valid_entry(wb_state_list, UFS_WB_STATE_LIST_COUNT);
			if (index >= 0 && index < UFS_WB_STATE_LIST_COUNT)
				wb_state_path = wb_state_list[index];
		}

		if (wb_state_path == NULL) {
			FV_LOGE("Failed to find valid wb_state file %d", index);
		}
		paths_searched = 1;
	}

	if (wb_state_path == NULL) {
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(wb_state_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read write booster avaiable file %s", wb_state_path);
		return -1;
	}

	hex_atoi(&buffer[2], &val);
	return val;
}

#define UFS_WB_SHARED_AUNITS_LIST_COUNT 5
int flash_ufs_get_write_booster_shared_alloc_units(void)
{
	char buffer[16];
	int result;
	int index;
	uint64 val = 0;
	static int spec_version = 0;
	static const char *wb_shared_aunits_path = NULL;
	static int paths_searched = 0;
	static char wb_shared_aunits_built_path[128];
	static const char *wb_shared_aunits_list[UFS_WB_SHARED_AUNITS_LIST_COUNT] = {
			"/sys/bus/platform/devices/1d84000.ufshc/device_descriptor/wb_shared_alloc_units",
			"/sys/bus/platform/devices/4804000.ufshc/device_descriptor/wb_shared_alloc_units",
			"/sys/bus/platform/devices/ufshcd0/device_descriptor/wb_shared_alloc_units",
			"/sys/bus/platform/devices/1d84000.ufs/device_descriptor/wb_shared_alloc_units",
			"/sys/bus/platform/devices/1d44000.ufshc/device_descriptor/wb_shared_alloc_units",
	};

	if (spec_version == 0)
		spec_version = flash_ufs_get_spec_version();

	if (spec_version < 0x0310 && spec_version != 0x0220) {
		return -1;
	}

	if (paths_searched == 0) {
		if (wb_shared_aunits_path == NULL) {
			const char *bootdev = device_properties_get_bootdevice();

			snprintf(wb_shared_aunits_built_path, sizeof(wb_shared_aunits_built_path),
               "/sys/bus/platform/devices/%s/device_descriptor/wb_shared_alloc_units",
               bootdev);
			result = read_file(wb_shared_aunits_built_path, buffer, sizeof(buffer));
			if (result > 0) {
				wb_shared_aunits_path = wb_shared_aunits_built_path;
				FV_LOGI("Found valid UFS write booster shared alloc units file at %s",
								wb_shared_aunits_path);
			}
		}

		if (wb_shared_aunits_path == NULL) {
			FV_LOGD(
					"Valid ufs write booster shared alloc units, searching for one in %d",
					UFS_WB_SHARED_AUNITS_LIST_COUNT);
			index = find_first_valid_entry(wb_shared_aunits_list,
                                     UFS_WB_SHARED_AUNITS_LIST_COUNT);
			if (index >= 0 && index < UFS_WB_SHARED_AUNITS_LIST_COUNT)
				wb_shared_aunits_path = wb_shared_aunits_list[index];
		}

		if (wb_shared_aunits_path == NULL) {
			FV_LOGE("Failed to find valid wb_shared_alloc_units file %d", index);
		}
		paths_searched = 1;
	}

	if (wb_shared_aunits_path == NULL) {
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(wb_shared_aunits_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read write booster avaiable file %s",
						wb_shared_aunits_path);
		return -1;
	}

	hex_atoi(&buffer[2], &val);
	return val;
}

#define UFS_WB_STATUS_LIST_COUNT 5
int64 flash_ufs_get_write_booster_buffer_status(void)
{
	char buffer[16];
	int result;
	int index;
	uint64 val = 0;
	static const char *wb_status_path = NULL;
	static int paths_searched = 0;
	static char wb_status_built_path[128];
	static const char *wb_status_list[UFS_WB_STATUS_LIST_COUNT] = {
			"/sys/bus/platform/devices/ufshcd0/attributes/wb_flush_status",
			"/sys/bus/platform/devices/1d84000.ufshc/attributes/wb_flush_status",
			"/sys/bus/platform/devices/4804000.ufshc/attributes/wb_flush_status",
			"/sys/bus/platform/devices/1d84000.ufs/attributes/wb_flush_status",
			"/sys/bus/platform/devices/1d44000.ufshc/attributes/wb_flush_status",
	};

	if (paths_searched == 0) {
		if (wb_status_path == NULL) {
			const char *bootdev = device_properties_get_bootdevice();

			snprintf(wb_status_built_path, sizeof(wb_status_built_path),
               "/sys/bus/platform/devices/%s/attributes/wb_flush_status",
               bootdev);
			result = read_file(wb_status_built_path, buffer, sizeof(buffer));
			if (result > 0) {
				wb_status_path = wb_status_built_path;
				FV_LOGI("Found valid UFS write booster flush status file at %s",
								wb_status_path);
			}
		}

		if (wb_status_path == NULL) {
			FV_LOGI("Valid ufs write booster flush status path not known, searching for one in %d",
							UFS_WB_STATUS_LIST_COUNT);
			index = find_first_valid_entry(wb_status_list, UFS_WB_STATUS_LIST_COUNT);
			if (index >= 0 && index < UFS_WB_STATUS_LIST_COUNT)
				wb_status_path = wb_status_list[index];
		}

		if (wb_status_path == NULL) {
			FV_LOGE("Failed to find valid wb flush_status file %d", index);
		}
		paths_searched = 1;
	}

	if (wb_status_path == NULL) {
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(wb_status_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read file %s", wb_status_path);
		return -1;
	}

	hex_atoi(&buffer[2], &val);

	return val;
}

#define UFS_WB_LIFE_CONSUMED_LIST_COUNT 5
int flash_ufs_get_write_booster_life_consumed(void)
{
	char buffer[16];
	int result;
	int index;
	uint64 val = 0;
	static const char *wb_life_consumed_path = NULL;
	static int paths_searched = 0;
	static char wb_life_consumed_built_path[128];
	static const char *wb_life_consumed_list[UFS_WB_LIFE_CONSUMED_LIST_COUNT] = {
			"/sys/bus/platform/devices/ufshcd0/attributes/wb_life_time_est",
			"/sys/bus/platform/devices/1d84000.ufshc/attributes/wb_life_time_est",
			"/sys/bus/platform/devices/4804000.ufshc/attributes/wb_life_time_est",
			"/sys/bus/platform/devices/1d84000.ufs/attributes/wb_life_time_est",
			"/sys/bus/platform/devices/1d44000.ufshc/attributes/wb_life_time_est",
	};

	if (paths_searched == 0) {
		if (wb_life_consumed_path == NULL) {
			const char *bootdev = device_properties_get_bootdevice();

			snprintf(wb_life_consumed_built_path, sizeof(wb_life_consumed_built_path),
               "/sys/bus/platform/devices/%s/attributes/wb_life_time_est",
               bootdev);
			result = read_file(wb_life_consumed_built_path, buffer, sizeof(buffer));
			if (result > 0) {
				wb_life_consumed_path = wb_life_consumed_built_path;
				FV_LOGI("Found valid UFS write booster flush life consumed file at %s",
								wb_life_consumed_path);
			}
		}

		if (wb_life_consumed_path == NULL) {
			FV_LOGI("Valid ufs write booster flush life consumed path not known, searching for one in %d",
							UFS_WB_LIFE_CONSUMED_LIST_COUNT);
			index = find_first_valid_entry(wb_life_consumed_list,
                                     UFS_WB_LIFE_CONSUMED_LIST_COUNT);
			if (index >= 0 && index < UFS_WB_LIFE_CONSUMED_LIST_COUNT)
				wb_life_consumed_path = wb_life_consumed_list[index];
		}

		if (wb_life_consumed_path == NULL) {
			FV_LOGE("Failed to find valid wb flush life consumed file %d", index);
		}
		paths_searched = 1;
	}

	if (wb_life_consumed_path == NULL) {
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(wb_life_consumed_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read file %s", wb_life_consumed_path);
		return -1;
	}

	hex_atoi(&buffer[2], &val);

	return val;
}

#define UFS_WB_CURR_BUF_LIST_COUNT 5
int64 flash_ufs_get_write_booster_buffer_curr_size_kb(void)
{
	char buffer[16];
	int result;
	int index;
	uint64 val = 0;
	static const char *wb_state_path = NULL;
	static int paths_searched = 0;
	static char wb_state_built_path[128];
	static const char *wb_state_list[UFS_WB_CURR_BUF_LIST_COUNT] = {
			"/sys/bus/platform/devices/ufshcd0/attributes/wb_cur_buf",
			"/sys/bus/platform/devices/1d84000.ufshc/attributes/wb_cur_buf",
			"/sys/bus/platform/devices/4804000.ufshc/attributes/wb_cur_buf",
			"/sys/bus/platform/devices/1d84000.ufs/attributes/wb_cur_buf",
			"/sys/bus/platform/devices/1d44000.ufshc/attributes/wb_cur_buf",
	};

	if (paths_searched == 0) {
		if (wb_state_path == NULL) {
			const char *bootdev = device_properties_get_bootdevice();

			snprintf(wb_state_built_path, sizeof(wb_state_built_path),
               "/sys/bus/platform/devices/%s/attributes/wb_cur_buf", bootdev);
			result = read_file(wb_state_built_path, buffer, sizeof(buffer));
			if (result > 0) {
				wb_state_path = wb_state_built_path;
				FV_LOGI("Found valid UFS write booster curr_buf file at %s",
								wb_state_path);
			}
		}

		if (wb_state_path == NULL) {
			FV_LOGD("Valid ufs write booster curr buffer path not known, searching for one in %d",
							UFS_WB_CURR_BUF_LIST_COUNT);
			index = find_first_valid_entry(wb_state_list, UFS_WB_CURR_BUF_LIST_COUNT);
			if (index >= 0 && index < UFS_WB_CURR_BUF_LIST_COUNT)
				wb_state_path = wb_state_list[index];
		}

		if (wb_state_path == NULL) {
			FV_LOGE("Failed to find valid wb curr_buf file %d", index);
		}
		paths_searched = 1;
	}

	if (wb_state_path == NULL) {
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(wb_state_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read file %s", wb_state_path);
		return -1;
	}

	hex_atoi(&buffer[2], &val);
	/* The actual multiplier value should come from
	 * AllocationUnitSize*SegmentSize. Hard code for now.
	 */
	return val * 4096;
}

int get_hex_from_list(char *list, char *key_str, uint64 *value)
{
	char *key_loc, *value_loc, *new_line;
	*value = 0;
	key_loc = strstr(list, key_str);
	if (key_loc == NULL) {
		FV_LOGI("Failed to find %s in the list for show_hba", key_str);
		return -1;
	}
	value_loc = key_loc + strlen(key_str) + 5;
	new_line = strstr(value_loc, "\n");
	if (new_line != NULL)
		*new_line = 0;
	hex_atoi(value_loc, value);
	if (new_line != NULL)
		*new_line = '\n';

	return 0;
}

static int get_int_from_list(char *list, char *key_str, uint64 *value)
{
	char *key_loc, *value_loc, *new_line;
	size_t key_len = strlen(key_str);
	*value = 0;
	key_loc = strstr(list, key_str);
	if (key_loc == NULL) {
		FV_LOGI("Failed to find %s in the list for show_hba", key_str);
		return -1;
	}

	value_loc = key_loc + key_len + 2;

	new_line = strstr(value_loc, "\n");
	if (new_line != NULL)
		*new_line = 0;
	*value = atol(value_loc);
	if (new_line != NULL)
		*new_line = '\n';

	return 0;
}

#define UFS_SHOW_HBA_LIST_COUNT 5
#define UFS_STATS_PATH_LIST_COUNT 3
const char *show_hba_path = NULL;
int flash_ufs_get_error_cnt(uint64 *pa_err_cnt, uint64 *dl_err_cnt,
                            uint64 *dme_err_cnt) {
	char buffer[4096];
	int result;
	int index;
	static int ufs_stats_path = 0;
	static int paths_searched = 0;
	static char show_hba_built_path[128];
	static const char *show_hba_list[UFS_SHOW_HBA_LIST_COUNT] = {
			"/sys/bus/platform/devices/1d84000.ufshc/qcom/err_count",
			"/sys/bus/platform/devices/4804000.ufshc/qcom/err_count",
			"/sys/kernel/debug/1d84000.ufshc/show_hba",
			"/sys/kernel/debug/4804000.ufshc/show_hba",
			"/sys/kernel/debug/ufshcd0/show_hba",
	};

	static const char *ufs_stats_path_list[UFS_STATS_PATH_LIST_COUNT] = {
			"/sys/kernel/debug/ufshcd/1d84000.ufs/stats",
			"/sys/kernel/debug/ufshcd/1d84000.ufshc/stats",
			"/sys/kernel/debug/ufshcd/1d44000.ufshc/stats",
	};

	if (pa_err_cnt == NULL || dl_err_cnt == NULL || dme_err_cnt == NULL) {
		FV_LOGE("Invalid parameter in %s", __FUNCTION__);
		return -1;
	}

	if ((paths_searched) == 0 && (ufs_stats_path == 0)) {
		if (show_hba_path == NULL) {
			const char *bootdev = device_properties_get_bootdevice();

			snprintf(show_hba_built_path, sizeof(show_hba_built_path),
               "/sys/kernel/debug/%s/show_hba", bootdev);
			result = read_file(show_hba_built_path, buffer, sizeof(buffer));
			if (result > 0) {
				show_hba_path = show_hba_built_path;
				FV_LOGI("Found valid UFS show_hba entry at %s", show_hba_path);
			}
		}

		if (show_hba_path == NULL) {
			FV_LOGD(
					"Valid ufs show_hba entry path not known, searching for one in %d",
					UFS_SHOW_HBA_LIST_COUNT);
			index = find_first_valid_entry(show_hba_list, UFS_SHOW_HBA_LIST_COUNT);
			if (index >= 0 && index < UFS_SHOW_HBA_LIST_COUNT)
				show_hba_path = show_hba_list[index];
		}

		if (show_hba_path == NULL) {
			FV_LOGD(
					"Valid ufs error path not found, searching for ufs stats path in %d",
					UFS_STATS_PATH_LIST_COUNT);
			index = find_first_valid_entry(ufs_stats_path_list,
                                     UFS_STATS_PATH_LIST_COUNT);
			if (index >= 0 && index < UFS_STATS_PATH_LIST_COUNT) {
				show_hba_path = ufs_stats_path_list[index];
				ufs_stats_path = true;
			}
		}

		if (show_hba_path == NULL) {
			FV_LOGE("Failed to find valid show_hba file %d", index);
		}

		paths_searched = 1;
	}

	*pa_err_cnt = 0;
	*dl_err_cnt = 0;
	*dme_err_cnt = 0;

	if (show_hba_path == NULL) {
		FV_LOGI("No entry for show_hba, will not check for pa/dl errors %d",
						UFS_SHOW_HBA_LIST_COUNT);
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(show_hba_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read file %s", show_hba_path);
		return -1;
	}

	FV_LOGD("Found ufs error count data:\n%s", buffer);

	/* show_hba does not always contain the pa/dl error count. Try reading it from
	 * the output but don't fail if it not found.
	 */
	if (ufs_stats_path) {
		get_int_from_list(buffer, "PHY Adapter Layer errors (except LINERESET)",
                      pa_err_cnt);
		get_int_from_list(buffer, "Data Link Layer errors", dl_err_cnt);
		get_int_from_list(buffer, "Generic DME errors", dme_err_cnt);
	} else {
		get_int_from_list(buffer, "pa_err_cnt_total", pa_err_cnt);
		get_int_from_list(buffer, "dl_err_cnt_total", dl_err_cnt);
		get_int_from_list(buffer, "dme_err_cnt", dme_err_cnt);
	}

	FV_LOGI(
			"pa_err_cnt_total = %llu, dl_err_cnt_total = %llu, dme_err_cnt = %llu",
			(long long unsigned int)*pa_err_cnt, (long long unsigned int)*dl_err_cnt,
			(long long unsigned int)*dme_err_cnt);

	return 0;
}

#define UFS_BER_EXCEEDED_LIST_COUNT 2
const char *ber_exceeded_path = NULL;
int flash_ufs_get_ber_exceeded(uint8 *ber_th_exceeded)
{
	char buffer[4096];
	int result;
	int index;
	static int paths_searched = 0;
	static const char *ber_exceeded_list[UFS_BER_EXCEEDED_LIST_COUNT] = {
			"/sys/bus/platform/devices/1d84000.ufshc/qcom/ber_th_exceeded",
			"/sys/bus/platform/devices/4804000.ufshc/qcom/ber_th_exceeded",
	};

	if (ber_th_exceeded == NULL) {
		FV_LOGE("Invalid parameter in %s", __FUNCTION__);
		return -1;
	}

	if (paths_searched == 0) {
		if (ber_exceeded_path == NULL) {
			FV_LOGD("Valid ufs ber_th_exceeded entry path not known, searching for one in %d",
							UFS_BER_EXCEEDED_LIST_COUNT);
			index = find_first_valid_entry(ber_exceeded_list,
                                     UFS_BER_EXCEEDED_LIST_COUNT);
			if (index >= 0 && index < UFS_BER_EXCEEDED_LIST_COUNT)
				ber_exceeded_path = ber_exceeded_list[index];
		}

		if (ber_exceeded_path == NULL) {
			FV_LOGE("Failed to find valid ber_th_exceeded file %d", index);
		}

		paths_searched = 1;
	}

	*ber_th_exceeded = 0;

	if (ber_exceeded_path == NULL) {
		FV_LOGI("No entry found for ber_th_exceeded %s", "");
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(ber_exceeded_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read file %s", ber_exceeded_path);
		return -1;
	}

	*ber_th_exceeded = atol(buffer);

	if (*ber_th_exceeded != 0 && *ber_th_exceeded != 1) {
		FV_LOGE("invalid BER threshold exceeded value %d", *ber_th_exceeded);
		return -1;
	}

	FV_LOGI("BER threshold exceeded %d", *ber_th_exceeded);

	return 0;
}

#define UFS_SPEC_VER_LIST_COUNT 5
static int flash_ufs_get_spec_version(void)
{
	char buffer[16];
	int result;
	int index;
	uint64 val = 0;
	static const char *spec_ver_path = NULL;
	static int paths_searched = 0;
	static char spec_ver_built_path[128];
	static const char *dev_descriptor_list[UFS_SPEC_VER_LIST_COUNT] = {
			"/sys/bus/platform/devices/1d84000.ufshc/device_descriptor/specification_version",
			"/sys/bus/platform/devices/4804000.ufshc/device_descriptor/specification_version",
			"/sys/bus/platform/devices/ufshcd0/attributes/device_descriptor/specification_version",
			"/sys/bus/platform/devices/1d84000.ufs/device_descriptor/specification_version",
			"/sys/bus/platform/devices/1d44000.ufs/device_descriptor/specification_version",
	};

	if (paths_searched == 0) {
		if (spec_ver_path == NULL) {
			const char *bootdev = device_properties_get_bootdevice();

			snprintf(spec_ver_built_path, sizeof(spec_ver_built_path),
               "/sys/bus/platform/devices/%s/device_descriptor/specification_version",
               bootdev);
			result = read_file(spec_ver_built_path, buffer, sizeof(buffer));
			if (result > 0) {
				spec_ver_path = spec_ver_built_path;
				FV_LOGI("Found valid UFS Spec Version file at %s", spec_ver_path);
			}
		}

		if (spec_ver_path == NULL) {
			FV_LOGD("Valid ufs spec version path not known, searching for one in %d",
							UFS_SPEC_VER_LIST_COUNT);
			index =
					find_first_valid_entry(dev_descriptor_list, UFS_SPEC_VER_LIST_COUNT);
			if (index >= 0 && index < UFS_SPEC_VER_LIST_COUNT)
				spec_ver_path = dev_descriptor_list[index];
		}

		if (spec_ver_path == NULL) {
			FV_LOGE("Failed to find valid wb curr_buf file %d", index);
		}
		paths_searched = 1;
	}

	if (spec_ver_path == NULL) {
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(spec_ver_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read file %s", spec_ver_path);
		return -1;
	}

	if (hex_atoi(&buffer[2], &val) != 0) {
		FV_LOGI("Failed to convert UFS Version %s", buffer);
		return -1;
	}

	FV_LOGI("UFS Version %s - converted 0x%llx", buffer,
					(long long unsigned int)val);
	return val;
}

/* Check if clock scale is enabled on UFS target*/
int flash_ufs_check_clkscale_enable(void)
{
	int result;
	int index;
	char buffer[64] = {0};
	static const char *clkscale_enable_path = NULL;
	static const char *path_list[CLKSCALE_ENABLE_LIST_COUNT] = {
			"/sys/bus/platform/devices/1d84000.ufshc/clkscale_enable",
			"/sys/bus/platform/devices/4804000.ufshc/clkscale_enable",
			"/sys/bus/platform/devices/1d84000.ufs/clkscale_enable",
			"/sys/bus/platform/devices/1d44000.ufs/clkscale_enable",
	};

	if (clkscale_enable_path == NULL) {
		FV_LOGI(
				"Valid ufs clock scale entry path not known, searching for one in %d",
				CLKSCALE_ENABLE_LIST_COUNT);
		index = find_first_valid_entry(path_list, CLKSCALE_ENABLE_LIST_COUNT);
		if (index >= 0 && index < CLKSCALE_ENABLE_LIST_COUNT)
			clkscale_enable_path = path_list[index];
	}

	if (clkscale_enable_path == NULL) {
		FV_LOGE("Failed to find valid clock scale enable file %d", index);
		return 0;
	}

	result = read_file(clkscale_enable_path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read %s: %d", clkscale_enable_path, result);
		return -1;
	}
	result = atol(buffer);

	FV_LOGI("UFS clock scale enable: %d", result);

	return result;
}

#define UNINITIALIZED_PATH -2
#define CLKGATE_ENABLE_LIST_COUNT 3
/* Check if clock gating is enabled on UFS target*/
int flash_ufs_check_clkgate_enable(void)
{
	int result;
	char buffer[64] = {0};
	static int index = UNINITIALIZED_PATH;
	static const char *clkgate_enable_path_list[] = {
			"/sys/bus/platform/devices/1d84000.ufshc/clkgate_enable",
			"/sys/bus/platform/devices/4804000.ufshc/clkgate_enable",
			"/sys/bus/platform/devices/1d84000.ufs/clkgate_enable",
			"/sys/bus/platform/devices/1d44000.ufs/clkgate_enable",
	};

	if (index == UNINITIALIZED_PATH) {
		index = find_first_valid_entry(clkgate_enable_path_list,
                                   CLKGATE_ENABLE_LIST_COUNT);
		if (index < 0) {
			FV_LOGE("Failed to find valid path for clkgate_enable: %d", index);
			return 0;
		}
	}

	if (index < 0)
		return 0;

	result = read_file(clkgate_enable_path_list[index], buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read %s: %d", clkgate_enable_path_list[index], result);
		return -1;
	}
	result = atol(buffer);

	FV_LOGI("UFS clkgate enable: %d", result);

	return result;
}

int flash_ufs_read_err_hist(void)
{
	char buffer[4096];
	int result;
	static int index = -1;

	if (index == -1) {
		FV_LOGD("Valid ufs err_hist path not known, searching for one in %d",
				UFS_ERR_HIST_LIST_COUNT);
		index = find_first_valid_entry(ufs_err_hist_list, UFS_ERR_HIST_LIST_COUNT);
	}

	if (index < 0 || index >= UFS_ERR_HIST_LIST_COUNT) {
		FV_LOGE("Failed to find valid err_hist file %d", index);
		return -1;
	}

	memset(buffer, 0, sizeof(buffer));
	result = read_file(ufs_err_hist_list[index], buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read err_hist file %s", ufs_err_hist_list[index]);
		return -1;
	}

	FV_LOGI("UFS Error History:\n%s", buffer);
	return 0;
}

/* Check if runtime suspend/resume operation is supported on target*/
int flash_ufs_check_runtime_pm_enable(void)
{
	int result;
	char buffer[64] = {0};
	char path[] = {"/sys/bus/scsi/devices/0:0:0:0/power/control"};

	if (get_device_type() != BOOTDEVICE_UFS)
		return 1;

	result = read_file(path, buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read %s: %d", path, result);
		return -1;
	}
	if (strncmp("on", buffer, 2) == 0)
		return 0;
	else
		return 1;
}

static const char *flash_ufs_get_bsg_path(void)
{
	static const char *bsg_path = NULL;
	static int searched = 0;
	int index;

	if (searched)
		return bsg_path;

	searched = 1;
	index = find_first_valid_entry(ufs_bsg_path_list, UFS_BSG_PATH_LIST_COUNT);
	if (index >= 0 && index < UFS_BSG_PATH_LIST_COUNT) {
		bsg_path = ufs_bsg_path_list[index];
		FV_LOGD("Found UFS BSG device at %s", bsg_path);
	} else {
		FV_LOGE("Failed to find UFS BSG device %d", 0);
	}

	return bsg_path;
}

/* Execute uic get command via lsufs.
 *
 * @param attr_id     The UniPro attribute ID to read.
 * @param direction   UIC_DIR_LOCAL to use --local flag, UIC_DIR_PEER to use --peer flag.
 * @param value[out]  The parsed attribute value.
 *
 * Returns 0 on success, -1 on error.
 */
static int flash_ufs_lsufs_uic_get(uint32 attr_id, int direction, uint64 *value)
{
	FILE *fp;
	char buffer[256] = {0};
	char command[256];
	const char *bsg_path;

	*value = 0;

	bsg_path = flash_ufs_get_bsg_path();
	if (bsg_path == NULL) {
		FV_LOGE("No BSG device found for lsufs attr 0x%04x query", attr_id);
		return -1;
	}

	snprintf(command, sizeof(command),
			"./lsufs uic --get -i 0x%04x %s --RX --lane 1 -d %s 2>/dev/null",
			attr_id, (direction == UIC_DIR_PEER) ? "--peer" : "--local", bsg_path);

	FV_LOGD("Running: %s", command);

	fp = popen(command, "r");
	if (fp == NULL) {
		FV_LOGE("Failed to popen lsufs for attr 0x%04x", attr_id);
		return -1;
	}

	while (fgets(buffer, sizeof(buffer), fp) != NULL) {
		FV_LOGD("lsufs output: %s", buffer);
		char *p = strcasestr(buffer, "= 0x");

		if (p != NULL && sscanf(p, "= 0x%llx", (unsigned long long *)value) == 1) {
			FV_LOGD("lsufs attr 0x%04x = 0x%llx",
					attr_id, (long long unsigned int)*value);
			pclose(fp);
			return 0;
		}
	}

	pclose(fp);
	FV_LOGE("Failed to parse lsufs output for attr 0x%04x", attr_id);
	return -1;
}

/* Read PA_TFS_FECErrorCount for both local and peer ends.
 * Local version is checked via PA_LocalVerInfo (0x15A9) with --local.
 * Peer version is checked via PA_LocalVerInfo (0x15A9) with --peer.
 * Each end's FEC count is read independently only if its UniPro version >= 3.0
 * (bits [3:0] >= 7).
 *
 * @param local_fec_err_cnt[out]  The local PA_TFS_FECErrorCount value.
 * @param peer_fec_err_cnt[out]   The peer PA_TFS_FECErrorCount value.
 *
 * Returns 0 if at least one end was read successfully, -1 if both failed.
 */
int flash_ufs_get_pa_tfs_fec_error_count(uint64 *local_fec_err_cnt,
					 uint64 *peer_fec_err_cnt)
{
	uint64 ver_info = 0;
	int unipro_ver;
	int local_ok = 0, peer_ok = 0;

	*local_fec_err_cnt = 0;
	*peer_fec_err_cnt = 0;

	/* Check local end UniPro version via PA_LocalVerInfo (0x15A9) */
	if (flash_ufs_lsufs_uic_get(UFS_ATTR_PA_LOCAL_VER_INFO, UIC_DIR_LOCAL,
					&ver_info) == 0) {
		unipro_ver = (int)(ver_info & 0xF);
		FV_LOGD("PA_LocalVerInfo (local) = 0x%04llx",
				(long long unsigned int)ver_info);

		if (unipro_ver >= 7) {
			/* Read local end FEC error count with --local */
			if (flash_ufs_lsufs_uic_get(UFS_ATTR_PA_TFS_FEC_ERROR_COUNT, UIC_DIR_LOCAL,
							local_fec_err_cnt) == 0) {
				FV_LOGI("Local PA_TFS_FECErrorCount = %llu",
						(long long unsigned int)*local_fec_err_cnt);
				local_ok = 1;
			} else {
				FV_LOGE("Failed to read PA_TFS_FECErrorCount (local, 0x%04x)",
						UFS_ATTR_PA_TFS_FEC_ERROR_COUNT);
			}
		} else {
			FV_LOGD("PA_LocalVerInfo (local) %d < 7, skip local PA_TFS_FECErrorCount",
					unipro_ver);
		}
	} else {
		FV_LOGE("Failed to read local UniPro version (0x%04x)", UFS_ATTR_PA_LOCAL_VER_INFO);
	}

	/* Check peer end UniPro version via PA_LocalVerInfo (0x15A9) with --peer */
	ver_info = 0;
	if (flash_ufs_lsufs_uic_get(UFS_ATTR_PA_LOCAL_VER_INFO, UIC_DIR_PEER,
					&ver_info) == 0) {
		unipro_ver = (int)(ver_info & 0xF);
		FV_LOGD("PA_LocalVerInfo (peer) = 0x%04llx",
				(long long unsigned int)ver_info);

		if (unipro_ver >= 7) {
			/* Read peer end FEC error count with --peer */
			if (flash_ufs_lsufs_uic_get(UFS_ATTR_PA_TFS_FEC_ERROR_COUNT, UIC_DIR_PEER,
							peer_fec_err_cnt) == 0) {
				FV_LOGI("Peer PA_TFS_FECErrorCount = %llu",
						(long long unsigned int)*peer_fec_err_cnt);
				peer_ok = 1;
			} else {
				FV_LOGE("Failed to read PA_TFS_FECErrorCount (peer, 0x%04x)",
						UFS_ATTR_PA_TFS_FEC_ERROR_COUNT);
			}
		} else {
			FV_LOGD("PA_LocalVerInfo (peer) %d < 7, skip peer PA_TFS_FECErrorCount",
					unipro_ver);
		}
	} else {
		FV_LOGE("Failed to read peer UniPro version (0x%04x)", UFS_ATTR_PA_LOCAL_VER_INFO);
	}

	return (local_ok || peer_ok) ? 0 : -1;
}

int flash_ufs_read_max_gear(void)
{
	char buffer[64] = {0};
	int result;
	static int index = -1;

	if (index == -1) {
		FV_LOGD("Valid ufs max_gear path not known, searching for one in %d",
				UFS_HS_GEAR_MAX_LIST_COUNT);
		index = find_first_valid_entry(hs_gear_max_list, UFS_HS_GEAR_MAX_LIST_COUNT);
	}

	if (index == -1) {
		FV_LOGE("Failed to find valid max gear file %d", index);
		return -1;
	}

	result = read_file(hs_gear_max_list[index], buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read cap gear file %d", result);
		return -1;
	}

	result = atol(buffer);
	FV_LOGI("UFS maximum gear: %d", result);

	return result;
}

/* Read the current gear from power_mode */
int flash_ufs_read_cur_gear(void)
{
	char buffer[256] = {0};
	int result;
	int gear = -1;
	static int index = -1;
	static const char *power_mode_list[UFS_POWER_MODE_LIST_COUNT] = {
		"/sys/bus/platform/devices/1d84000.ufshc/qcom/power_mode",
		"/sys/bus/platform/devices/4804000.ufshc/qcom/power_mode",
		"/sys/bus/platform/devices/1d84000.ufs/qcom/power_mode",
		"/sys/bus/platform/devices/1d44000.ufshc/qcom/power_mode",
	};

	if (index == -1) {
		FV_LOGD("Valid ufs power_mode path not known, searching for one in %d",
				UFS_POWER_MODE_LIST_COUNT);
		index = find_first_valid_entry(power_mode_list, UFS_POWER_MODE_LIST_COUNT);
	}

	if (index == -1) {
		FV_LOGE("Failed to find valid power mode file %d", index);
		return -1;
	}

	result = read_file(power_mode_list[index], buffer, sizeof(buffer));
	if (result < 0) {
		FV_LOGE("Failed to read power mode file %d", result);
		return -1;
	}

	/* The gear value is at position 14 (0-indexed) in the power_mode string */
	if (result > 14 && buffer[14] >= '0' && buffer[14] <= '9') {
		gear = buffer[14] - '0';
	} else {
		FV_LOGE("Failed to parse gear from power_mode at position 14: %s", buffer);
		return -1;
	}

	return gear;
}

/* Limit the HS gear to the specified value */
int flash_ufs_limit_hs_gear(int gear_value)
{
	char buffer[64] = {0};
	int result;
	size_t len;
	static int index = -1;

	if (index == -1) {
		FV_LOGD("Valid ufs hs_gear_limit path not known, searching for one in %d",
				UFS_HS_GEAR_MAX_LIST_COUNT);
		index = find_first_valid_entry(hs_gear_max_list, UFS_HS_GEAR_MAX_LIST_COUNT);
	}

	if (index == -1) {
		FV_LOGE("Failed to find valid hs gear limit file %d", index);
		return -1;
	}

	snprintf(buffer, sizeof(buffer), "%d", gear_value);
	len = strlen(buffer);
	if (gear_value == 0)
		result = write_file(hs_gear_max_list[index], buffer, len);
	else
		result = write_file_and_verify(hs_gear_max_list[index], buffer, len);

	if (result < 0) {
		FV_LOGE("Failed to write and verify hs gear limit file %d", result);
		return -1;
	}

	FV_LOGD("UFS HS gear limited to: %d", gear_value);

	return 0;
}

int check_gear_limit_support(void)
{
	int result, gear_limit_supported = 1;

	result = flash_ufs_limit_hs_gear(0);
	if (result < 0) {
		FV_LOGE("Failed to limit hs gear to default value %d", result);
		gear_limit_supported = 0;
	}

	return gear_limit_supported;
}
