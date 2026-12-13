cmake_minimum_required(VERSION 3.22)
project(surrealengine_android)

# This library is the place where the engine sources go once they compile for
# Android. Today it holds only the status entry point, so that the APK build
# works and can be tested on a device.
add_library(surrealengine_android SHARED
	native-lib.cpp
)

target_compile_features(surrealengine_android PRIVATE cxx_std_20)

find_library(log-lib log)
target_link_libraries(surrealengine_android PRIVATE ${log-lib})
