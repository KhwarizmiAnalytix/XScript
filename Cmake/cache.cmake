# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

include_guard(GLOBAL)

# Like Logging, launchers belong to project targets, never dependency targets.
function(xscript_target_apply_cache target)
  if(NOT XSCRIPT_ENABLE_CACHE AND NOT XSCRIPT_ENABLE_ICECC)
    return()
  endif()
  if(NOT XSCRIPT_CACHE_BACKEND MATCHES
     "^(none|auto|ccache|sccache|buildcache)$"
  )
    message(
      FATAL_ERROR "Invalid XSCRIPT_CACHE_BACKEND: ${XSCRIPT_CACHE_BACKEND}"
    )
  endif()
  if(XSCRIPT_ENABLE_ICECC)
    if(XSCRIPT_ENABLE_CACHE AND NOT XSCRIPT_CACHE_BACKEND MATCHES
                                "^(auto|none)$"
    )
      message(
        WARNING "Disable Icecc to verify ${XSCRIPT_CACHE_BACKEND} caching"
      )
    endif()
    find_program(XSCRIPT_ICECC_EXECUTABLE NAMES icecc REQUIRED)
    set_property(
      TARGET ${target} PROPERTY CXX_COMPILER_LAUNCHER
                                "${XSCRIPT_ICECC_EXECUTABLE}"
    )
  elseif(NOT XSCRIPT_CACHE_BACKEND STREQUAL "none")
    if(XSCRIPT_CACHE_BACKEND STREQUAL "auto")
      find_program(
        XSCRIPT_AUTO_CACHE_EXECUTABLE NAMES ccache sccache buildcache
      )
      set(cache_program "${XSCRIPT_AUTO_CACHE_EXECUTABLE}")
    else()
      string(TOUPPER "${XSCRIPT_CACHE_BACKEND}" backend)
      find_program(
        XSCRIPT_${backend}_EXECUTABLE NAMES ${XSCRIPT_CACHE_BACKEND} REQUIRED
      )
      set(cache_program "${XSCRIPT_${backend}_EXECUTABLE}")
    endif()
    if(cache_program)
      set_property(
        TARGET ${target} PROPERTY CXX_COMPILER_LAUNCHER "${cache_program}"
      )
    endif()
  endif()
endfunction()
