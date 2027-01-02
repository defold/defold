// File: basisu_debug_build.h
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//    http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// The debug build banner every Basis Universal executable (basisu, basisu_unpack, basisu_pack, basisu_api_test, basisu_test, the
// examples) prints as the first line of its output, so a Debug binary is never mistaken for a Release one. Header-only, C and C++,
// no dependencies (example_capi is C, example_transcoding links only the transcoder). The Rust CLIs (rust/: xuastc-dec, rt-pack)
// print the same text when built with debug assertions (tex_files::DEBUG_BUILD_BANNER).
// The Emscripten modules (webgl/transcoder/basis_wrappers.cpp) print it once, at the first initializeBasis(), in Debug builds (the
// encoder module's CMAKE_BUILD_TYPE=Debug or SAN; the webgl transcoder module is always built with NDEBUG, so it never prints it).
//
// "Debug build" means assertions are enabled: NDEBUG is not defined in the translation unit that calls the function (each tool's
// main, or webgl/transcoder/basis_wrappers.cpp). MSVC Debug configurations and CMake Debug builds leave NDEBUG undefined; Release
// defines it. Release builds print nothing.
// The line goes to stdout before anything else, for every command (incl. -help, -version, -test and errors), and -quiet does not
// hide it: it is neither a warning nor a status message.
#pragma once

#include <stdio.h>

#define BASISU_DEBUG_BUILD_BANNER "DEBUG build (assertions enabled)"

// Call first in main() (or, in a module without one, at its first initialization). Flushes stdout so the line stays first even when
// stderr output follows.
static inline void basisu_print_debug_build_banner(void)
{
#ifndef NDEBUG
	printf("%s\n", BASISU_DEBUG_BUILD_BANNER);
	fflush(stdout);
#endif
}
