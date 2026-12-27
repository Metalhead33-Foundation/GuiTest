# An out-of-tree MhLib consumer (CMake flavour) - and the starting point of a game repository.
#
#   cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/mhlib-prefix
#   cmake --build build
#   ./build/MhLibConsumer                       # runs from the build directory
#   cmake --install build --prefix /tmp/MyGame  # the shipped layout: one self-contained directory
cmake_minimum_required(VERSION 3.22)
project(MhLibConsumer VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Pin the engine version the game was written against (SameMajorVersion compatibility).
find_package(MhLib 1.0 CONFIG REQUIRED)

add_executable(MhLibConsumer main.cpp)
# The same target names work for an installed prefix and for add_subdirectory(extern/MhLib).
target_link_libraries(MhLibConsumer PRIVATE MhLib::Lotte)

# Where the game's binary and every engine shared object go when installed. "." is the Unreal
# layout - one directory holding the executable, the engine libraries and the backends.
set(GAME_INSTALL_DIR "." CACHE STRING "Install directory for the game binary and engine runtime")
install(TARGETS MhLibConsumer RUNTIME DESTINATION "${GAME_INSTALL_DIR}")
# Copies the engine runtime beside the binary after each build, sets RPATH to $ORIGIN, and
# installs the same files beside the installed binary.
mhlib_deploy_runtime(MhLibConsumer INSTALL_DESTINATION "${GAME_INSTALL_DIR}")
