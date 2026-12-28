# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

include_guard(GLOBAL)
option(XSCRIPT_ENABLE_SANITIZER "Enable runtime sanitizers" OFF)
option(XSCRIPT_ENABLE_COVERAGE "Enable coverage instrumentation" OFF)
option(XSCRIPT_ENABLE_CLANGTIDY "Enable clang-tidy" OFF)
option(XSCRIPT_ENABLE_FIX "Apply clang-tidy fixes (explicit opt-in)" OFF)
option(XSCRIPT_ENABLE_IWYU "Enable include-what-you-use" OFF)
option(XSCRIPT_ENABLE_CACHE "Enable compiler caching" ON)
option(XSCRIPT_ENABLE_ICECC "Enable Icecream distributed compiler" OFF)
option(XSCRIPT_ENABLE_LTO "Enable interprocedural optimization" OFF)
set(XSCRIPT_CACHE_BACKEND "auto"
    CACHE STRING
          "Compiler cache backend: none, auto, ccache, sccache, buildcache"
)
set_property(
  CACHE XSCRIPT_CACHE_BACKEND PROPERTY STRINGS none auto ccache sccache
                                       buildcache
)
if(XSCRIPT_ENABLE_LTO)
  set(xscript_lto_default auto)
else()
  set(xscript_lto_default off)
endif()
set(XSCRIPT_LTO_MODE "${xscript_lto_default}"
    CACHE STRING "LTO mode: off, thin, full, ipo, auto"
)
set_property(CACHE XSCRIPT_LTO_MODE PROPERTY STRINGS off thin full ipo auto)
mark_as_advanced(
  XSCRIPT_ENABLE_CACHE XSCRIPT_CACHE_BACKEND XSCRIPT_ENABLE_ICECC
  XSCRIPT_ENABLE_CLANGTIDY XSCRIPT_ENABLE_FIX XSCRIPT_ENABLE_IWYU
)
set(XSCRIPT_CXX_STANDARD 20 CACHE STRING "C++ standard: 20 or 23")
set_property(CACHE XSCRIPT_CXX_STANDARD PROPERTY STRINGS 20 23)
if(NOT XSCRIPT_CXX_STANDARD MATCHES "^(20|23)$")
  message(
    FATAL_ERROR
      "XSCRIPT_CXX_STANDARD must be 20 or 23 (std::chrono calendar types)"
  )
endif()
set(XSCRIPT_SANITIZER_TYPE "address,undefined" CACHE STRING
                                                     "Clang/GCC sanitizer list"
)

include("${CMAKE_CURRENT_LIST_DIR}/cache.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/lto.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/sanitize.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/coverage.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/clang_tidy.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/iwyu.cmake")

function(xscript_apply_options target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  xscript_target_apply_cache(${target})
  xscript_target_apply_sanitizer(${target})
  xscript_target_apply_coverage(${target})
  xscript_target_apply_lto(${target})
  xscript_target_apply_clang_tidy(${target})
  xscript_target_apply_iwyu(${target})
endfunction()
