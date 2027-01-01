cmake_minimum_required(VERSION 3.20)
project(XScriptPython VERSION 0.2.0 LANGUAGES CXX)

# Standalone on purpose: the core never depends on XBind or Python.
find_package(XScript 0.2 CONFIG REQUIRED)
add_library(xscript_python STATIC src/xscript_python.cpp)
set_target_properties(xscript_python PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(xscript_python PUBLIC cxx_std_20)
target_include_directories(xscript_python PUBLIC include)
target_link_libraries(xscript_python PUBLIC XScript::Pricing XScript::XScript)
