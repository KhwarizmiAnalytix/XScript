cmake_minimum_required(VERSION 3.20)
project(TradeScript VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_library(TradeScript src/parser.cpp src/lifecycle.cpp src/values.cpp)
add_library(TradeScript::TradeScript ALIAS TradeScript)
target_compile_features(TradeScript PUBLIC cxx_std_20)
target_include_directories(TradeScript PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
set_target_properties(TradeScript PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON
    VERSION ${PROJECT_VERSION} SOVERSION 0)
add_executable(tradescript_cli src/main.cpp)
set_target_properties(tradescript_cli PROPERTIES OUTPUT_NAME tradescript)
target_link_libraries(tradescript_cli PRIVATE TradeScript)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    include(CTest)
    if(BUILD_TESTING)
        add_executable(tradescript_tests Testing/Cxx/TestTradeScript.cpp)
        target_link_libraries(tradescript_tests PRIVATE TradeScript)
        add_test(NAME contracts COMMAND tradescript_tests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME cli COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:tradescript_cli>
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/Testing/cli.cmake"
                 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
endif()

set(config_dir "${CMAKE_INSTALL_LIBDIR}/cmake/TradeScript")
install(TARGETS TradeScript EXPORT TradeScriptTargets)
if(APPLE)
    set_target_properties(tradescript_cli PROPERTIES INSTALL_RPATH "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
elseif(UNIX)
    set_target_properties(tradescript_cli PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()
install(TARGETS tradescript_cli)
install(FILES include/tradescript/tradescript.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/tradescript)
install(EXPORT TradeScriptTargets NAMESPACE TradeScript:: DESTINATION ${config_dir})
configure_package_config_file(Cmake/TradeScriptConfig.cmake.in
    "${PROJECT_BINARY_DIR}/TradeScriptConfig.cmake" INSTALL_DESTINATION ${config_dir})
write_basic_package_version_file("${PROJECT_BINARY_DIR}/TradeScriptConfigVersion.cmake"
    COMPATIBILITY SameMinorVersion)
install(FILES "${PROJECT_BINARY_DIR}/TradeScriptConfig.cmake"
    "${PROJECT_BINARY_DIR}/TradeScriptConfigVersion.cmake" DESTINATION ${config_dir})

option(TRADESCRIPT_WITH_INSTRUMENTS "Enable the native swap adapter" OFF)
if(TRADESCRIPT_WITH_INSTRUMENTS)
    if(NOT TARGET Instruments::Instruments)
        find_package(Instruments CONFIG REQUIRED)
    endif()
    add_library(tradescript_instruments INTERFACE)
    add_library(TradeScript::Instruments ALIAS tradescript_instruments)
    set_target_properties(tradescript_instruments PROPERTIES EXPORT_NAME Instruments)
    target_link_libraries(tradescript_instruments INTERFACE TradeScript Instruments::Instruments)
    install(FILES include/tradescript/instruments.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/tradescript)
    install(TARGETS tradescript_instruments EXPORT TradeScriptInstrumentsTargets)
    install(EXPORT TradeScriptInstrumentsTargets NAMESPACE TradeScript:: DESTINATION ${config_dir})
    if(BUILD_TESTING AND CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
        add_executable(test_instruments Testing/Cxx/TestInstruments.cpp)
        target_link_libraries(test_instruments PRIVATE TradeScript::Instruments)
        add_test(NAME native_swap COMMAND test_instruments WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
endif()
