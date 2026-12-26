find_package(libobs REQUIRED)
find_package(obs-frontend-api REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Widgets Network)
# FindFFmpeg.cmake скопируйте из obs-studio/cmake/finders в cmake/finders вашего проекта
find_package(FFmpeg REQUIRED COMPONENTS avformat avcodec avutil swscale)

target_sources(${CMAKE_PROJECT_NAME} PRIVATE
  src/plugin-main.cpp
  src/thumbnailer.cpp src/thumbnailer.hpp
  src/video-player.cpp src/video-player.hpp
  src/video-player-window.cpp src/video-player-window.hpp
  src/clips-window.cpp src/clips-window.hpp
  src/youtube.cpp src/youtube.hpp
  src/common.hpp)

target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE
  OBS::libobs OBS::obs-frontend-api
  Qt6::Core Qt6::Widgets Qt6::Network
  FFmpeg::avformat FFmpeg::avcodec FFmpeg::avutil FFmpeg::swscale)

set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES
  AUTOMOC ON AUTOUIC ON AUTORCC ON)