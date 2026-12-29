idf_component_register(
    SRCS "camera/recording_feedback.c" "camera/camera_metrics.c"
         "camera/dji/dji_action2.c" "camera/dji/dji_action2_status.c" "camera/dji/dji_rs_sdk.c"
         "camera/dji/dji_duml.c" "camera/dji/nano_session.c" "camera/gopro/gopro_protocol.c"
         "camera/gopro/gopro_session.c" "camera/gopro/gopro_gatt.c"
    INCLUDE_DIRS "." "camera" "camera/dji" "camera/gopro"
    REQUIRES bt nvs_flash esp_timer dji_camera_sdk
)
