cmake_minimum_required(VERSION 3.21)
project(CustomDialogueHandler VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets)
find_package(zstd CONFIG REQUIRED)

add_executable(CustomDialogueHandler WIN32
    src/main.cpp
    src/mods/CustomDialogueHandler.cpp
    src/mods/CustomDialogueMerge.cpp
)
target_include_directories(CustomDialogueHandler PRIVATE src)
target_link_libraries(CustomDialogueHandler PRIVATE Qt6::Widgets)
if(TARGET zstd::libzstd_static)
    target_link_libraries(CustomDialogueHandler PRIVATE zstd::libzstd_static)
else()
    target_link_libraries(CustomDialogueHandler PRIVATE zstd::libzstd_shared)
endif()
if(MINGW)
    target_compile_options(CustomDialogueHandler PRIVATE -Wall -Wextra -Wpedantic)
    target_link_options(CustomDialogueHandler PRIVATE -static-libgcc -static-libstdc++)
endif()
set_target_properties(CustomDialogueHandler PROPERTIES OUTPUT_NAME "Custom Dialogue Handler")
