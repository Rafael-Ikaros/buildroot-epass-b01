cmake_minimum_required(VERSION 3.10)
project(bambu_panel C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 不用 pkg-config：Buildroot 的 host pkgconf 在这台机器上有 RPATH 问题，
# 直接依赖 toolchain 的 sysroot 查找头文件和库，效果等价且更稳。
find_path(LVGL_INCLUDE_DIR NAMES lvgl/lvgl.h REQUIRED)
find_library(LVGL_LIBRARY NAMES lvgl REQUIRED)

find_path(DRM_INCLUDE_DIR NAMES xf86drm.h REQUIRED)
find_library(DRM_LIBRARY NAMES drm REQUIRED)

find_path(MOSQUITTO_INCLUDE_DIR NAMES mosquitto.h REQUIRED)
find_library(MOSQUITTO_LIBRARY NAMES mosquitto REQUIRED)

find_path(CJSON_INCLUDE_DIR NAMES cjson/cJSON.h REQUIRED)
find_path(OPENSSL_INCLUDE_DIR NAMES openssl/ssl.h REQUIRED)
find_library(SSL_LIBRARY NAMES ssl REQUIRED)
find_library(CRYPTO_LIBRARY NAMES crypto REQUIRED)

find_path(JPEG_INCLUDE_DIR NAMES jpeglib.h REQUIRED)
find_library(JPEG_LIBRARY NAMES jpeg REQUIRED)
find_library(CJSON_LIBRARY NAMES cjson REQUIRED)

add_executable(bambu_panel
    main.c
    config.c
    log.c
    status.c
    wifi.c
    bambu_mqtt.c
    drm_ui.c
    input.c
    camera.c
    camera_rtsp.c
    h264_rtp.c
    cedrus_dec.c
)

target_include_directories(bambu_panel PRIVATE
    ${LVGL_INCLUDE_DIR}
    ${LVGL_INCLUDE_DIR}/lvgl
    ${DRM_INCLUDE_DIR}
    ${DRM_INCLUDE_DIR}/libdrm
    ${MOSQUITTO_INCLUDE_DIR}
    ${CJSON_INCLUDE_DIR}
    ${OPENSSL_INCLUDE_DIR}
    ${JPEG_INCLUDE_DIR}
)

target_link_libraries(bambu_panel PRIVATE
    ${LVGL_LIBRARY}
    ${DRM_LIBRARY}
    ${MOSQUITTO_LIBRARY}
    ${CJSON_LIBRARY}
    ${SSL_LIBRARY}
    ${CRYPTO_LIBRARY}
    ${JPEG_LIBRARY}
    pthread
    m
)

target_compile_definitions(bambu_panel PRIVATE LV_CONF_INCLUDE_SIMPLE)

target_compile_options(bambu_panel PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
