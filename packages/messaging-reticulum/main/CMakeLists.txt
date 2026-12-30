get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(vendor "${repo}/vendor/microreticulum")
set(engine "${repo}/engine")
file(GLOB_RECURSE vendor_sources "${vendor}/microReticulum/*.cpp" "${vendor}/microReticulum/*.c")
set(sources "${repo}/library.cpp" "${repo}/port.c" "${engine}/reticulum_command.cpp"
    "${engine}/reticulum_files.cpp" ${vendor_sources})
foreach(source fe.c ge.c keypair.c sc.c sha512.c sign.c verify.c)
    list(APPEND sources "${repo}/vendor/crypto/ed25519/${source}")
endforeach()
list(APPEND sources "${repo}/vendor/crypto/x25519/x25519.c")
foreach(source reticulum.cpp reticulum_hdlc.c reticulum_lora.cpp reticulum_lora_frame.c
    reticulum_random.c reticulum_tcp.cpp lxmf.cpp lxmf_format.c lxmf_settings.c lxmf_stamp.c)
    list(APPEND sources "${engine}/solar_os_${source}")
endforeach()
idf_component_register(SRCS ${sources} INCLUDE_DIRS "${repo}" "${repo}/include" "${engine}"
    "${vendor}" "${repo}/vendor/crypto" "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/services"
    "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/vendor" "${SOLAROS_FIRMWARE_PROJECT_DIR}/src"
    "${SOLAROS_FIRMWARE_PROJECT_DIR}/include" "${SOLAROS_FIRMWARE_PROJECT_DIR}/modules")
target_compile_definitions(${COMPONENT_LIB} PRIVATE SOLAR_OS_RETICULUM_EXTERNAL=1
    SOLAR_OS_SDK_PSA_CRYPTO=1
    SOLAR_OS_RETICULUM_NATIVE_CRYPTO=1 USTORE_USE_UNIVERSALFS=1 RNS_USE_FS=1 RNS_LOG_LEVEL=4
    RNS_PERSIST_PATHS=0 RNS_PERSIST_KNOWN_DESTINATIONS=0 RNS_PERSIST_HASHLIST=0
    RNS_RESOURCE_MAX_TRANSFER_SIZE=131072)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
