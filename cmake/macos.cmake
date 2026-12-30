# Apple's own compiler, only Qt comes from tools/dev.py. Qt itself needs macOS 14.4
include(${CMAKE_CURRENT_LIST_DIR}/tools.cmake)
set(CMAKE_OSX_DEPLOYMENT_TARGET 14.4 CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "")
list(APPEND CMAKE_PREFIX_PATH ${VRX_TOOLS}/qt)
set(VRX_CODECS ${VRX_TOOLS}/codecs-macos)
