# MemoryKSU native back-end, built by build.sh through ndk-build:
#   ndk-build NDK_OUT=build/obj NDK_LIBS_OUT=build/libs
# Syntax reference: https://developer.android.com/ndk/guides/android_mk
# Toolchain configuration (ABI, API level, C++ runtime) lives in Application.mk.

LOCAL_PATH := $(call my-dir)

# build/generated holds memk_build_id.h, written by build.sh. The header is optional:
# version.h falls back to "unknown" when it is absent, so IDE builds keep working.
MEMK_GENERATED := $(LOCAL_PATH)/../build/generated

include $(CLEAR_VARS)
LOCAL_MODULE := memk-sud
LOCAL_C_INCLUDES := $(LOCAL_PATH) $(MEMK_GENERATED)
LOCAL_CPPFLAGS := -std=c++20 -Wall -Wextra -Wshadow -Werror=return-type -Werror=format -fno-omit-frame-pointer
LOCAL_SRC_FILES := \
    daemon/commands.cpp \
    daemon/main.cpp \
    daemon/state.cpp \
    daemon/supervisor.cpp \
    log/log.cpp \
    mem/memory.cpp \
    mem/process.cpp \
    mem/procmem.cpp \
    mem/regions.cpp \
    mem/selftest.cpp \
    mem/vmem.cpp \
    mem/wal.cpp \
    util/append_file.cpp \
    util/format.cpp \
    util/json.cpp

include $(BUILD_EXECUTABLE)
