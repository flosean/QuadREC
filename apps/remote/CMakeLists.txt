cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED IDF_TARGET AND NOT DEFINED ENV{IDF_TARGET})
    set(IDF_TARGET esp32s3)
endif()
set(COMPONENTS main)
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../components/quadrec_camera"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/dji_camera_sdk")
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/version.txt" PROJECT_VER LIMIT_COUNT 1)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(quadrec_remote_s3_216)

foreach(component IN ITEMS main quadrec_camera dji_camera_sdk)
    idf_component_get_property(remote_lib ${component} COMPONENT_LIB)
    target_compile_definitions(${remote_lib} PRIVATE QUADREC_SELECTED_LINK)
endforeach()

if(NOT IDF_TARGET STREQUAL "esp32s3" OR NOT CONFIG_ESPTOOLPY_FLASHSIZE_16MB
   OR NOT CONFIG_SPIRAM_MODE_OCT OR NOT CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
   OR NOT CONFIG_PARTITION_TABLE_CUSTOM
   OR NOT CONFIG_PARTITION_TABLE_CUSTOM_FILENAME STREQUAL "partitions.csv"
   OR NOT CONFIG_BT_BLUEDROID_ENABLED OR NOT CONFIG_BT_BLE_42_FEATURES_SUPPORTED)
    message(FATAL_ERROR "Use the Remote S3 2.16 defaults in a fresh build directory (16 MB, Octal PSRAM, dual OTA, BLE).")
endif()
