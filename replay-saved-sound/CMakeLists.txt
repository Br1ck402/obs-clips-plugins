cmake_minimum_required(VERSION 3.16)
project(replay-saved-sound VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(libobs REQUIRED)
find_package(obs-frontend-api REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_library(replay-saved-sound MODULE src/plugin.cpp)

target_link_libraries(replay-saved-sound PRIVATE
    OBS::libobs
    OBS::obs-frontend-api
    Qt6::Widgets)

if(WIN32)
    target_link_libraries(replay-saved-sound PRIVATE winmm)
endif()

set_target_properties(replay-saved-sound PROPERTIES PREFIX "")