idf_component_register(
    SRCS "main.c" "epd_uc8176.c" "gfx.c" "fonts.c" "ui.c" "code_store.c" "web_server.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi nvs_flash esp_event esp_netif esp_driver_spi esp_driver_gpio esp_common spiffs esp_http_server mdns
)

# 把 data/ 目录打成 SPIFFS 镜像，和 storage 分区一起烧录
spiffs_create_partition_image(storage ../data FLASH_IN_PROJECT)
