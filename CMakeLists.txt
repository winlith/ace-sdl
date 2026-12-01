cmake_minimum_required(VERSION 3.20)
project(ace_sdl CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(ACE_BUILD_APP "Build the SDL2 platform layer and the ace executable" ON)

if(MSVC)
  add_compile_options(/W4 /utf-8)
  # fopen/getenv/strncpy are used as in standard C++; silence MSVC's "unsafe" C4996 for them.
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

# Engine core: no SDL allowed here.
file(GLOB TOPGUN_SOURCES CONFIGURE_DEPENDS
  src/core/*.cpp src/res/*.cpp src/gfx/*.cpp src/sprite/*.cpp
  src/vm/*.cpp src/services/*.cpp src/host/*.cpp)
add_library(topgun STATIC ${TOPGUN_SOURCES})
target_include_directories(topgun PUBLIC src)

# SDL2 platform layer and the ace executable
if(ACE_BUILD_APP)
  find_package(SDL2 REQUIRED)
  find_package(SDL2_ttf 2.20 REQUIRED)
  find_package(SDL2_mixer 2.6 REQUIRED)
  file(GLOB PLATFORM_SOURCES CONFIGURE_DEPENDS src/platform/sdl2/*.cpp)
  add_library(topgun_platform_sdl2 STATIC ${PLATFORM_SOURCES})
  target_link_libraries(topgun_platform_sdl2 PUBLIC topgun SDL2::SDL2 SDL2_ttf::SDL2_ttf SDL2_mixer::SDL2_mixer)

  # App logic as a library; main() is in its own file.
  file(GLOB APP_SOURCES CONFIGURE_DEPENDS src/app/*.cpp)
  list(FILTER APP_SOURCES EXCLUDE REGEX "/main\\.cpp$")
  add_library(ace_app STATIC ${APP_SOURCES})
  target_link_libraries(ace_app PUBLIC topgun topgun_platform_sdl2)

  add_executable(ace src/app/main.cpp)
  target_link_libraries(ace PRIVATE ace_app)
  if(MSVC)
    # A Windows-subsystem program (no console window), still entered through the standard main().
    set_target_properties(ace PROPERTIES WIN32_EXECUTABLE ON)
    target_link_options(ace PRIVATE /ENTRY:mainCRTStartup)
  endif()

  # The assets (fonts, soundfonts with their licences) are copied next to the ace binary on every
  # build, not only at configure time.
  add_custom_target(ace_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:ace>/assets
    COMMENT "Copying assets next to ace")
  add_dependencies(ace ace_assets)
endif()
