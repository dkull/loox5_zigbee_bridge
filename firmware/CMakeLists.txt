cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(loox5_bridge)

if(NOT EXISTS "${LOOX_CREDENTIALS_DIR}/loox_credentials.h")
    message(FATAL_ERROR "Generate the private Mesh credentials with firmware/build.ps1.")
endif()
if(NOT EXISTS "${LOOX_ZIGBEE_DIR}/samples/light_bulb/include/zb_dimmable_light.h")
    message(FATAL_ERROR "Set LOOX_ZIGBEE_DIR to the Nordic Zigbee add-on checkout.")
endif()

target_include_directories(app PRIVATE
    include
    "${LOOX_CREDENTIALS_DIR}"
    "${LOOX_ZIGBEE_DIR}/samples/light_bulb/include"
)
target_sources(app PRIVATE
    src/main.c src/mesh.c src/zigbee.c src/scenes.c src/admin.c src/console.c src/fatal.c
)
# scenes.c compiles Nordic's scene library itself.
set_property(SOURCE src/scenes.c APPEND PROPERTY INCLUDE_DIRECTORIES
    "${LOOX_ZIGBEE_DIR}/subsys/lib/zigbee_scenes"
)
