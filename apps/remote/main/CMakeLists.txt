idf_component_register(
    SRCS "remote_input.c" "board.c" "remote_app.c" "remote_session.c" "remote_book.c"
         "remote_scene.c" "remote_display.c" "remote_ble.c" "remote_gopro.c" "app_main.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_timer esp_driver_gpio esp_driver_spi esp_driver_i2c esp_lcd
                  app_update nvs_flash bt quadrec_camera dji_camera_sdk
)

foreach(font IN ITEMS small label digits)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../fonts/${font}.lvfont"
                           BINARY RENAME_TO "remote_${font}")
endforeach()
