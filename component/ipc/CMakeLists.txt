cmake_minimum_required(VERSION 3.15)

add_library(ipc STATIC
    ipc.c
)

target_include_directories(ipc PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(ipc PUBLIC pthread)
