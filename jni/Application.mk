# MemoryKSU toolchain configuration for ndk-build.
# Variables: https://developer.android.com/ndk/guides/application_mk

# arm64-v8a is the primary and only shipped ABI (AGENTS.md §5.1).
APP_ABI := arm64-v8a

# Android 12 is the oldest supported release (PROJECT.md).
APP_PLATFORM := android-31

# NDK libc++ linked statically: no libc++_shared.so has to be shipped in the module.
APP_STL := c++_static

# Optimised and stripped; use `ndk-build NDK_DEBUG=1` for a debuggable build.
APP_OPTIM := release

APP_CPPFLAGS := -std=c++20 -Wall -Wextra -Wshadow -Werror=return-type
