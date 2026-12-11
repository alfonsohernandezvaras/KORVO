idf_component_register(
    SRCS "korvo_video01.c"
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
# MFN07 isolated static resource
target_add_binary_data(${COMPONENT_LIB} "mfn07_synthetic.bin" BINARY)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--undefined=_binary_mfn07_synthetic_bin_start")

# MFN08 synthetic probe
target_sources(${COMPONENT_LIB} PRIVATE "mfn08_probe.c")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--undefined=mfn08_start_probe")

# MFN11 synthetic patterns
target_sources(${COMPONENT_LIB} PRIVATE "mfn11_patterns.c")
target_add_binary_data(${COMPONENT_LIB} "mfn11_patterns.bin" BINARY)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--undefined=mfn11_run_patterns")
