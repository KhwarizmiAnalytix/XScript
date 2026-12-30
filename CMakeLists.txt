cmake_minimum_required(VERSION 3.20)
project(XScript VERSION 0.2.0 LANGUAGES CXX)

include(Cmake/XScriptOptions.cmake)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_library(
  XScript
  src/parser.cpp
  src/binding.cpp
  src/lifecycle.cpp
  src/types.cpp
  src/ir.cpp
  src/values.cpp
  src/executable.cpp
  src/record.cpp
)
add_library(XScript::XScript ALIAS XScript)
target_compile_features(XScript PUBLIC cxx_std_${XSCRIPT_CXX_STANDARD})
xscript_apply_options(XScript)
target_include_directories(
  XScript PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                 $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(
  XScript PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON VERSION ${PROJECT_VERSION}
                     SOVERSION 0
)
add_library(
  xscript_pricing
  src/pricing.cpp
  src/analytics.cpp
  src/pde.cpp
  src/simulation.cpp
  src/risk.cpp
  src/adjoint.cpp
  src/joint.cpp
)
add_library(XScript::Pricing ALIAS xscript_pricing)
set_target_properties(
  xscript_pricing
  PROPERTIES EXPORT_NAME Pricing
             OUTPUT_NAME XScriptPricing
             WINDOWS_EXPORT_ALL_SYMBOLS ON
             VERSION ${PROJECT_VERSION}
             SOVERSION 0
)
xscript_apply_options(xscript_pricing)
target_link_libraries(xscript_pricing PUBLIC XScript)
add_executable(xscript_cli src/main.cpp)
set_target_properties(xscript_cli PROPERTIES OUTPUT_NAME xscript)
xscript_apply_options(xscript_cli)
target_link_libraries(xscript_cli PRIVATE XScript)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
  include(CTest)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_custom_target(
      xscript_lint
      COMMAND
        "${CMAKE_COMMAND}" -E env "COMPILE_COMMANDS_DIR=${PROJECT_BINARY_DIR}"
        "${Python3_EXECUTABLE}" Scripts/lint.py --all-files
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      VERBATIM
    )
  endif()
  if(BUILD_TESTING)
    add_executable(xscript_tests Testing/Cxx/TestXScript.cpp)
    xscript_apply_options(xscript_tests)
    target_link_libraries(xscript_tests PRIVATE XScript)
    add_executable(xscript_semantics_tests Testing/Cxx/TestSemantics.cpp)
    xscript_apply_options(xscript_semantics_tests)
    target_link_libraries(xscript_semantics_tests PRIVATE XScript)
    add_test(NAME semantics COMMAND xscript_semantics_tests)
    add_executable(xscript_typed_tests Testing/Cxx/TestTyped.cpp)
    xscript_apply_options(xscript_typed_tests)
    target_link_libraries(xscript_typed_tests PRIVATE XScript)
    add_test(NAME typed COMMAND xscript_typed_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(xscript_event_tests Testing/Cxx/TestEvents.cpp)
    xscript_apply_options(xscript_event_tests)
    target_link_libraries(xscript_event_tests PRIVATE XScript)
    add_test(NAME events COMMAND xscript_event_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(xscript_executable_tests Testing/Cxx/TestExecutable.cpp)
    xscript_apply_options(xscript_executable_tests)
    target_link_libraries(xscript_executable_tests PRIVATE XScript)
    add_test(NAME executable COMMAND xscript_executable_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(xscript_pricing_tests Testing/Cxx/TestPricing.cpp)
    xscript_apply_options(xscript_pricing_tests)
    target_link_libraries(xscript_pricing_tests PRIVATE XScript::Pricing)
    add_test(NAME pricing COMMAND xscript_pricing_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(xscript_consistency_tests Testing/Cxx/TestConsistency.cpp)
    xscript_apply_options(xscript_consistency_tests)
    target_link_libraries(xscript_consistency_tests PRIVATE XScript::Pricing)
    add_test(NAME consistency COMMAND xscript_consistency_tests)
    add_executable(xscript_backward_tests Testing/Cxx/TestBackward.cpp)
    xscript_apply_options(xscript_backward_tests)
    target_link_libraries(xscript_backward_tests PRIVATE XScript::Pricing)
    add_test(NAME backward COMMAND xscript_backward_tests)
    add_executable(xscript_emit_cuda Testing/Cuda/Emulate.cpp)
    xscript_apply_options(xscript_emit_cuda)
    target_link_libraries(xscript_emit_cuda PRIVATE XScript)
    set(cuda_source "${PROJECT_BINARY_DIR}/emulated_cuda.cpp")
    add_custom_command(
      OUTPUT "${cuda_source}"
      COMMAND xscript_emit_cuda "${cuda_source}"
      DEPENDS xscript_emit_cuda Examples/TwoDateNote.trade
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      VERBATIM
    )
    add_executable(
      xscript_cuda_emulation_tests Testing/Cuda/TestEmulated.cpp
                                   "${cuda_source}"
    )
    target_link_libraries(xscript_cuda_emulation_tests PRIVATE XScript)
    add_test(NAME cuda_emulation COMMAND xscript_cuda_emulation_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(xscript_joint_tests Testing/Cxx/TestJoint.cpp)
    xscript_apply_options(xscript_joint_tests)
    target_link_libraries(xscript_joint_tests PRIVATE XScript::Pricing)
    add_test(NAME joint COMMAND xscript_joint_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(xscript_release_tests Testing/Cxx/TestRelease.cpp)
    xscript_apply_options(xscript_release_tests)
    target_link_libraries(xscript_release_tests PRIVATE XScript::Pricing)
    add_test(NAME release COMMAND xscript_release_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(
      xscript_extension_example Examples/Extension/SpecializedProvider.cpp
    )
    xscript_apply_options(xscript_extension_example)
    target_link_libraries(xscript_extension_example PRIVATE XScript::Pricing)
    add_test(NAME extension COMMAND xscript_extension_example)
    # Built with the tests so it cannot rot. The smoke run checks no timings.
    add_executable(bench_xscript Testing/Benchmark/BenchXScript.cpp)
    xscript_apply_options(bench_xscript)
    target_link_libraries(bench_xscript PRIVATE XScript)
    add_test(NAME benchmark_smoke COMMAND bench_xscript 10
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(xscript_consumer Testing/Consumer/main.cpp)
    xscript_apply_options(xscript_consumer)
    target_link_libraries(xscript_consumer PRIVATE XScript)
    add_test(NAME consumer COMMAND xscript_consumer)
    add_test(NAME contracts COMMAND xscript_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_test(NAME cli COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:xscript_cli> -DOUT=${CMAKE_CURRENT_BINARY_DIR}
                              -P "${CMAKE_CURRENT_SOURCE_DIR}/Testing/cli.cmake"
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
  endif()
endif()

set(config_dir "${CMAKE_INSTALL_LIBDIR}/cmake/XScript")
install(TARGETS XScript xscript_pricing EXPORT XScriptTargets)
if(APPLE)
  set_target_properties(
    xscript_cli PROPERTIES INSTALL_RPATH
                           "@loader_path/../${CMAKE_INSTALL_LIBDIR}"
  )
elseif(UNIX)
  set_target_properties(
    xscript_cli PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}"
  )
endif()
install(TARGETS xscript_cli)
install(
  FILES include/xscript/xscript.h
        include/xscript/ir.h
        include/xscript/executable.h
        include/xscript/kernel.h
        include/xscript/pricing.h
        include/xscript/black_scholes.h
        include/xscript/risk.h
        include/xscript/record.h
        include/xscript/joint.h
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/xscript
)
install(EXPORT XScriptTargets NAMESPACE XScript:: DESTINATION ${config_dir})
configure_package_config_file(
  Cmake/XScriptConfig.cmake.in "${PROJECT_BINARY_DIR}/XScriptConfig.cmake"
  INSTALL_DESTINATION ${config_dir}
)
write_basic_package_version_file(
  "${PROJECT_BINARY_DIR}/XScriptConfigVersion.cmake"
  COMPATIBILITY SameMinorVersion
)
install(FILES "${PROJECT_BINARY_DIR}/XScriptConfig.cmake"
              "${PROJECT_BINARY_DIR}/XScriptConfigVersion.cmake"
        DESTINATION ${config_dir}
)

option(XSCRIPT_WITH_COMPILER "Enable native compilation of kernels (POSIX)" OFF)
if(XSCRIPT_WITH_COMPILER)
  if(WIN32)
    message(FATAL_ERROR "XSCRIPT_WITH_COMPILER needs a POSIX host")
  endif()
  find_package(Threads REQUIRED)
  add_library(xscript_compiler STATIC src/compiler.cpp)
  add_library(XScript::Compiler ALIAS xscript_compiler)
  set_target_properties(
    xscript_compiler PROPERTIES EXPORT_NAME Compiler POSITION_INDEPENDENT_CODE
                                                     ON
  )
  xscript_apply_options(xscript_compiler)
  target_link_libraries(
    xscript_compiler PUBLIC XScript PRIVATE Threads::Threads ${CMAKE_DL_LIBS}
  )
  install(FILES include/xscript/compiler.h
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/xscript
  )
  install(TARGETS xscript_compiler EXPORT XScriptCompilerTargets)
  install(EXPORT XScriptCompilerTargets NAMESPACE XScript::
          DESTINATION ${config_dir}
  )
endif()

option(XSCRIPT_WITH_INSTRUMENTS "Enable the native swap adapter" OFF)
if(XSCRIPT_WITH_INSTRUMENTS)
  if(NOT TARGET Instruments::Instruments)
    find_package(Instruments CONFIG REQUIRED)
  endif()
  add_library(xscript_instruments INTERFACE)
  add_library(XScript::Instruments ALIAS xscript_instruments)
  set_target_properties(xscript_instruments PROPERTIES EXPORT_NAME Instruments)
  target_link_libraries(
    xscript_instruments INTERFACE XScript Instruments::Instruments
  )
  install(FILES include/xscript/instruments.h
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/xscript
  )
  install(TARGETS xscript_instruments EXPORT XScriptInstrumentsTargets)
  install(EXPORT XScriptInstrumentsTargets NAMESPACE XScript::
          DESTINATION ${config_dir}
  )
endif()

option(XSCRIPT_WITH_MARKET "Enable the Market fixing adapter" OFF)
if(XSCRIPT_WITH_MARKET)
  if(NOT TARGET Market::Market)
    find_package(Market CONFIG REQUIRED)
  endif()
  add_library(xscript_market INTERFACE)
  add_library(XScript::Market ALIAS xscript_market)
  set_target_properties(xscript_market PROPERTIES EXPORT_NAME Market)
  target_link_libraries(xscript_market INTERFACE XScript Market::Market)
  install(FILES include/xscript/market.h
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/xscript
  )
  install(TARGETS xscript_market EXPORT XScriptMarketTargets)
  install(EXPORT XScriptMarketTargets NAMESPACE XScript::
          DESTINATION ${config_dir}
  )
  if(TARGET xscript_tests)
    add_executable(xscript_market_tests Testing/Cxx/TestMarket.cpp)
    xscript_apply_options(xscript_market_tests)
    target_link_libraries(xscript_market_tests PRIVATE XScript::Market)
    add_test(NAME market COMMAND xscript_market_tests)
  endif()
endif()

option(XSCRIPT_WITH_XGRAPH "Enable the XGraph adapter" OFF)
if(XSCRIPT_WITH_XGRAPH)
  if(NOT TARGET XGraph::XGraph)
    find_package(XGraph CONFIG REQUIRED)
  endif()
  add_library(xscript_xgraph INTERFACE)
  add_library(XScript::XGraph ALIAS xscript_xgraph)
  set_target_properties(xscript_xgraph PROPERTIES EXPORT_NAME XGraph)
  target_link_libraries(xscript_xgraph INTERFACE xscript_pricing XGraph::XGraph)
  install(FILES include/xscript/xgraph.h
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/xscript
  )
  install(TARGETS xscript_xgraph EXPORT XScriptXGraphTargets)
  install(EXPORT XScriptXGraphTargets NAMESPACE XScript::
          DESTINATION ${config_dir}
  )
  if(TARGET xscript_tests)
    add_executable(xscript_xgraph_tests Testing/Cxx/TestXGraph.cpp)
    xscript_apply_options(xscript_xgraph_tests)
    target_link_libraries(xscript_xgraph_tests PRIVATE XScript::XGraph)
    set(xgraph_arguments)
    if(XSCRIPT_WITH_COMPILER)
      target_link_libraries(xscript_xgraph_tests PRIVATE XScript::Compiler)
      target_compile_definitions(
        xscript_xgraph_tests PRIVATE XSCRIPT_TEST_COMPILER
      )
      set(xgraph_arguments "${CMAKE_CXX_COMPILER}"
                           "${CMAKE_CURRENT_SOURCE_DIR}/include"
      )
    endif()
    add_test(NAME xgraph COMMAND xscript_xgraph_tests ${xgraph_arguments}
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
  endif()
endif()

option(XSCRIPT_WITH_DATETIME "Enable the DateTime reference data adapter" OFF)
if(XSCRIPT_WITH_DATETIME)
  if(NOT TARGET DateTime::DateTime)
    find_package(DateTime CONFIG REQUIRED)
  endif()
  add_library(xscript_datetime INTERFACE)
  add_library(XScript::DateTime ALIAS xscript_datetime)
  set_target_properties(xscript_datetime PROPERTIES EXPORT_NAME DateTime)
  target_link_libraries(xscript_datetime INTERFACE XScript DateTime::DateTime)
  target_link_libraries(xscript_cli PRIVATE DateTime::DateTime)
  target_compile_definitions(xscript_cli PRIVATE XSCRIPT_CLI_DATETIME)
  install(FILES include/xscript/datetime.h
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/xscript
  )
  install(TARGETS xscript_datetime EXPORT XScriptDateTimeTargets)
  install(EXPORT XScriptDateTimeTargets NAMESPACE XScript::
          DESTINATION ${config_dir}
  )
  if(TARGET xscript_tests)
    add_executable(xscript_datetime_tests Testing/Cxx/TestDateTime.cpp)
    xscript_apply_options(xscript_datetime_tests)
    target_link_libraries(xscript_datetime_tests PRIVATE XScript::DateTime)
    add_test(NAME datetime COMMAND xscript_datetime_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_test(NAME cli_calendar
             COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:xscript_cli>
                     -DOUT=${CMAKE_CURRENT_BINARY_DIR} -P "${CMAKE_CURRENT_SOURCE_DIR}/Testing/cli_calendar.cmake"
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
  endif()
endif()

if(TARGET xscript_tests)
  add_executable(test_instruments Testing/Cxx/TestInstruments.cpp)
  xscript_apply_options(test_instruments)
  if(XSCRIPT_WITH_INSTRUMENTS)
    target_compile_definitions(
      test_instruments PRIVATE XSCRIPT_TEST_NATIVE_SWAP
    )
    target_link_libraries(test_instruments PRIVATE XScript::Instruments)
    set(swap_test native_swap)
  else()
    target_link_libraries(test_instruments PRIVATE XScript)
    set(swap_test swap_terms)
  endif()
  if(XSCRIPT_WITH_COMPILER)
    # The same tests again, also running every path through native code.
    add_executable(xscript_compiler_tests Testing/Cxx/TestExecutable.cpp)
    xscript_apply_options(xscript_compiler_tests)
    target_compile_definitions(
      xscript_compiler_tests
      PRIVATE XSCRIPT_TEST_COMPILER="${CMAKE_CXX_COMPILER}"
              XSCRIPT_TEST_INCLUDE="${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(xscript_compiler_tests PRIVATE XScript::Compiler)
    add_test(NAME compiler COMMAND xscript_compiler_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    # Monte Carlo again, on native kernels.
    add_executable(xscript_native_pricing_tests Testing/Cxx/TestPricing.cpp)
    xscript_apply_options(xscript_native_pricing_tests)
    target_compile_definitions(
      xscript_native_pricing_tests
      PRIVATE XSCRIPT_TEST_COMPILER="${CMAKE_CXX_COMPILER}"
              XSCRIPT_TEST_INCLUDE="${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(
      xscript_native_pricing_tests PRIVATE XScript::Pricing XScript::Compiler
    )
    add_test(NAME native_pricing COMMAND xscript_native_pricing_tests
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(bench_kernels Testing/Benchmark/BenchKernels.cpp)
    xscript_apply_options(bench_kernels)
    target_compile_definitions(
      bench_kernels
      PRIVATE XSCRIPT_TEST_COMPILER="${CMAKE_CXX_COMPILER}"
              XSCRIPT_TEST_INCLUDE="${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(bench_kernels PRIVATE XScript::Compiler)
  endif()
  add_test(NAME ${swap_test} COMMAND test_instruments
           WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  )
  if(XSCRIPT_ENABLE_COVERAGE)
    set_tests_properties(
      contracts
      semantics
      typed
      events
      executable
      pricing
      backward
      release
      joint
      extension
      cuda_emulation
      benchmark_smoke
      cli
      consumer
      ${swap_test}
      PROPERTIES ENVIRONMENT
                 "LLVM_PROFILE_FILE=${PROJECT_BINARY_DIR}/%p.profraw"
    )
  endif()
endif()
