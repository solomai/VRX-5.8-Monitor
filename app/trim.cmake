# The last step of cmake --install: removes from the ready folder what Qt puts there needlessly.
# For Android platform/android/build.gradle does the same
set(root "${CMAKE_INSTALL_PREFIX}")

foreach(plugin qmltooling egldeviceintegrations generic networkinformation tls)   # not for a desktop PC
    file(REMOVE_RECURSE "${root}/plugins/${plugin}")
endforeach()
file(GLOB extra "${root}/lib/libQt6EglF*" "${root}/lib/libOpenGL.so*")
foreach(format gif ico jpeg)   # the app has only SVG and PNG
    list(APPEND extra "${root}/plugins/imageformats/libq${format}.so")
endforeach()

# The app draws in the Basic style (main.cpp), while QtQuick.Dialogs pulls in all of them. NativeStyle and Effects are needed only by them
foreach(style FluentWinUI3 Fusion Imagine Material Universal Windows)
    file(REMOVE_RECURSE "${root}/qml/QtQuick/Controls/${style}")
    file(GLOB found "${root}/Qt6QuickControls2${style}*.dll" "${root}/lib/libQt6QuickControls2${style}*.so*")
    list(APPEND extra ${found})
endforeach()
file(REMOVE_RECURSE "${root}/qml/QtQuick/NativeStyle" "${root}/qml/QtQuick/Effects")
file(GLOB found "${root}/Qt6QuickNativeStyle.dll" "${root}/Qt6QuickEffects.dll" "${root}/lib/libQt6QuickEffects.so*")
list(APPEND extra ${found})
if(extra)
    file(REMOVE ${extra})
endif()

# cmake --install --strip handles our own programs itself, and Qt comes without symbols already. What remains is third-party
# libraries and libvrxcore.so: Qt's script for Linux copies it from the build folder once more, after strip
if(CMAKE_INSTALL_DO_STRIP)
    file(GLOB found "${root}/libc++.dll" "${root}/libunwind.dll" "${root}/lib/libicu*.so.*" "${root}/lib/libvrxcore.so")
    foreach(one IN LISTS found)
        if(NOT IS_SYMLINK "${one}")
            execute_process(COMMAND "${VRX_STRIP}" "${one}" COMMAND_ERROR_IS_FATAL ANY)
        endif()
    endforeach()
endif()
