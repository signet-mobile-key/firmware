cmake_minimum_required(VERSION 3.16)

# Enforce clean firmware code; add warnings-as-errors to all components.
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Werror")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Werror")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(signet_one)
