cmake_minimum_required(VERSION 3.16)

# The portable irrigation engine lives in /core and is used as an ESP-IDF component.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../core")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(irrigation)
