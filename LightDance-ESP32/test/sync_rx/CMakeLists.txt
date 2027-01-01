cmake_minimum_required(VERSION 3.22)

# Build against the real components in LightDance-ESP32/components, so this tests the current code.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(sync_rx)
