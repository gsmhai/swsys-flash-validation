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
 * 2016-08-09   wek   Create. Move UFS specifics to a single file.
 *
 * ===========================================================================
 */

#ifndef __DEVICE_STATE_UFS__
#define __DEVICE_STATE_UFS__

int flash_ufs_clk_rate(void);
int flash_ufs_get_runtime_status(void);
int flash_ufs_get_clk_status(void);
int flash_ufs_check_clkgate_enable(void);
int flash_ufs_check_runtime_pm_enable(void);
int flash_ufs_get_errors(void);
int flash_ufs_get_write_booster_buffer_wb_avail(void);
int flash_ufs_get_write_booster_shared_alloc_units(void);
int flash_ufs_get_write_booster_buffer_curr_size_kb(void);
int flash_ufs_get_write_booster_buffer_status(void);
int flash_ufs_get_write_booster_life_consumed(void);
int flash_ufs_get_error_cnt(uint64 *pa_err_cnt, uint64 *dl_err_cnt,
                            uint64 *dme_err_cnt);
int flash_ufs_get_ber_exceeded(uint8 *ber_th_exceeded);
int flash_ufs_check_clkscale_enable(void);
int flash_ufs_read_err_hist(void);
int flash_ufs_read_max_gear(void);
int flash_ufs_read_cur_gear(void);
int flash_ufs_limit_hs_gear(int gear_value);
int check_gear_limit_support(void);

/* Read PA_TFS_FECErrorCount via lsufs for both local and peer ends. */
int flash_ufs_get_pa_tfs_fec_error_count(uint64 *local_fec_err_cnt,
                                         uint64 *peer_fec_err_cnt);

#endif /* __DEVICE_STATE_UFS__ */
