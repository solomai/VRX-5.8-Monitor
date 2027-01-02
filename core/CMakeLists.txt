# Core parts separate from the library: tests check them directly, not through the C ABI
add_library(vrx_parts STATIC
    analog/carrier.cpp analog/colour.cpp analog/coupling.cpp analog/decoder.cpp analog/front_end.cpp analog/picture.cpp analog/sparkles.cpp analog/sync.cpp
    pipeline/pipeline.cpp pipeline/video_feed.cpp
    log/crash.cpp log/log.cpp log/losses.cpp
    platform/device.cpp platform/files.cpp platform/threads.cpp
    record/ffmpeg_log.cpp record/look.cpp record/mp4.cpp record/recorder.cpp
    scan/air.cpp scan/finder.cpp scan/scanner.cpp scan/spectrum.cpp
    session/journal.cpp session/rules.cpp session/session.cpp session/stutter.cpp
    source/adapter_source.cpp source/file_source.cpp source/threaded_source.cpp)
if(VRX_DEV)
    target_sources(vrx_parts PRIVATE source/sim_air.cpp source/sim_signal.cpp source/sim_source.cpp)
endif()
target_include_directories(vrx_parts PUBLIC . include)
target_compile_options(vrx_parts PRIVATE -Wall -Wextra ${VRX_CPU_OPTIONS})
set_source_files_properties(record/look.cpp source/sim_air.cpp source/sim_signal.cpp PROPERTIES COMPILE_OPTIONS "-O3;-fno-math-errno")
# Signal processing: the compiler may reorder additions, then it computes 8 samples at once
set(signal_options -O3 -ffast-math)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
    # Instead of loading a sample again GCC moves it from register to register, and the filters take twice as long. x64 is better off as it is
    list(APPEND signal_options -fno-predictive-commoning)
endif()
set_source_files_properties(analog/carrier.cpp analog/colour.cpp analog/coupling.cpp analog/decoder.cpp analog/front_end.cpp analog/picture.cpp analog/sparkles.cpp analog/sync.cpp
    scan/spectrum.cpp
    PROPERTIES COMPILE_OPTIONS "${signal_options}")
target_link_libraries(vrx_parts PUBLIC Threads::Threads PRIVATE vrx_zlib vrx_codecs)
if(ANDROID)
    target_sources(vrx_parts PRIVATE record/mediacodec.cpp)
    target_link_libraries(vrx_parts PRIVATE mediandk)
else()
    target_sources(vrx_parts PRIVATE record/ffmpeg.cpp)
endif()

# Adapter through wifi-sdr
add_library(vrx_radio STATIC source/wifi_radio.cpp source/usb_link.cpp)
target_compile_options(vrx_radio PRIVATE -Wall -Wextra ${VRX_CPU_OPTIONS})
target_link_libraries(vrx_radio PUBLIC vrx_parts vrx_waybeam_sdr)

add_library(vrxcore SHARED core.cpp)
target_include_directories(vrxcore INTERFACE include)
target_compile_definitions(vrxcore PRIVATE VRX_BUILDING_CORE VRX_VERSION="${VRX_VERSION_TEXT}" VRX_FULL_VERSION="${VRX_FULL_VERSION}")
target_compile_options(vrxcore PRIVATE -Wall -Wextra ${VRX_CPU_OPTIONS})
target_link_libraries(vrxcore PRIVATE vrx_parts vrx_radio)
if(WIN32)   # the C++ library inside: the core does not depend on what the app was built with
    target_link_options(vrxcore PRIVATE -static)
endif()
if(APPLE)   # only vrx/core.h is visible outside, not the symbols of static libraries
    target_link_options(vrxcore PRIVATE -Wl,-exported_symbol,_vrx_*)
elseif(UNIX)
    target_link_options(vrxcore PRIVATE -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,-Bsymbolic)   # needed by the FFmpeg assembly code
endif()
if(ANDROID)   # 16 KB memory pages: a requirement of new devices
    target_link_options(vrxcore PRIVATE -Wl,-z,max-page-size=16384)
endif()
