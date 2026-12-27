# garlic-player: the core and the frontends in one project (e.g. for CLion). The old Qt 5 code in legacy/ is not
# part of it.
cmake_minimum_required(VERSION 3.31)

# macOS: the oldest version std::format of the core runs on (to_chars); the same for the core, SDL and the player
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set(CMAKE_OSX_DEPLOYMENT_TARGET 13.3 CACHE STRING "Oldest macOS the player runs on" FORCE)
endif()

project(garlic-player LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJCXX) # the CEF wrapper and the SDL player have .mm files on macOS
endif()
option(GARLIC_PLAYER_SDL "Build the SDL3 player (src/player-ui/sdl)" ON)

enable_testing() # ctest in the build directory runs the tests of the frontends
add_subdirectory(src/core)
if(GARLIC_PLAYER_SDL)
    add_subdirectory(src/player-ui/sdl)
endif()
