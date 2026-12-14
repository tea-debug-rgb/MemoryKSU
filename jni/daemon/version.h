// Version of the MemoryKSU daemon.
//
// MEMK_VERSION must equal `version=` in module.prop: tools/module_zip.py fails the build
// when they differ.
#pragma once

#define MEMK_VERSION "0.2.0"

// Build identifier ("git describe --always --dirty") written by build.sh into
// build/generated/memk_build_id.h; "unknown" outside of a build.sh run.
#if __has_include("memk_build_id.h")
#include "memk_build_id.h"
#endif
#ifndef MEMK_BUILD_ID
#define MEMK_BUILD_ID "unknown"
#endif
