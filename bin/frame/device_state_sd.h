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
 * 2020-10-09   wek   Remove unused functions to get list of clock rates.
 * 2016-08-10   wek   Create.
 *
 * ===========================================================================
 */

#ifndef __DEVICE_STATE_SD__
#define __DEVICE_STATE_SD__

int flash_sd_clk_rate(void);
int flash_sd_get_runtime_status(void);
int flash_sd_get_clk_status(void);
int flash_sd_get_errors(void);

#endif /* __DEVICE_STATE_SD__ */
