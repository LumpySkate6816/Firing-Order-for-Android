cmake_minimum_required(VERSION 3.22.1)
project(firingorder LANGUAGES CXX)

set(REPO_ROOT_CPP "${CMAKE_CURRENT_SOURCE_DIR}/../../../../firing-order.cpp")

if(NOT EXISTS "${REPO_ROOT_CPP}")
    message(FATAL_ERROR "Could not find firing-order.cpp at ${REPO_ROOT_CPP}")
endif()

get_filename_component(FIRING_ORDER_DIR "${REPO_ROOT_CPP}" DIRECTORY)

# Force full optimization even in Android Studio Debug builds so 96 kHz physics runs smoothly
string(REPLACE "-O0" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -O3 -ffast-math")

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
        -std=c++17
        -O3
        -ffast-math
        -fexceptions
)

find_library(AAUDIO_LIB aaudio REQUIRED)
find_library(LOG_LIB log REQUIRED)

target_link_libraries(firingorder PRIVATE
        ${AAUDIO_LIB}
        ${LOG_LIB}
)