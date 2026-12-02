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

#ifndef __DEVICE_STATE_NVME__
#define __DEVICE_STATE_NVME__

const char *flash_nvme_get_controller(void);
int flash_nvme_get_runtime_status(void);
int flash_nvme_get_errors(void);
int flash_nvme_check_clkscale_enable(void);
int flash_nvme_check_clkgate_enable(void);
int flash_nvme_check_runtime_pm_enable(void);

#endif /* __DEVICE_STATE_NVME__ */
