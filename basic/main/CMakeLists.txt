set(component_srcs "main.c")
set(component_requires "")
if(CONFIG_BT_NIMBLE_ENABLED)
    if(CONFIG_MESHCORE_COMPANION)
        list(APPEND component_srcs
            "mc_ble.c"
            "mc_chat.c"
            "mc_companion.c"
            "mc_crypto.c"
            "mc_mesh.c"
            "mc_packet.c"
            "mc_platform.c"
            "mc_radio.c"
            "mc_store.c"
            "ed25519/fe.c"
            "ed25519/ge.c"
            "ed25519/key_exchange.c"
            "ed25519/keypair.c"
            "ed25519/sc.c"
            "ed25519/sha512.c"
            "ed25519/sign.c"
            "ed25519/verify.c")
        if(CONFIG_MESHCORE_DISPLAY)
            list(APPEND component_srcs "mc_ui.c" "mc_text.c")
            list(APPEND component_requires esp_lcd esp_driver_spi esp_driver_gpio)
        endif()
    else()
        list(APPEND component_srcs "ble_gateway.c")
    endif()
endif()

idf_component_register(SRCS "${component_srcs}"
                       INCLUDE_DIRS "."
                       REQUIRES bt nvs_flash esp_timer bootloader_support ${component_requires})
