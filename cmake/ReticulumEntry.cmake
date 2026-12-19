find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_program(RETICULUM_CC NAMES xtensa-esp32s3-elf-gcc REQUIRED)
get_filename_component(RETICULUM_REPO "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
    set(SOLAROS_FIRMWARE_PROJECT_DIR "${RETICULUM_REPO}/../solar_os")
endif()
add_custom_target(${RETICULUM_TARGET} ALL
    COMMAND "${Python3_EXECUTABLE}" "${RETICULUM_REPO}/build_entry.py"
        --firmware-project "${SOLAROS_FIRMWARE_PROJECT_DIR}" --cc "${RETICULUM_CC}"
        --source "${CMAKE_CURRENT_SOURCE_DIR}/${RETICULUM_SOURCE}"
        --id "${RETICULUM_ID}" --type "${RETICULUM_TYPE}" --output "${CMAKE_CURRENT_BINARY_DIR}"
    VERBATIM)
