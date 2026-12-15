cmake_minimum_required(VERSION 3.15)
project(carla-minimal)

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 17)

add_definitions(-DDEBUG -DCARLA_PLUGIN_UI_CLASS_PREFIX=Standalone)
add_subdirectory(Carla/cmake)

find_package(PkgConfig)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(SDL2_ttf REQUIRED SDL2_ttf)

add_executable(carla-minimal main.cpp
  Carla/source/utils/CarlaPluginUI.cpp
  carla_host.cpp)

target_include_directories(carla-minimal PUBLIC Carla/source/backend)
target_include_directories(carla-minimal PUBLIC Carla/source/includes)
target_include_directories(carla-minimal PUBLIC Carla/source/modules/distrho)
target_include_directories(carla-minimal PUBLIC Carla/source/utils)

target_include_directories(carla-minimal PRIVATE ${SDL2_INCLUDE_DIRS} )
target_link_libraries(carla-minimal PUBLIC carla-standalone ${SDL2_LIBRARIES} ${SDL2_ttf_LIBRARIES})
