# The system compiler (GCC 13), only Qt comes from tools/dev.py
include(${CMAKE_CURRENT_LIST_DIR}/tools.cmake)
list(APPEND CMAKE_PREFIX_PATH ${VRX_TOOLS}/qt)
set(VRX_CODECS ${VRX_TOOLS}/codecs-ubuntu)
