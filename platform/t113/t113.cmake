# T113 平台交叉编译配置

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

# 编译器路径 (通过 -DTOOLCHAIN_PATH 传入)
set(CMAKE_C_COMPILER ${TOOLCHAIN_PATH}/arm-openwrt-linux-gcc)
set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PATH}/arm-openwrt-linux-g++)

# 链接目录
add_link_options(-L${CMAKE_CURRENT_LIST_DIR}/lib -Wl,-rpath-link,${CMAKE_CURRENT_LIST_DIR}/lib)

# 编译选项
add_compile_options(-I${CMAKE_CURRENT_LIST_DIR}/src/porting)
add_compile_options(-I${CMAKE_SOURCE_DIR})
add_compile_options(-I${CMAKE_SOURCE_DIR}/lvgl/demos)
add_compile_options(-I${CMAKE_CURRENT_LIST_DIR}/include)
add_compile_options(-I${CMAKE_CURRENT_LIST_DIR}/include/freetype)

# ARM 架构编译选项。默认面向板端发布；需要调试时使用 -DT113_DEBUG=ON。
option(T113_DEBUG "Keep debug symbols and disable size optimization" OFF)
if(T113_DEBUG)
    set(T113_OPT_FLAGS -O0 -g)
else()
    set(T113_OPT_FLAGS -Os -g0)
endif()
add_compile_options(
    -march=armv7-a -mtune=cortex-a7 -mfpu=neon -mfloat-abi=hard
    ${T113_OPT_FLAGS} -funwind-tables -ffunction-sections -fdata-sections
)

# 链接选项（语音推理库仅在 app_ai 中按需链接，避免污染 demo 与 app_bt）
add_link_options(-lpthread -lrt -ldl -lm -lz -lbz2 -rdynamic -fPIC -Wl,--gc-sections)
