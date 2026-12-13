cmake_minimum_required(VERSION 3.22)

# Build the whole engine for Android. The top level CMakeLists.txt adds SDL2,
# the Vulkan device and the shared library "main" that SDLActivity loads.
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../../../.. surrealengine)
