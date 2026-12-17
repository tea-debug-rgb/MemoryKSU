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
LOCAL_C_INCLUDES := $(LOCAL_PATH) $(LOCAL_PATH)/lua54 $(MEMK_GENERATED)
LOCAL_CPPFLAGS := -std=c++20 -Wall -Wextra -Wshadow -Werror=return-type -Werror=format -fno-omit-frame-pointer
# Official Lua supports C++ exceptions (manual §4.6); required for binding RAII unwinding.
LOCAL_CFLAGS := -x c++ -std=c++20 -fexceptions
LOCAL_CPP_FEATURES := exceptions
LOCAL_SRC_FILES := \
    bridge/bridge.cpp \
    bridge/bridge_io.cpp \
    bridge/bridge_log.cpp \
    bridge/bridge_mem.cpp \
    bridge/bridge_script.cpp \
    bridge/bridge_ui.cpp \
    daemon/commands.cpp \
    daemon/main.cpp \
    daemon/state.cpp \
    daemon/supervisor.cpp \
    ipc/server.cpp \
    log/log.cpp \
    mem/memory.cpp \
    mem/process.cpp \
    mem/procmem.cpp \
    mem/regions.cpp \
    mem/selftest.cpp \
    mem/vmem.cpp \
    mem/wal.cpp \
    pattern/memory_api.cpp \
    pattern/elf_offset.cpp \
    perms/engine.cpp \
    perms/store.cpp \
    script/activity.cpp \
    script/host.cpp \
    script/manifest.cpp \
    script/scheduler.cpp \
    util/append_file.cpp \
    util/format.cpp \
    util/files.cpp \
    util/json.cpp \
    lua54/lapi.c \
    lua54/lauxlib.c \
    lua54/lbaselib.c \
    lua54/lcode.c \
    lua54/lctype.c \
    lua54/ldebug.c \
    lua54/ldo.c \
    lua54/ldump.c \
    lua54/lfunc.c \
    lua54/lgc.c \
    lua54/llex.c \
    lua54/lmathlib.c \
    lua54/lmem.c \
    lua54/lobject.c \
    lua54/lopcodes.c \
    lua54/lparser.c \
    lua54/lstate.c \
    lua54/lstring.c \
    lua54/lstrlib.c \
    lua54/ltable.c \
    lua54/ltablib.c \
    lua54/ltm.c \
    lua54/lundump.c \
    lua54/lutf8lib.c \
    lua54/lvm.c \
    lua54/lzio.c

# M8 transport and tool dispatch are compiled into the same permissioned daemon.
LOCAL_SRC_FILES += \
    mcp/auth.cpp \
    mcp/http.cpp \
    mcp/json.cpp \
    mcp/jsonrpc.cpp \
    mcp/tools.cpp

include $(BUILD_EXECUTABLE)
