# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

include_guard(GLOBAL)
include(CheckIPOSupported)
include(CheckCXXCompilerFlag)

function(xscript_target_apply_lto target)
  if(NOT XSCRIPT_LTO_MODE MATCHES "^(off|thin|full|ipo|auto)$")
    message(
      FATAL_ERROR "XSCRIPT_LTO_MODE must be off, thin, full, ipo, or auto"
    )
  endif()
  if(XSCRIPT_LTO_MODE STREQUAL "off")
    return()
  endif()
  # Match Logging: instrumentation takes precedence over optimization.
  if(XSCRIPT_ENABLE_COVERAGE OR XSCRIPT_ENABLE_SANITIZER)
    message(
      STATUS "${target}: LTO skipped (coverage/sanitizer instrumentation)"
    )
    return()
  endif()
  # IPO selects the compiler's archiver as well as the compile/link flags.
  # System ar can silently omit LLVM bitcode members from static-library
  # indexes.
  check_ipo_supported(RESULT supported OUTPUT error LANGUAGES CXX)
  if(NOT supported)
    message(FATAL_ERROR "LTO is unavailable: ${error}")
  endif()
  set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
  set(mode "${XSCRIPT_LTO_MODE}")
  if(mode STREQUAL "auto")
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
      set(mode thin)
    else()
      set(mode ipo)
    endif()
  endif()
  if(mode STREQUAL "thin")
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR MSVC)
      message(
        FATAL_ERROR "Use GNU-style Clang for ThinLTO or XSCRIPT_LTO_MODE=ipo"
      )
    endif()
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    check_cxx_compiler_flag("-flto=thin" XSCRIPT_HAS_THIN_LTO)
    if(NOT XSCRIPT_HAS_THIN_LTO)
      message(FATAL_ERROR "ThinLTO is unavailable")
    endif()
    target_compile_options(${target} PRIVATE -flto=thin)
    target_link_options(${target} PRIVATE -flto=thin)
  elseif(mode STREQUAL "full" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang"
         AND NOT MSVC
  )
    target_compile_options(${target} PRIVATE -flto=full)
    target_link_options(${target} PRIVATE -flto=full)

  endif()
endfunction()
