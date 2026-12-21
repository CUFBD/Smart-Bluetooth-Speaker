# 小智AI - UI进程 (demo)
cmake_minimum_required(VERSION 3.15)
project(demo)

# 子目录
add_subdirectory(res)

# 源文件
aux_source_directory(. SOURCES)
aux_source_directory(ui SOURCES)
aux_source_directory(ui/data SOURCES)
aux_source_directory(ui/utils SOURCES)
aux_source_directory(ui/utils/clock SOURCES)
aux_source_directory(ui/utils/file SOURCES)

# 可执行文件
add_executable(demo ${SOURCES})
target_compile_features(demo PRIVATE cxx_std_17)

# 头文件路径
target_include_directories(demo PRIVATE
    ./
    ui/
    ui/data/
    ui/utils/
    ui/utils/clock/
    ui/utils/file/
    res/
    res/color/
    res/font/
    res/music/
    res/image/
    ${CMAKE_SOURCE_DIR}/lvgl
    ${CMAKE_SOURCE_DIR}/lvgl/src
    ${CMAKE_SOURCE_DIR}/lvgl/demos
    ${CMAKE_SOURCE_DIR}/component/hal
    ${CMAKE_SOURCE_DIR}/component/wifi
    ${CMAKE_SOURCE_DIR}/component/net
    ${CMAKE_SOURCE_DIR}/component/net/inc
    ${CMAKE_SOURCE_DIR}/component/osal
    ${CMAKE_SOURCE_DIR}/component/font
    ${CMAKE_SOURCE_DIR}/component/player
    ${CMAKE_SOURCE_DIR}/component/ipc
)

# 链接库
target_link_libraries(demo PRIVATE
    lvgl_demos
    lvgl
    lvgl_porting
    wifi
    http
    player
    font
    ipc
    freetype
    wpa_client
    uapi
    m
    dl
    pthread
)

# 崩溃回溯保留函数名
target_link_options(demo PRIVATE -rdynamic)

# 资源路径
if(SIMULATOR_LINUX)
    add_compile_definitions(SIMULATOR_LINUX)
    set(PROJECT_RES_URL ${PROJECT_BINARY_DIR}/res/)
else()
    set(PROJECT_RES_URL /usr/res/)
endif()
target_compile_definitions(demo PUBLIC PROJECT_RES_URL="${PROJECT_RES_URL}")
message(STATUS "PROJECT_RES_URL is ${PROJECT_RES_URL}")
