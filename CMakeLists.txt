cmake_minimum_required(VERSION 3.15)
project(taglens CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  add_compile_options(/utf-8)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

add_library(taglens_core src/core.cpp)
target_include_directories(taglens_core PUBLIC src)

add_executable(taglens_server src/main.cpp src/http.cpp)
target_link_libraries(taglens_server PRIVATE taglens_core)
if(WIN32)
  target_link_libraries(taglens_server PRIVATE ws2_32)
endif()

enable_testing()
add_executable(taglens_tests src/tests.cpp)
target_link_libraries(taglens_tests PRIVATE taglens_core)
add_test(NAME core COMMAND taglens_tests)
