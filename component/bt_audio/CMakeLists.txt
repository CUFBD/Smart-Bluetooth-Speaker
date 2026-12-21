cmake_minimum_required(VERSION 3.15)

set(BT_AUDIO_DIR ${CMAKE_CURRENT_LIST_DIR})
set(BT_AUDIO_INC ${BT_AUDIO_DIR}/include)
set(BT_AUDIO_LIB ${BT_AUDIO_DIR}/lib)

add_library(bt_audio STATIC
    ${BT_AUDIO_DIR}/app_bt_audio.c
)

target_include_directories(bt_audio PUBLIC
    ${BT_AUDIO_DIR}
    ${BT_AUDIO_INC}
)

if(SIMULATOR_LINUX)
    target_compile_definitions(bt_audio PUBLIC SIMULATOR_LINUX)
    target_link_libraries(bt_audio PUBLIC pthread)
else()
    target_link_directories(bt_audio PUBLIC
        ${BT_AUDIO_LIB}
        ${CMAKE_SOURCE_DIR}/platform/t113/lib
    )
    target_link_options(bt_audio PUBLIC
        -Wl,-rpath-link,${BT_AUDIO_LIB}
        -Wl,-rpath-link,${CMAKE_SOURCE_DIR}/platform/t113/lib
    )
    target_link_libraries(bt_audio PUBLIC
        btmg
        wirelesscom
        shared-mainloop
        bluetooth-internal
        gio-2.0
        dbus-1
        asound
        json-c
        pthread
    )
endif()
