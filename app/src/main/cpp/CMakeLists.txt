cmake_minimum_required(VERSION 3.22.1)
project(tiff2png)
set(CMAKE_CXX_STANDARD 17)
add_library(tiff2png SHARED convert.cpp)
target_compile_options(tiff2png PRIVATE -O3)   # arm64 NEON auto-vectorisation is on by default
target_link_options(tiff2png PRIVATE -Wl,-z,max-page-size=16384)
target_link_libraries(tiff2png z log)
