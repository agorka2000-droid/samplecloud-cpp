# samplecloud-cpp: C++ client library for the sample.cloud API.
#
#   add_subdirectory(samplecloud-cpp)   or FetchContent, then
#   target_link_libraries(app PRIVATE samplecloud::samplecloud)
#
# Dependencies: nlohmann/json (found or fetched), the OS HTTP stack (WinHTTP on Windows, libcurl on
# macOS and Linux), and on macOS the Security framework (Keychain).

cmake_minimum_required(VERSION 3.21)
project(samplecloud VERSION 0.1.0 LANGUAGES CXX)

option(SAMPLECLOUD_BUILD_TESTS "Build the unit tests" ${PROJECT_IS_TOP_LEVEL})
option(SAMPLECLOUD_BUILD_EXAMPLES "Build the samplecloud-demo command-line example" ${PROJECT_IS_TOP_LEVEL})

include(cmake/Dependencies.cmake)

add_library(samplecloud STATIC
    include/samplecloud/auth.h
    include/samplecloud/client.h
    include/samplecloud/http.h
    include/samplecloud/kits.h
    include/samplecloud/library.h
    include/samplecloud/models.h
    include/samplecloud/paths.h
    include/samplecloud/result.h
    include/samplecloud/samplecloud.h
    include/samplecloud/sha256.h
    src/client.cpp
    src/common.cpp
    src/download.cpp
    src/json_util.h
    src/kits.cpp
    src/library.cpp
    src/models.cpp
    src/paths.cpp
    src/sha256.cpp
    src/token_store.cpp
    src/unicode.cpp
    src/unicode.h
)
add_library(samplecloud::samplecloud ALIAS samplecloud)
target_include_directories(samplecloud PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(samplecloud PUBLIC cxx_std_17)
target_compile_definitions(samplecloud PRIVATE SAMPLECLOUD_VERSION="${PROJECT_VERSION}")
# Plugins link it into a shared module.
set_target_properties(samplecloud PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(samplecloud PUBLIC nlohmann_json::nlohmann_json)

find_package(Threads REQUIRED)
target_link_libraries(samplecloud PUBLIC Threads::Threads)

if(WIN32)
    target_sources(samplecloud PRIVATE src/http_winhttp.cpp)
    target_link_libraries(samplecloud PRIVATE winhttp advapi32 shell32 ole32 normaliz)
    target_compile_definitions(samplecloud PRIVATE UNICODE _UNICODE)
else()
    find_package(CURL REQUIRED)
    target_sources(samplecloud PRIVATE src/http_curl.cpp)
    target_link_libraries(samplecloud PRIVATE CURL::libcurl)
    if(APPLE)
        target_link_libraries(samplecloud PRIVATE "-framework Security" "-framework CoreFoundation")
    endif()
endif()

if(MSVC)
    target_compile_options(samplecloud PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(samplecloud PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(SAMPLECLOUD_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(SAMPLECLOUD_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
