cmake_minimum_required(VERSION 3.16)
project(solaros_reticulum_provider NONE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(RETICULUM_REPO "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
    set(SOLAROS_FIRMWARE_PROJECT_DIR "${RETICULUM_REPO}/../solar_os")
endif()
set(SOLAROS_RETICULUM_ENVIRONMENT "thinknode_m9" CACHE STRING "ESP32-S3 SDK build environment")
set(SOLAROS_RETICULUM_SDK_BUILD_DIR "" CACHE PATH "Existing matching SDK compile database directory")
if(SOLAROS_RETICULUM_SDK_BUILD_DIR)
    set(SDK_ARGS --sdk-build-dir "${SOLAROS_RETICULUM_SDK_BUILD_DIR}")
endif()
add_custom_target(typed_elf ALL
    COMMAND "${Python3_EXECUTABLE}" "${RETICULUM_REPO}/build.py"
        --firmware-project "${SOLAROS_FIRMWARE_PROJECT_DIR}" --module-id messaging-reticulum
        --environment "${SOLAROS_RETICULUM_ENVIRONMENT}" --output "${CMAKE_CURRENT_BINARY_DIR}" ${SDK_ARGS}
    VERBATIM)
