cmake_minimum_required(VERSION 3.15)
project(app_bt LANGUAGES C)

add_executable(app_bt
    main.c
)

target_link_libraries(app_bt PRIVATE
    bt_audio
    ipc
    pthread
)
