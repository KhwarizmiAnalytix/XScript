# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

include_guard(GLOBAL)

function(xscript_target_apply_iwyu target)
  if(NOT XSCRIPT_ENABLE_IWYU)
    return()
  endif()
  find_program(XSCRIPT_IWYU_EXECUTABLE NAMES include-what-you-use iwyu REQUIRED)
  set_property(
    TARGET ${target} PROPERTY CXX_INCLUDE_WHAT_YOU_USE
                              "${XSCRIPT_IWYU_EXECUTABLE}"
  )
endfunction()
