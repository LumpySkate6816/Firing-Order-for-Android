cmake_minimum_required(VERSION 3.22.1)
project(firingorder LANGUAGES CXX)

# Points 4 folders up to firing-order.cpp in your repo root
set(REPO_ROOT_CPP "${CMAKE_CURRENT_SOURCE_DIR}/../../../../firing-order.cpp")

if(NOT EXISTS "${REPO_ROOT_CPP}")
    message(FATAL_ERROR "Could not find firing-order.cpp at ${REPO_ROOT_CPP}")
endif()

get_filename_component(FIRING_ORDER_DIR "${REPO_ROOT_CPP}" DIRECTORY)

add_library(firingorder SHARED
    engine_bridge.cpp
)

target_include_directories(firingorder PRIVATE
    "${FIRING_ORDER_DIR}"
)

target_compile_definitions(firingorder PRIVATE
    FIRING_ORDER_NO_APP
)

target_compile_options(firingorder PRIVATE
    -std=c++20
    -O2
    -ffast-math
    -fexceptions
)

find_library(AAUDIO_LIB aaudio REQUIRED)
find_library(LOG_LIB log REQUIRED)

target_link_libraries(firingorder PRIVATE
    ${AAUDIO_LIB}
    ${LOG_LIB}
)