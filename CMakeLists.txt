cmake_minimum_required(VERSION 3.25)
# The release version comes from a git tag, tools/dev.py passes it. This one is only for builds without tags
set(VRX_VERSION 0.1.0 CACHE STRING "Version: three numbers separated by dots")
project(vrx VERSION ${VRX_VERSION} LANGUAGES C CXX)
# The log always names the commit. Everything except a release also shows it after the version: such builds repeat the number of
# the last release. tools/dev.py passes both
set(VRX_COMMIT "unknown commit" CACHE STRING "Commit this is built from")
option(VRX_RELEASE "A release: outside the log only the number is shown" OFF)
set(VRX_FULL_VERSION "${PROJECT_VERSION} (${VRX_COMMIT})")
if(VRX_RELEASE)
    set(VRX_VERSION_TEXT ${PROJECT_VERSION})
else()
    set(VRX_VERSION_TEXT ${VRX_FULL_VERSION})
endif()

option(VRX_APP "Qt app" ON)
option(VRX_DEV "Development build: tests, simulator, substitute states. Does not go into packages" OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

# The minimum CPU on x64 has AVX2 (Haswell, Zen). The Android emulator guarantees only SSE4.2.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$" AND NOT ANDROID)
    set(VRX_CPU_OPTIONS -mavx2 -mfma)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # what nothing refers to stays out of the programs. Android's toolchain does the same itself
    add_compile_options(-ffunction-sections -fdata-sections)
    add_link_options(-Wl,--gc-sections)
elseif(APPLE)
    add_link_options(-Wl,-dead_strip)
endif()

find_package(Threads REQUIRED)
add_subdirectory(third_party)
set(CMAKE_CXX_EXTENSIONS OFF)   # third-party code needs GNU extensions, ours does not
if(WIN32)   # exe and dll side by side: this way the app runs straight from the build folder
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    set(CMAKE_SHARED_LIBRARY_PREFIX "")
endif()
if(VRX_DEV)
    add_compile_definitions(VRX_DEV)
endif()
add_subdirectory(core)
if(NOT ANDROID)
    add_subdirectory(tools/cli)
endif()
if(NOT ANDROID AND NOT APPLE)   # macOS gives access to the adapter without a driver or permissions
    add_subdirectory(tools/setup)
endif()
if(VRX_DEV AND NOT ANDROID)
    enable_testing()
    add_subdirectory(tests/unit)
endif()
if(VRX_APP)
    add_subdirectory(app)
endif()
