# Windows encoding tests. They run without the editor or its dependencies:
#   cmake -S tools/fixtures/windows -B obj/windows-tests -A x64
#   cmake --build obj/windows-tests --config Release
#   ctest --test-dir obj/windows-tests -C Release --output-on-failure
cmake_minimum_required(VERSION 3.15)
project(RevPadWindowsTests LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)

set(editorconfig "${root}/ext/editorconfig-core")
file(GLOB editorconfig_sources "${editorconfig}/src/lib/*.c")
add_library(editorconfig STATIC ${editorconfig_sources})
target_include_directories(editorconfig PRIVATE "${editorconfig}/src/auto" PUBLIC "${editorconfig}/include")
target_compile_definitions(editorconfig PRIVATE WIN32 _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
target_link_libraries(editorconfig PUBLIC shlwapi)

add_executable(encoding_regression EncodingRegression.cpp "${root}/src/TextEncoding.cpp" "${root}/ext/sktoolslib/UnicodeUtils.cpp")
target_include_directories(encoding_regression PRIVATE "${root}/src" "${root}/ext/sktoolslib")
target_compile_definitions(encoding_regression PRIVATE UNICODE _UNICODE)
target_link_libraries(encoding_regression PRIVATE editorconfig)

enable_testing()
add_test(NAME windows_encoding COMMAND encoding_regression)
