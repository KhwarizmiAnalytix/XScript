cmake_minimum_required(VERSION 3.20)
project(XScript VERSION 0.1.0 LANGUAGES CXX)

include(Cmake/XScriptOptions.cmake)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_library(
  XScript src/parser.cpp src/binding.cpp src/lifecycle.cpp src/types.cpp
          src/ir.cpp src/values.cpp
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
    add_test(NAME cli COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:xscript_cli>
                              -P "${CMAKE_CURRENT_SOURCE_DIR}/Testing/cli.cmake"
             WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    )
  endif()
endif()

set(config_dir "${CMAKE_INSTALL_LIBDIR}/cmake/XScript")
install(TARGETS XScript EXPORT XScriptTargets)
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
install(FILES include/xscript/xscript.h include/xscript/ir.h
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

option(XSCRIPT_WITH_DATETIME "Enable the DateTime reference data adapter" OFF)
if(XSCRIPT_WITH_DATETIME)
  if(NOT TARGET DateTime::DateTime)
    find_package(DateTime CONFIG REQUIRED)
  endif()
  add_library(xscript_datetime INTERFACE)
  add_library(XScript::DateTime ALIAS xscript_datetime)
  set_target_properties(xscript_datetime PROPERTIES EXPORT_NAME DateTime)
  target_link_libraries(xscript_datetime INTERFACE XScript DateTime::DateTime)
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
    add_test(NAME datetime COMMAND xscript_datetime_tests)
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
  add_test(NAME ${swap_test} COMMAND test_instruments
           WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  )
  if(XSCRIPT_ENABLE_COVERAGE)
    set_tests_properties(
      contracts
      semantics
      typed
      events
      benchmark_smoke
      cli
      consumer
      ${swap_test}
      PROPERTIES ENVIRONMENT
                 "LLVM_PROFILE_FILE=${PROJECT_BINARY_DIR}/%p.profraw"
    )
  endif()
endif()
