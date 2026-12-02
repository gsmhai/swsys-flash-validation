/*
 * Copyright (c) 2016 Qualcomm Technologies, Inc.  All Rights Reserved.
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
 * 2017-01-19   wek   Add more log types and fix printing info as errors
 * 2016-07-07   wek   Add support to log to logcat on android.
 * 2016-06-03   wek   Yet another test framework.
 *
 * ===========================================================================
 */

#ifndef __FV_LOG_H__
#define __FV_LOG_H__
#include <stdio.h>
#include <string.h>
#include <errno.h>
#define LEN_ERRNO_LOG_STR      20 /* Length of buffers to hold the string for errornum. */
#ifdef __ANDROID__

#define APP_NAME "flashval"

#include <android/log.h>

#define FV_LOGF(string, ...) do {                                                                         \
		printf("FATAL:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);   \
		__android_log_print(ANDROID_LOG_FATAL, APP_NAME, "%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);                  \
	} while (0)
#define FV_LOGE(string, ...) do {                                                                         \
		printf("ERROR:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);   \
		__android_log_print(ANDROID_LOG_ERROR, APP_NAME, "%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);                  \
	} while (0)
#define FV_LOGERRNO(string, ...) do {                                                                         \
		char errno_str[LEN_ERRNO_LOG_STR];                                         \
		errno_str[0] = 0;                                                          \
		strerror_r(errno, errno_str, LEN_ERRNO_LOG_STR);                           \
		printf("ERROR:%s:%d errno(%d)%s - " string "\n", __FUNCTION__, __LINE__, errno, errno_str, __VA_ARGS__);                                     \
		__android_log_print(ANDROID_LOG_ERROR, APP_NAME, "%s:%d errno(%d)%s - " string "\n", __FUNCTION__, __LINE__, errno, errno_str, __VA_ARGS__);              \
	} while (0)

#define FV_LOGW(string, ...) do {                                                                         \
		printf("WARN:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);    \
		__android_log_print(ANDROID_LOG_WARN, APP_NAME, "%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);                  \
	} while (0)
#define FV_LOGI(string, ...)  do {                                                                         \
		printf("INFO:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);    \
		__android_log_print(ANDROID_LOG_INFO, APP_NAME, "%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__);                  \
	} while (0)
#define FV_LOGD(string, ...)  do {} while (0)
/*    printf("DEBUG:%s:%d "string"\n", __FUNCTION__, __LINE__, __VA_ARGS__); \
 * __android_log_print(ANDROID_LOG_DEBUG, APP_NAME, "%s:%d
 * "string"\n", __FUNCTION__, __LINE__, __VA_ARGS__); \ }while(0)
 */
#define FV_LOGV(string, ...)  do {} while (0)
/*    printf("VERBOSE:%s:%d "string"\n", __FUNCTION__, __LINE__, __VA_ARGS__); \
 * __android_log_print(ANDROID_LOG_VERBOSE, APP_NAME, "%s:%d
 * "string"\n", __FUNCTION__, __LINE__, __VA_ARGS__); \ }while(0)
 */

#else

#define FV_LOGF(string, ...)  printf("FATAL:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__)
#define FV_LOGE(string, ...)  printf("ERROR:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__)
#define FV_LOGERRNO(string, ...) do {                                                                         \
		char errno_str[LEN_ERRNO_LOG_STR];                                         \
		errno_str[0] = 0;                                                          \
		strerror_r(errno, errno_str, LEN_ERRNO_LOG_STR);                           \
		printf("ERROR:%s:%d errno(%d)%s - " string "\n", __FUNCTION__, __LINE__, errno, errno_str, __VA_ARGS__);                                     \
	} while (0)
#define FV_LOGW(string, ...)  printf("WARN:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__)
#define FV_LOGI(string, ...)  printf("INFO:%s:%d " string "\n", __FUNCTION__, __LINE__, __VA_ARGS__)
#define FV_LOGD(string, ...)  do {} while (0)

/*printf("DEBUG:%s:%d "string"\n", __FUNCTION__, __LINE__, __VA_ARGS__)*/

#define FV_LOGV(string, ...)  do {} while (0)

/*printf("VERBOSE:%s:%d "string"\n", __FUNCTION__, __LINE__, __VA_ARGS__) */

#endif

#endif /* __FV_LOG_H__ */
