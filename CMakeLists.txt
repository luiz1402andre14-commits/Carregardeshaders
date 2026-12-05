cmake_minimum_required(VERSION 3.18)
project(ShaderLoaderMod C CXX)
set(CMAKE_CXX_STANDARD 17)

# xhook: git clone https://github.com/iqiyi/xHook third_party/xhook
set(XH third_party/xhook/libxhook/jni)
file(GLOB XHOOK_SRC ${XH}/*.c)

add_library(shaderloader SHARED shader_loader.cpp ${XHOOK_SRC})
target_include_directories(shaderloader PRIVATE ${XH})
target_link_libraries(shaderloader log android)
