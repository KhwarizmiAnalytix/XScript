# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

include_guard(GLOBAL)

function(xscript_target_apply_sanitizer target)
  if(NOT XSCRIPT_ENABLE_SANITIZER)
    return()
  endif()
  if(MSVC OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    message(
      FATAL_ERROR "XSCRIPT_ENABLE_SANITIZER requires GCC or GNU-style Clang"
    )
  endif()
  target_compile_options(
    ${target} PUBLIC "-fsanitize=${XSCRIPT_SANITIZER_TYPE}"
                     -fno-omit-frame-pointer
  )
  target_link_options(${target} PUBLIC "-fsanitize=${XSCRIPT_SANITIZER_TYPE}")
endfunction()
