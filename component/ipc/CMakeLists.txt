cmake_minimum_required(VERSION 3.15)

add_library(ipc STATIC
    ipc.cpp
)

target_include_directories(ipc PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(ipc PUBLIC pthread)

target_compile_features(ipc PRIVATE cxx_std_17)
