idf_component_register(
    SRCS "korvo_mfn14.cpp" "korvo_video01.c"
        "main.c" "korvo_ia13.c"
        "app_video.c"
        "face_detect.cpp"
        "korvo_config.c"
        "korvo_storage.c"
        "korvo_hmi.c"
        "korvo_network.c"
        "korvo_gateway.c"
        "korvo_protocol.c"
        "korvo_web.c"
        "korvo_planos.c"
        "korvo_update.c"
        "korvo_bluetooth.c"
        "korvo_intercom.c"

    INCLUDE_DIRS
        "."

    REQUIRES
        espressif__human_face_recognition
        esp_driver_jpeg
        esp_driver_ppa
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        esp_http_server
        esp_http_client
        esp_websocket_client
        esp_timer
        esp_rom
        esp_app_format
        app_update
        mbedtls
)