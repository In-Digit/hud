# Fiona-HUD — модуль HUD для ESP32-P4 (JC1060P470C-I_W_Y)
# Только P4. Сопроцессор C6 не прошивается никогда.

cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Вендорные компоненты живут внутри проекта (BSP под нашу панель — не обновляем из реестра).
set(EXTRA_COMPONENT_DIRS
    ./components
)

# Наследие vendor-демо: их код не наш, глушить предупреждения проще, чем править.
add_compile_options(-Wno-format)
add_compile_options(-Wno-ignored-qualifiers)
add_compile_options(-Wno-attributes)
add_compile_options(-Wno-unused-function)

project(fiona_hud)
