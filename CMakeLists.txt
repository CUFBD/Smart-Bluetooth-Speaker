cmake_minimum_required(VERSION 3.15)
project(xiaozhi_bt_ai VERSION 1.0)

if(SIMULATOR_LINUX)
    message(STATUS "Building for Linux x86 simulator (demo + app_bt)")
    add_compile_definitions(SIMULATOR_LINUX)
    add_subdirectory(platform/x86linux)
else()
    message(STATUS "Building for T113 platform (demo + app_ai + app_bt)")
    add_subdirectory(platform/t113)
endif()

# 共享组件
add_subdirectory(component/osal)
add_subdirectory(component/wifi)
add_subdirectory(component/net)
add_subdirectory(component/player)
add_subdirectory(component/font)
add_subdirectory(component/ipc)
add_subdirectory(component/bt_audio)

# LVGL图形库
add_subdirectory(lvgl)

# UI进程 (demo) 与 蓝牙守护进程 (app_bt)
add_subdirectory(app)
add_subdirectory(app_bt)

# AI语音与MCP主控进程 (依赖 T113 交叉编译的 WebRTC APM / Sherpa-NCNN 库)
if(NOT SIMULATOR_LINUX)
    add_subdirectory(app_ai)
endif()
