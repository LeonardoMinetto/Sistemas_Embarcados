cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(smarttag)

target_sources(app PRIVATE
    src/main.c
    src/nvs_storage.c
    src/mpu6050_impact.c
    src/mpu6050_fft.c
    src/gps_neo_m8n.c
    src/remote_config.c
    src/mqtt_telemetry.c
)

target_include_directories(app PRIVATE src)
