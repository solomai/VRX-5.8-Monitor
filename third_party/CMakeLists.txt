# Third-party libraries. Commits are pinned in tools/pins.json, tools/dev.py downloads the code, there are no edits in it.
foreach(d waybeam-sdr/external/devourer libusb zlib)
    if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${d}/README.md AND NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${d}/README)
        message(FATAL_ERROR "No third_party/${d}. First run: python tools/dev.py setup <system>")
    endif()
endforeach()
add_compile_options(${VRX_CPU_OPTIONS})

# --- libusb: our own build, because RAW_IO for Windows exists only since 1.0.30, and Ubuntu 24.04 has an older one
set(USB ${CMAKE_CURRENT_SOURCE_DIR}/libusb)
add_library(vrx_libusb STATIC ${USB}/libusb/core.c ${USB}/libusb/descriptor.c ${USB}/libusb/hotplug.c
    ${USB}/libusb/io.c ${USB}/libusb/strerror.c ${USB}/libusb/sync.c)
target_include_directories(vrx_libusb PUBLIC ${USB}/libusb ${CMAKE_CURRENT_BINARY_DIR}/usb-include)
file(CONFIGURE OUTPUT usb-include/libusb-1.0/libusb.h CONTENT "#include \"@USB@/libusb/libusb.h\"\n" @ONLY)   # this is how devourer looks for it
target_compile_options(vrx_libusb PRIVATE -w)
if(WIN32)
    target_sources(vrx_libusb PRIVATE ${USB}/libusb/os/events_windows.c ${USB}/libusb/os/threads_windows.c
        ${USB}/libusb/os/windows_common.c ${USB}/libusb/os/windows_hotplug.c ${USB}/libusb/os/windows_usbdk.c
        ${USB}/libusb/os/windows_winusb.c)
    target_include_directories(vrx_libusb PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/config/windows)
elseif(APPLE)
    target_sources(vrx_libusb PRIVATE ${USB}/libusb/os/darwin_usb.c ${USB}/libusb/os/events_posix.c ${USB}/libusb/os/threads_posix.c)
    target_include_directories(vrx_libusb PRIVATE ${USB}/Xcode)
    target_link_libraries(vrx_libusb PUBLIC "-framework IOKit" "-framework CoreFoundation" "-framework Security" Threads::Threads)
else()   # the kernel gives devices directly (usbfs, netlink), without libudev
    target_sources(vrx_libusb PRIVATE ${USB}/libusb/os/linux_usbfs.c ${USB}/libusb/os/linux_netlink.c
        ${USB}/libusb/os/events_posix.c ${USB}/libusb/os/threads_posix.c)
    if(ANDROID)
        target_include_directories(vrx_libusb PRIVATE ${USB}/android)
        target_link_libraries(vrx_libusb PUBLIC log)
    else()
        target_include_directories(vrx_libusb PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/config/linux)
    endif()
    target_link_libraries(vrx_libusb PUBLIC Threads::Threads)
endif()

# --- zlib: only in-memory compression, for PNG
set(Z ${CMAKE_CURRENT_SOURCE_DIR}/zlib)
add_library(vrx_zlib STATIC ${Z}/adler32.c ${Z}/compress.c ${Z}/crc32.c ${Z}/deflate.c ${Z}/inffast.c ${Z}/inflate.c
    ${Z}/inftrees.c ${Z}/trees.c ${Z}/uncompr.c ${Z}/zutil.c)
target_include_directories(vrx_zlib SYSTEM PUBLIC ${Z})
target_compile_options(vrx_zlib PRIVATE -w)

# --- encoders for recording and MP4: built by codecs/build.sh. On Android only MP4, since the system itself encodes
if(NOT EXISTS ${VRX_CODECS}/lib/libavformat.a)
    message(FATAL_ERROR "No ${VRX_CODECS}. First run: python tools/dev.py setup <system>")
endif()
add_library(vrx_codecs INTERFACE)
target_include_directories(vrx_codecs SYSTEM INTERFACE ${VRX_CODECS}/include)
set(libraries avformat avcodec avutil)
if(WIN32)
    list(APPEND libraries x264 vpl)
    set(system ole32 gdi32 uuid advapi32 bcrypt)
elseif(ANDROID)
    set(system m)
elseif(APPLE)
    list(APPEND libraries x264)
    set(system "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo" "-framework CoreFoundation" "-framework CoreServices")
else()
    list(APPEND libraries x264 va_late)
    set(system m ${CMAKE_DL_LIBS} Threads::Threads)
endif()
list(TRANSFORM libraries PREPEND ${VRX_CODECS}/lib/lib)
list(TRANSFORM libraries APPEND .a)
target_link_libraries(vrx_codecs INTERFACE ${libraries} ${system})

# --- devourer: of the chips only those without which wifi-sdr does not build. Its programs and tests are not built
foreach(chip JAGUAR1 8814 JAGUAR2_8821C 8733B KESTREL_8852B KESTREL_8852C)
    set(DEVOURER_${chip} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(chip JAGUAR2_8822B JAGUAR3_8822C JAGUAR3_8822E)
    set(DEVOURER_${chip} ON CACHE BOOL "" FORCE)
endforeach()
list(PREPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
add_subdirectory(waybeam-sdr/external/devourer devourer EXCLUDE_FROM_ALL SYSTEM)
set(DRIVER_LOG "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/config/driver_log.h\">")
target_compile_options(devourer PRIVATE ${DRIVER_LOG})
if(ANDROID)   # PUBLIC: Logger is in a header, and the linker takes any of its copies
    target_compile_options(devourer PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/config/android_log.h\">")
endif()
set(EXACT_SLEEP "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/config/windows/exact_sleep.h\">")
if(WIN32)
    target_sources(devourer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/config/windows/exact_sleep.cpp)
    target_compile_options(devourer PRIVATE ${EXACT_SLEEP})
endif()

# --- wifi-sdr: our own file list, because its CMakeLists requires a MIPS assembler.
# The chip program is taken ready-made from firmware/. Other chips have no programs: we receive only with RTL8812BU.
include(cmake/chip_program.cmake)
set(CHIP ${CMAKE_CURRENT_BINARY_DIR}/chip)
vrx_chip_program(stream8822b ${PROJECT_SOURCE_DIR}/firmware/stream8822b.bin ${CHIP})
file(CONFIGURE OUTPUT ${CHIP}/stream8822c.h CONTENT
"// RTL8812CU is not supported\nunsigned char stream8822c_bin[] = {0};\nunsigned int stream8822c_bin_len = 0;\n")
set(SDR ${CMAKE_CURRENT_SOURCE_DIR}/waybeam-sdr/src)
add_library(vrx_waybeam_sdr STATIC ${SDR}/rtlreg.cpp ${SDR}/session.cpp ${SDR}/la88xx.cpp ${SDR}/cpu88xx.cpp
    ${SDR}/c2h88xx.cpp ${SDR}/stream88xx.cpp ${SDR}/cpu8822c.cpp ${SDR}/stream_cu.cpp ${SDR}/receiver.cpp ${SDR}/receiver_mt7922.cpp
    ${SDR}/usbmode.cpp ${SDR}/recording.cpp)
target_include_directories(vrx_waybeam_sdr SYSTEM PUBLIC ${SDR}
    ${CMAKE_CURRENT_SOURCE_DIR}/waybeam-sdr/external/devourer/examples/common ${CHIP})
target_link_libraries(vrx_waybeam_sdr PUBLIC devourer)
target_compile_options(vrx_waybeam_sdr PRIVATE ${DRIVER_LOG})
if(WIN32)
    set_source_files_properties(${SDR}/recording.cpp PROPERTIES
        COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/config/windows/recording_compat.h")
    set_source_files_properties(${SDR}/receiver.cpp PROPERTIES COMPILE_OPTIONS "-include;io.h")  # close(): it is in unistd.h elsewhere
    target_compile_options(vrx_waybeam_sdr PRIVATE ${EXACT_SLEEP})
    target_sources(vrx_waybeam_sdr PRIVATE config/windows/raw_io.cpp)
    # For all files, not only for the stream: transfers are submitted by a class from a header, and the linker takes any
    # of its copies. If even one is without the substitution, RAW_IO silently does not turn on
    target_compile_definitions(vrx_waybeam_sdr PRIVATE libusb_open=vrx_usb_open libusb_submit_transfer=vrx_usb_submit)
elseif(APPLE)
    set_source_files_properties(${SDR}/recording.cpp PROPERTIES
        COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/config/macos/recording_compat.h")
    set_source_files_properties(${SDR}/receiver.cpp PROPERTIES COMPILE_OPTIONS "-include;unistd.h")  # close()
endif()
