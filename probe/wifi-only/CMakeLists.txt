# Минимальный зонд: ТОЛЬКО Wi-Fi через esp_hosted.
# Ни дисплея, ни LVGL, ни BSP, ни кодека — чистая проверка транспорта.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wifi_probe)
