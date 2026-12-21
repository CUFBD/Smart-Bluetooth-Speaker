cmake_minimum_required(VERSION 3.15)
project(app_bt LANGUAGES CXX)

add_executable(app_bt
    main.cpp
)

target_link_libraries(app_bt PRIVATE
    bt_audio
    ipc
    pthread
)

target_compile_features(app_bt PRIVATE cxx_std_17)
