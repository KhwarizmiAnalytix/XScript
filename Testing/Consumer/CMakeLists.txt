cmake_minimum_required(VERSION 3.20)
project(XScriptConsumer LANGUAGES CXX)
find_package(XScript 0.2 CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE XScript::XScript)
enable_testing()
add_test(NAME consumer COMMAND consumer)
add_executable(
  pricing_consumer ../../Examples/Extension/SpecializedProvider.cpp
)
target_link_libraries(pricing_consumer PRIVATE XScript::Pricing)
add_test(NAME pricing_consumer COMMAND pricing_consumer)
if(TEST_INSTRUMENTS)
  find_package(XScript 0.2 CONFIG REQUIRED COMPONENTS Instruments)
  add_executable(installed_swap ../Cxx/TestInstruments.cpp)
  target_compile_definitions(installed_swap PRIVATE XSCRIPT_TEST_NATIVE_SWAP)
  target_link_libraries(installed_swap PRIVATE XScript::Instruments)
  add_test(NAME installed_swap COMMAND installed_swap
           WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../.."
  )
endif()
if(TEST_XGRAPH)
  find_package(XScript 0.2 CONFIG REQUIRED COMPONENTS XGraph)
  add_executable(installed_graph ../Cxx/TestXGraph.cpp)
  target_link_libraries(installed_graph PRIVATE XScript::XGraph)
  add_test(NAME installed_graph COMMAND installed_graph
           WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../.."
  )
endif()
