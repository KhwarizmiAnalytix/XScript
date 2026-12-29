cmake_minimum_required(VERSION 3.20)
project(XScriptXBench LANGUAGES CXX)

# Standalone: needs an XScript installation with the compiler, and XBench.
find_package(XScript 0.2 CONFIG REQUIRED COMPONENTS Compiler)
find_package(XBench REQUIRED)
add_executable(xscript_xbench benchmark.cpp)
target_compile_definitions(
  xscript_xbench
  PRIVATE XSCRIPT_BENCH_COMPILER="${CMAKE_CXX_COMPILER}"
          XSCRIPT_BENCH_INCLUDE="${XScript_DIR}/../../../include"
)
target_link_libraries(
  xscript_xbench PRIVATE XScript::Pricing XScript::Compiler XBench::XBench
)
