# Where the tools downloaded by tools/dev.py are
if(DEFINED ENV{VRX_TOOLS} AND NOT "$ENV{VRX_TOOLS}" STREQUAL "")
    file(TO_CMAKE_PATH "$ENV{VRX_TOOLS}" VRX_TOOLS)
else()
    get_filename_component(VRX_TOOLS "${CMAKE_CURRENT_LIST_DIR}/../.tools" ABSOLUTE)
endif()
