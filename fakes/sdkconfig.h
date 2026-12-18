// fake version of the sdkconfig.h that esp-idf generates from menuconfig
// same as the real file, an option that's off just isn't defined at all
#pragma once

#define CONFIG_IDF_TARGET_ESP32 1
#define CONFIG_FREERTOS_HZ 100

// zb-camera-module settings, these are its main/Kconfig.projbuild defaults
#define CONFIG_ZB_BOARD_ESP32CAM 1
#define CONFIG_ZB_CAM_ACK_TIMEOUT_MS 300
#define CONFIG_ZB_CAM_TRIES 3
// CONFIG_ZB_CAM_PRINT_PHOTOS is off (default n)
// CONFIG_ZB_SIM_CAMERA is off on purpose, that makes this the real board build so
// main.cpp's compile time pin checks run on the laptop too
// CONFIG_ZB_LINK_SIM is off
