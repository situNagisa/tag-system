cmake_minimum_required(VERSION 3.28)
project(taglens LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # CDB for clice/clangd

# ---------------------------------------------------------------- library
# Header-only tag library. Linking taglens::taglens propagates everything a
# consumer needs: the include dir, C++26, and contracts.
add_library(taglens INTERFACE)
add_library(taglens::taglens ALIAS taglens)
target_include_directories(taglens INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(taglens INTERFACE cxx_std_26)
target_compile_options(taglens INTERFACE -fcontracts)

# ---------------------------------------------------------------- app layer
# The reflection JSON (src/json.hpp) needs -freflection on top.
set(APP_SOURCES
	src/http.cpp
	src/proc.cpp
	src/sync.cpp
)

add_executable(taglens_server src/main.cpp ${APP_SOURCES})
target_link_libraries(taglens_server PRIVATE taglens::taglens stdc++exp ws2_32 shell32)
target_compile_options(taglens_server PRIVATE -freflection)
target_link_options(taglens_server PRIVATE -static)  # self-contained exe

add_executable(taglens_tests tests/tests.cpp ${APP_SOURCES})
target_link_libraries(taglens_tests PRIVATE taglens::taglens stdc++exp ws2_32)
target_compile_options(taglens_tests PRIVATE -freflection)
target_link_options(taglens_tests PRIVATE -static)

# WebView2 双视图壳（win32 GUI；官方 WebView2.h 直接可编，loader 运行时加载）
add_executable(taglens_shell WIN32 src/shell.cpp)
target_link_libraries(taglens_shell PRIVATE taglens::taglens stdc++exp
	ole32 oleaut32 uuid ws2_32 shell32 gdi32 user32)
target_compile_options(taglens_shell PRIVATE -freflection -municode)
target_link_options(taglens_shell PRIVATE -static -municode)
add_custom_command(TARGET taglens_shell POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
	${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/WebView2Loader.dll
	$<TARGET_FILE_DIR:taglens_shell>)

enable_testing()
add_test(NAME taglens_tests COMMAND taglens_tests)
