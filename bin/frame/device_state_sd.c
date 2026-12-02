/*
 * Copyright (c) 2016-2017,2020 Qualcomm Technologies, Inc.
 * All Rights Reserved.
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
2020-10-09   wek   Remove unused functions to get list of clock rates.
2017-04-19   wek   Update possible paths to get clock information.
2016-08-10   wek   Create.

===========================================================================*/


#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "fv_log.h"
#include "fv_frame.h"
#include "fv_comdef.h"

#define SD_CLK_MEASURE_LIST_COUNT 2
/* Get the clock speed of the current active device. 1 high, 0 low, -1 error.*/
int flash_sd_clk_rate(void)
{
  char buffer[64] = {0};
  int result;
  long long measure;
  static int index = -1;
  /* To get the current clock speed, use clk_measure and not clk_rate */
  const char *clk_measure_list[SD_CLK_MEASURE_LIST_COUNT] = {
    "/sys/kernel/debug/clk/gcc_sdcc1_apps_clk/clk_measure",
    "/sys/kernel/debug/clk/gcc_sdcc5_apps_clk/clk_measure"
  };

  if (index == -1)
  {
    FV_LOGD("Valid sd clk_measure path not known, searching for one %d",
            SD_CLK_MEASURE_LIST_COUNT);
    index = find_first_valid_entry(clk_measure_list, SD_CLK_MEASURE_LIST_COUNT);
  }

  if (index == -1)
  {
    FV_LOGE("Failed to find valid clock rate file %d", index);
    return -1;
  }

  result = read_file (clk_measure_list[index], buffer, sizeof(buffer));
  if (result < 0)
  {
    FV_LOGE("Failed to read clock measure file %d", result);
    return -1;
  }

  measure = atoll(buffer);
  /* Set the measure threshold for eMMC to 150MHz. */
  if (measure >= 150000000)
    result = 1;
  else
    result = 0;

  FV_LOGD("Current speed measure[%d]: %s", result, buffer);

  return result;
}

int flash_sd_get_runtime_status(void)
{
  char buffer[64] = {0};
  int result;
  const char *bootdev = device_properties_get_bootdevice();
  char path[128];
  snprintf(path, sizeof(path), "/sys/bus/platform/devices/%s/power/runtime_status", bootdev);
  result = read_file (path, buffer, sizeof(buffer));
  if (result < 0)
  {
    FV_LOGE("Failed to read runtime status file %d", result);
    return -1;
  }

  FV_LOGD("Current suspend/runtime state: %s", buffer);

  if (strncmp("active", buffer, 6) == 0)
    return 1;

  return 0;
}

#define SD_CLK_GATE_LIST_COUNT 4
int flash_sd_get_clk_status(void)
{
  char buffer[64] = {0};
  int result;
  static int index = -1;
  const char *clk_gate_list[SD_CLK_GATE_LIST_COUNT] = {
    "/sys/kernel/debug/clk/sdcc1_apps_clk_src/clk_enable_count",
    "/sys/kernel/debug/clk/gcc_sdcc1_apps_clk/enable",
    "/sys/kernel/debug/clk/gcc_sdcc1_apps_clk/clk_enable_count",
    "/sys/kernel/debug/clk/gcc_sdcc5_apps_clk/clk_enable_count"
    };

  if (index == -1)
  {
    FV_LOGD("Valid sd clk_gate path not known, searching for one %d",
            SD_CLK_GATE_LIST_COUNT);
    index = find_first_valid_entry(clk_gate_list, SD_CLK_GATE_LIST_COUNT);
  }

  if (index == -1)
  {
    FV_LOGE("Failed to find valid clock gate file %d", index);
    return -1;
  }

  result = read_file (clk_gate_list[index], buffer, sizeof(buffer));
  if (result < 0)
  {
    FV_LOGE("Failed to read clock gate state file %d", result);
    return -1;
  }

  FV_LOGD("Current clock enable state: %s", buffer);

  if (strncmp("0", buffer, 1) == 0)
    return 0;

  return 1;
}

#define SD_ERR_STATE_LIST_COUNT 7
int flash_sd_get_errors(void)
{
  char buffer[8];
  int result;
  static int index = -1;
  static const char *err_state_path = NULL;

  const char *err_state_list[SD_ERR_STATE_LIST_COUNT] = {
   "/sys/devices/platform/soc/4784000.sdhci/qcom/err_state",
   "/sys/devices/platform/soc/8804000.sdhci/qcom/err_state",
   "/sys/kernel/debug/mmc0/err_state",
   "/sys/kernel/debug/mmc1/err_state",
   "/sys/devices/platform/soc@0/7c4000.sdhci/qcom/err_state",
   "/sys/devices/platform/soc/4744000.sdhci/qcom/err_state",
   "/sys/devices/platform/soc/7c4000.sdhci/qcom/err_state"
 };

if (err_state_path == NULL)
  {
    FV_LOGD("Valid emmc err_state path not known, searching for one in %d",
            SD_ERR_STATE_LIST_COUNT);
    index = find_first_valid_entry (err_state_list, SD_ERR_STATE_LIST_COUNT);
    if (index >= 0 && index < SD_ERR_STATE_LIST_COUNT)
      err_state_path = err_state_list[index];
  }

  if (err_state_path == NULL)
  {
    FV_LOGE("Failed to find valid err_state file %d", index);
    return -1;
  }

  result = read_file (err_state_path, buffer, sizeof(buffer));
  if (result < 0)
  {
    FV_LOGE("Failed to read error state file %s", err_state_path);
    return -1;
  }

  if (buffer[0] == '0')
    return 0;
  return 1;

}
