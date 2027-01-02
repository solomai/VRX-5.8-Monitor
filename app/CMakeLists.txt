if(WIN32)   # in the ready folder everything lies next to the exe
    set(CMAKE_INSTALL_BINDIR .)
    set(CMAKE_INSTALL_LIBDIR .)
endif()
set(QT_NO_PRIVATE_MODULE_WARNING ON)   # rhi/qrhi.h: Qt is pinned to one version
find_package(Qt6 6.12 REQUIRED COMPONENTS GuiPrivate LinguistTools Quick QuickControls2 ShaderTools Svg)
qt_standard_project_setup(REQUIRES 6.8)

qt_add_executable(vrx WIN32 MACOSX_BUNDLE
    cpp/main.cpp cpp/about.cpp cpp/about.h cpp/access.cpp cpp/access.h cpp/core_bridge.cpp cpp/core_bridge.h cpp/host.cpp cpp/host.h cpp/one_line.h cpp/render_wake.h
    cpp/spectrum_plot.cpp cpp/spectrum_plot.h cpp/steps.cpp cpp/steps.h cpp/video_item.cpp cpp/video_item.h
    platform/system.cpp platform/system.h)
target_include_directories(vrx PRIVATE . cpp ${PROJECT_SOURCE_DIR})
target_compile_options(vrx PRIVATE -Wall -Wextra)
string(TIMESTAMP built "%Y-%m-%d %H:%M")   # for the log: the version stays the same for long, while there are many builds
# Not for the whole target: the commit changes often and would rebuild everything
set_source_files_properties(cpp/main.cpp PROPERTIES COMPILE_DEFINITIONS "VRX_VERSION=\"${VRX_VERSION_TEXT}\"")
set_source_files_properties(cpp/about.cpp PROPERTIES COMPILE_DEFINITIONS "VRX_VERSION=\"${VRX_VERSION_TEXT}\";VRX_FULL_VERSION=\"${VRX_FULL_VERSION}\";VRX_BUILT=\"${built}\"")

file(GLOB qml RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS qml/*.qml)
if(VRX_DEV)   # the simulator in the settings
    list(APPEND qml qml/dev/SimulatorPanel.qml)
endif()
file(GLOB icons RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS assets/icons/*.svg)
# In the module the files lie without the qml/ and assets/ folders: "icons/x.svg", not "../assets/icons/x.svg"
foreach(file IN LISTS qml icons)
    string(REGEX REPLACE "^(qml|assets)/" "" alias ${file})
    set_source_files_properties(${file} PROPERTIES QT_RESOURCE_ALIAS ${alias})
endforeach()
set_source_files_properties(qml/Theme.qml qml/Store.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(vrx URI Vrx VERSION 1.0 RESOURCE_PREFIX /qt/qml QML_FILES ${qml} RESOURCES ${icons})
file(GLOB logo RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS assets/logo/*.png)
qt_add_resources(vrx assets PREFIX / BASE assets FILES ${logo} assets/fonts/Inter-Regular.ttf assets/fonts/Inter-SemiBold.ttf)
# Dictionaries: a new language is a new file vrx_<language>.ts, the update_translations target adds new strings from the code
file(GLOB dictionaries CONFIGURE_DEPENDS assets/i18n/vrx_*.ts)
qt_add_translations(vrx TS_FILES ${dictionaries} RESOURCE_PREFIX /i18n SOURCE_TARGETS vrx
    LUPDATE_OPTIONS -locations none LRELEASE_OPTIONS -fail-on-unfinished IMMEDIATE_CALL)   # an untranslated string stops the build
# By default Qt builds only "100 es" for ES, which lacks gl_VertexID, and on a phone the video would stay black.
# 140, not 150: Raspberry Pi 5 has only OpenGL 3.1
qt_add_shaders(vrx shaders PREFIX / GLSL "300 es,140" FILES shaders/video.vert shaders/video.frag)
target_link_libraries(vrx PRIVATE vrxcore Qt6::GuiPrivate Qt6::Quick Qt6::QuickControls2 Qt6::Svg)

if(WIN32)
    target_sources(vrx PRIVATE platform/windows/app.rc)
    string(REPLACE "." "," numbers ${PROJECT_VERSION})
    set_source_files_properties(platform/windows/app.rc PROPERTIES
        COMPILE_DEFINITIONS "VRX_VERSION=${PROJECT_VERSION};VRX_VERSION_NUMBERS=${numbers},0"
        OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/app.ico)   # otherwise the old icon stays in the exe after the icon is replaced
    target_link_libraries(vrx PRIVATE winmm shell32 ole32)
elseif(APPLE)
    target_link_libraries(vrx PRIVATE "-framework AudioToolbox" "-framework IOKit" "-framework CoreFoundation")
    set(VRX_LANGUAGES "")   # system windows, such as choosing a folder, appear in the language of the app
    foreach(one IN LISTS dictionaries)
        string(REGEX REPLACE "^.*/vrx_(.*)\\.ts$" "\\1" one ${one})
        string(APPEND VRX_LANGUAGES "<string>${one}</string>")
    endforeach()
    target_sources(vrx PRIVATE platform/macos/app.icns)
    set_source_files_properties(platform/macos/app.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(vrx PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/platform/macos/Info.plist.in)
elseif(ANDROID)
    target_sources(vrx PRIVATE platform/folders.cpp platform/folders.h platform/usb.cpp platform/usb.h)
    # Folder for the APK: ours and the list of adapters the system launches the app with
    set(package ${CMAKE_CURRENT_BINARY_DIR}/package)
    file(GLOB_RECURSE package_files CONFIGURE_DEPENDS platform/android/*)
    set(list ${PROJECT_SOURCE_DIR}/core/source/adapters.txt)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${package_files} ${list})
    file(REMOVE_RECURSE ${package})
    file(COPY platform/android/ DESTINATION ${package})
    if(EXISTS ${CMAKE_BINARY_DIR}/licenses)   # tools/dev.py prepares them for the package
        file(COPY ${CMAKE_BINARY_DIR}/licenses DESTINATION ${package}/assets)
    endif()
    file(STRINGS ${list} lines REGEX "^[0-9a-f]")
    set(devices "")
    foreach(line IN LISTS lines)
        string(REGEX MATCH "^([0-9a-f]+) ([0-9a-f]+) " _ "${line}")
        math(EXPR vendor "0x${CMAKE_MATCH_1}")   # Android reads only decimal ones
        math(EXPR product "0x${CMAKE_MATCH_2}")
        string(APPEND devices "    <usb-device vendor-id=\"${vendor}\" product-id=\"${product}\" />\n")
    endforeach()
    file(WRITE ${package}/res/xml/usb_adapters.xml "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n${devices}</resources>\n")
    # Android updates the app only if this number is not less than the installed one: 1.2.3 becomes 1002003
    math(EXPR code "${PROJECT_VERSION_MAJOR} * 1000000 + ${PROJECT_VERSION_MINOR} * 1000 + ${PROJECT_VERSION_PATCH}")
    set_target_properties(vrx PROPERTIES
        QT_ANDROID_PACKAGE_NAME org.vrx.app
        QT_ANDROID_VERSION_NAME ${PROJECT_VERSION}
        QT_ANDROID_VERSION_CODE ${code}
        QT_ANDROID_MIN_SDK_VERSION 28
        QT_ANDROID_TARGET_SDK_VERSION 36
        QT_ANDROID_COMPILE_SDK_VERSION 36
        QT_ANDROID_PACKAGE_SOURCE_DIR ${package}
        QT_ANDROID_SDK_BUILD_TOOLS_REVISION 36.0.0
        QT_ANDROID_LEGACY_PACKAGING TRUE)   # libraries in the APK are compressed
endif()

# --- a folder that runs on a clean system: cmake --install
if(NOT WIN32 AND NOT ANDROID AND NOT APPLE)   # inhibiting the screen from turning off
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    target_link_libraries(vrx PRIVATE Qt6::DBus)
endif()
if(NOT ANDROID)
    if(WIN32)
        # Without windeployqt: Qt for Linux does not have it, and the package must come out the same wherever it is built
        qt_generate_deploy_script(TARGET vrx OUTPUT_SCRIPT deploy CONTENT "qt_deploy_qml_imports(TARGET vrx PLUGINS_FOUND found)")
    elseif(APPLE)   # everything lies inside vrx.app
        set(CMAKE_INSTALL_BINDIR vrx.app/Contents/MacOS)
        set(CMAKE_INSTALL_LIBDIR vrx.app/Contents/Frameworks)
        set_target_properties(vrx vrx-cli PROPERTIES INSTALL_RPATH "@executable_path/../Frameworks")
        qt_generate_deploy_qml_app_script(TARGET vrx OUTPUT_SCRIPT deploy NO_TRANSLATIONS)
    else()
        include(GNUInstallDirs)
        set_target_properties(vrx vrx-cli PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
        qt_generate_deploy_qml_app_script(TARGET vrx OUTPUT_SCRIPT deploy NO_TRANSLATIONS)
    endif()
    install(TARGETS vrx vrx-cli vrxcore RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} BUNDLE DESTINATION .)
    install(SCRIPT ${deploy})
    if(WIN32)
        get_filename_component(compiler ${CMAKE_CXX_COMPILER} DIRECTORY)
        install(CODE "set(VRX_QT \"${VRX_QT}\")\nset(VRX_RUNTIME \"${compiler}/../x86_64-w64-mingw32/bin\")\nset(VRX_OBJDUMP \"${CMAKE_OBJDUMP}\")")
        install(SCRIPT platform/windows/libraries.cmake)
    elseif(NOT APPLE)
        # Qt adds only xcb to the package, while Ubuntu runs Wayland by default
        get_target_property(wayland Qt6::QWaylandIntegrationPlugin LOCATION)
        install(FILES ${wayland} DESTINATION plugins/platforms)
        file(GLOB icu ${VRX_TOOLS}/qt/lib/libicudata.so.*.*)
        if(icu MATCHES "\\.so\\.(([0-9]+)\\.[0-9]+)$")   # takes the place of the one Qt has just put there
            add_library(icudata SHARED platform/linux/icu_data.c)
            target_compile_definitions(icudata PRIVATE ICU_DATA=icudt${CMAKE_MATCH_2}_dat)
            set_target_properties(icudata PROPERTIES VERSION ${CMAKE_MATCH_1} SOVERSION ${CMAKE_MATCH_2})
            install(TARGETS icudata LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} NAMELINK_SKIP)
        endif()
    endif()
    install(CODE "set(VRX_STRIP \"${CMAKE_STRIP}\")")
    if(APPLE)
        install(SCRIPT platform/macos/trim.cmake)
    else()
        install(SCRIPT trim.cmake)
    endif()
endif()
