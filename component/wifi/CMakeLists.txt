# WiFi管理组件
cmake_minimum_required(VERSION 3.15)
project(wifi)

# 源文件
set(WIFI_SOURCES
    wpa_manager.c
    utils/base_utils.c
)

# 静态库
add_library(wifi STATIC ${WIFI_SOURCES})

# 头文件路径
target_include_directories(wifi PUBLIC
    .
    common
    utils
    ${CMAKE_SOURCE_DIR}/component/osal
)

# 链接库
target_link_libraries(wifi osal pthread)
