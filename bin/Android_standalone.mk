LOCAL_PATH:= $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE            := flashval
LOCAL_MODULE_TAGS       := optional
LOCAL_CFLAGS            := -O2
LOCAL_C_INCLUDES        += frame/
LOCAL_SRC_FILES         += frame/main.c
LOCAL_SRC_FILES         += frame/device_state.c
LOCAL_SRC_FILES         += frame/device_state_ufs.c
LOCAL_SRC_FILES         += frame/device_state_sd.c
LOCAL_SRC_FILES         += frame/device_state_nvme.c
LOCAL_SRC_FILES         += frame/io_sum.c
LOCAL_SRC_FILES         += frame/fv_barrier.c
LOCAL_SRC_FILES         += frame/fv_multithread_rw.c
LOCAL_SRC_FILES         += frame/tests/clock_gating_verify.c
LOCAL_SRC_FILES         += frame/tests/clock_scaling_verify.c
LOCAL_SRC_FILES         += frame/tests/clock_scaling_writes.c
LOCAL_SRC_FILES         += frame/tests/discard_ioctl.c
LOCAL_SRC_FILES         += frame/tests/read_disturb_boot.c
LOCAL_SRC_FILES         += frame/tests/rpmb_concurrency.c
LOCAL_SRC_FILES         += frame/tests/storage_bench_mt.c
LOCAL_SRC_FILES         += frame/tests/suspend_verify.c
LOCAL_SRC_FILES         += frame/tests/template_test.c
LOCAL_SRC_FILES         += frame/tests/writeb_unmap_read.c
LOCAL_PRELINK_MODULE    := false
LOCAL_LDLIBS            := -llog

ifeq ($(TARGET_ARCH_ABI),armeabi-v7a)
    LOCAL_CFLAGS += -DARMEABI_V7A
endif

# The minimum supported API is XX !!!
APP_PLATFORM    := android-16

# ABIs for all supported 32-bit and 64-bit ARM arch
APP_ABI         := arm64-v8a armeabi-v7a

# Release by default
APP_OPTIM       := release

include $(BUILD_EXECUTABLE)


#Executable to fill disk.
include $(CLEAR_VARS)
LOCAL_MODULE            := fill_disk
LOCAL_MODULE_TAGS       := optional
LOCAL_CFLAGS            := -O2
LOCAL_C_INCLUDES        += frame/
LOCAL_SRC_FILES         += frame/main_fill_disk.c
LOCAL_PRELINK_MODULE    := false

# The minimum supported API is XX !!!
APP_PLATFORM    := android-16

# ABIs for all supported 32-bit and 64-bit ARM arch
APP_ABI         := arm64-v8a armeabi-v7a

# Release by default
APP_OPTIM       := release

include $(BUILD_EXECUTABLE)

