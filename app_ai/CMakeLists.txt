# 小智AI - AI语音与MCP主控进程
cmake_minimum_required(VERSION 3.15)
project(app_ai LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

set(XIAOZHI_SOURCES
    main.c
    hal_stub.c
    xiaozhi/xiaozhi_client.c
    xiaozhi/xiaozhi_ws.cpp
    xiaozhi/xiaozhi_iot.c
    xiaozhi/xiaozhi_mcp_local.cpp
    xiaozhi/xiaozhi_opus.c
    xiaozhi/xiaozhi_message.cpp
    xiaozhi/xiaozhi_config.c
    xiaozhi/xiaozhi_audio.cpp
    xiaozhi/aec_wrapper.cpp
    xiaozhi/vad_wrapper.cpp
    kws/kws_tflm.cpp
    kws/tensorflow/lite/experimental/microfrontend/lib/frontend.c
    kws/tensorflow/lite/experimental/microfrontend/lib/frontend_util.c
    kws/tensorflow/lite/experimental/microfrontend/lib/fft.cc
    kws/tensorflow/lite/experimental/microfrontend/lib/fft_util.cc
    kws/tensorflow/lite/experimental/microfrontend/lib/filterbank.c
    kws/tensorflow/lite/experimental/microfrontend/lib/filterbank_util.c
    kws/tensorflow/lite/experimental/microfrontend/lib/log_lut.c
    kws/tensorflow/lite/experimental/microfrontend/lib/log_scale.c
    kws/tensorflow/lite/experimental/microfrontend/lib/log_scale_util.c
    kws/tensorflow/lite/experimental/microfrontend/lib/noise_reduction.c
    kws/tensorflow/lite/experimental/microfrontend/lib/noise_reduction_util.c
    kws/tensorflow/lite/experimental/microfrontend/lib/pcan_gain_control.c
    kws/tensorflow/lite/experimental/microfrontend/lib/pcan_gain_control_util.c
    kws/tensorflow/lite/experimental/microfrontend/lib/window.c
    kws/tensorflow/lite/experimental/microfrontend/lib/window_util.c
    kws/kissfft/kiss_fft.c
    kws/kissfft/kiss_fftr.c
)

# microfrontend 的 FFT 使用 kissfft 定点 16 位实现，必须与 ESPHome 训练前端一致。
set_source_files_properties(
    kws/tensorflow/lite/experimental/microfrontend/lib/fft.cc
    kws/tensorflow/lite/experimental/microfrontend/lib/fft_util.cc
    kws/kissfft/kiss_fft.c
    kws/kissfft/kiss_fftr.c
    PROPERTIES COMPILE_DEFINITIONS "FIXED_POINT=16"
)
# TFLM 静态库以 TF_LITE_STRIP_ERROR_STRINGS + -funsigned-char 编译，调用侧必须一致。
set_source_files_properties(
    kws/kws_tflm.cpp
    PROPERTIES COMPILE_DEFINITIONS "TF_LITE_STRIP_ERROR_STRINGS;TF_LITE_MCU_DEBUG_LOG"
               COMPILE_OPTIONS "-funsigned-char"
)

option(T113_APM_NEON "Prefer the Cortex-A7 WebRTC build when available" ON)
set(APM_ROOT "${CMAKE_SOURCE_DIR}/external_libs/webrtc_apm")
if(T113_APM_NEON AND EXISTS "${APM_ROOT}/t113_neon_libs/.ready")
    set(APM_LIB_DIR "${APM_ROOT}/t113_neon_libs")
else()
    set(APM_LIB_DIR "${APM_ROOT}/build_t113")
endif()
message(STATUS "WebRTC APM: ${APM_LIB_DIR}")
file(GLOB_RECURSE WEBRTC_APM_LIBS "${APM_LIB_DIR}/*.a")

add_executable(app_ai ${XIAOZHI_SOURCES})

target_include_directories(app_ai PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/xiaozhi
    ${CMAKE_SOURCE_DIR}/platform/t113/include
    ${CMAKE_SOURCE_DIR}/platform/t113/include/cJSON
    ${CMAKE_SOURCE_DIR}/platform/t113/include/curl
    ${CMAKE_SOURCE_DIR}/platform/t113/include/opus
    ${CMAKE_SOURCE_DIR}/platform/t113/include/libwebsockets
    ${CMAKE_SOURCE_DIR}/platform/t113/include/alsa
    ${CMAKE_CURRENT_SOURCE_DIR}/kws
    ${CMAKE_CURRENT_SOURCE_DIR}/kws/kissfft
    ${CMAKE_SOURCE_DIR}/platform/t113/include/tflite-micro
    ${CMAKE_SOURCE_DIR}/platform/t113/include/tflite-micro/third_party/tflite_c_headers
    ${CMAKE_SOURCE_DIR}/platform/t113/include/tflite-micro/tensorflow/lite/micro/tools/make/downloads/flatbuffers/include
    ${CMAKE_SOURCE_DIR}/component/ipc
    ${CMAKE_SOURCE_DIR}/component/hal
    ${CMAKE_SOURCE_DIR}/external_libs/webrtc_apm
    ${CMAKE_SOURCE_DIR}/external_libs/webrtc_apm/webrtc
    ${CMAKE_SOURCE_DIR}/external_libs/webrtc_apm/subprojects/abseil-cpp-20240722.0
)

target_link_directories(app_ai PRIVATE
    ${CMAKE_SOURCE_DIR}/platform/t113/lib
)

target_link_libraries(app_ai PRIVATE
    ipc
    curl
    websockets
    cjson
    ssl
    crypto
    nghttp2
    mbedtls
    mbedx509
    mbedcrypto
    m
    tensorflow-microlite
    opus
    asound
    pthread
    stdc++
    ${WEBRTC_APM_LIBS}
    sherpa-ncnn-vad
)

# 崩溃时 backtrace_symbols_fd 能拿到函数名（strip 后仍保留动态符号）
target_link_options(app_ai PRIVATE -rdynamic)

add_executable(ai_guard ai_guard.cpp)
