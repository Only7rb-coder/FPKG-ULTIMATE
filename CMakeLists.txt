cmake_minimum_required(VERSION 3.20)
project(PKGi_Ultimate VERSION 1.0.0 LANGUAGES C CXX)

# ------------------------------------------------------------------
# Build Options
# ------------------------------------------------------------------
option(PKGI_BUILD_TESTS "Build test suite" ON)
option(PKGI_ENABLE_PS4_TOOLCHAIN "Enable PS4 toolchain support" OFF)

# ------------------------------------------------------------------
# Build Type
# ------------------------------------------------------------------
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

# ------------------------------------------------------------------
# Compiler Settings
# ------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4)
    add_compile_options(/permissive-)
    # Disable warnings that are not errors
    add_compile_options(/wd4267)  # size_t to int conversion
    add_compile_options(/wd4244)  # type conversion
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
    add_compile_options(-Wno-unused-parameter)
endif()

# ------------------------------------------------------------------
# Dependencies
# ------------------------------------------------------------------
find_package(SDL2 REQUIRED)
find_package(Freetype REQUIRED)
find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED)

# ------------------------------------------------------------------
# Source Files
# ------------------------------------------------------------------
set(SOURCES
    src/main.cpp
    src/core/types.cpp
    src/core/zip_extractor.cpp
    src/core/url_validator.cpp
    src/core/fs_utils.cpp
    src/core/crypto.cpp
    src/core/logger.cpp
    src/core/ps4_notify.cpp
    src/catalog/json_parser.cpp
    src/catalog/builtin_sources.cpp
    src/catalog/catalog_manager.cpp
    src/download/download_manager.cpp
    src/net/http_client.cpp
    src/storage/settings_manager.cpp
    src/storage/local_database.cpp
    src/storage/image_cache.cpp
    src/ui/renderer.cpp
    src/ui/app.cpp
    src/ui/virtual_keyboard.cpp
    src/input/input_manager.cpp
    src/goldhen/goldhen_manager.cpp
)

set(HEADERS
    include/pkgi/core/types.hpp
    include/pkgi/core/zip_extractor.hpp
    include/pkgi/core/url_validator.hpp
    include/pkgi/core/fs_utils.hpp
    include/pkgi/core/crypto.hpp
    include/pkgi/core/logger.hpp
    include/pkgi/core/ps4_notify.hpp
    include/pkgi/catalog/json_parser.hpp
    include/pkgi/catalog/builtin_sources.hpp
    include/pkgi/catalog/catalog_manager.hpp
    include/pkgi/download/download_manager.hpp
    include/pkgi/net/http_client.hpp
    include/pkgi/storage/settings_manager.hpp
    include/pkgi/storage/local_database.hpp
    include/pkgi/storage/image_cache.hpp
    include/pkgi/ui/renderer.hpp
    include/pkgi/ui/app.hpp
    include/pkgi/ui/virtual_keyboard.hpp
    include/pkgi/input/input_manager.hpp
    include/pkgi/goldhen/goldhen_manager.hpp
)

# ------------------------------------------------------------------
# Library Target
# ------------------------------------------------------------------
add_library(pkgi_lib STATIC ${SOURCES})
target_include_directories(pkgi_lib PUBLIC
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/third_party/yyjson
    ${CMAKE_SOURCE_DIR}/third_party/stb
)
target_link_libraries(pkgi_lib
    SDL2::SDL2
    Freetype::Freetype
    CURL::libcurl
    OpenSSL::SSL
    OpenSSL::Crypto
)

# ------------------------------------------------------------------
# Test Files
# ------------------------------------------------------------------
if(PKGI_BUILD_TESTS)
    enable_testing()
    
    # YYJSON library
    add_library(yyjson STATIC third_party/yyjson/yyjson.c)
    target_include_directories(yyjson PUBLIC third_party/yyjson)
    
    # Test executable
    add_executable(pkgi_tests
        tests/test_main.cpp
        tests/test_url_and_crypto.cpp
        tests/test_json_parser.cpp
        tests/test_catalog_and_offline.cpp
        tests/test_download_manager.cpp
        tests/test_controller_and_ui.cpp
        tests/test_goldhen.cpp
    )
    
    target_link_libraries(pkgi_tests
        pkgi_lib
        yyjson
        SDL2::SDL2
        Freetype::Freetype
        CURL::libcurl
        OpenSSL::SSL
        OpenSSL::Crypto
    )
    
    # Test executable
    add_executable(pkgi_ultimate
        src/main.cpp
    )
    
    target_link_libraries(pkgi_ultimate
        pkgi_lib
        SDL2::SDL2
        Freetype::Freetype
        CURL::libcurl
        OpenSSL::SSL
        OpenSSL::Crypto
    )
    
    # Add tests to CTest
    include(CTest)
    add_test(NAME pkgi_all_tests COMMAND pkgi_tests)
endif()

# ------------------------------------------------------------------
# Installation
# ------------------------------------------------------------------
install(TARGETS pkgi_ultimate
    RUNTIME DESTINATION bin
)

# ------------------------------------------------------------------
# PS4 Toolchain (optional)
# ------------------------------------------------------------------
if(PKGI_ENABLE_PS4_TOOLCHAIN)
    message(STATUS "PS4 toolchain enabled")
    # TODO: Add PS4 toolchain configuration
endif()

# ------------------------------------------------------------------
# Output Info
# ------------------------------------------------------------------
message(STATUS "Project: ${PROJECT_NAME}")
message(STATUS "Version: ${PROJECT_VERSION}")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C++ Standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "Install prefix: ${CMAKE_INSTALL_PREFIX}")