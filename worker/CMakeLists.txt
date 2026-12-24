cmake_minimum_required(VERSION 3.16)
project(sd-worker LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT SD_CPP_ROOT)
  message(FATAL_ERROR "Set SD_CPP_ROOT to the stable-diffusion.cpp source tree")
endif()

if(NOT SD_CPP_BUILD)
  set(SD_CPP_BUILD "${SD_CPP_ROOT}/build")
endif()

find_path(SD_INCLUDE_DIR stable-diffusion.h
  PATHS "${SD_CPP_ROOT}/include" "${SD_CPP_ROOT}"
  NO_DEFAULT_PATH)
find_path(SD_STB_DIR stb_image_write.h
  PATHS "${SD_CPP_ROOT}/thirdparty"
  NO_DEFAULT_PATH)
find_library(SD_LIB stable-diffusion
  PATHS "${SD_CPP_BUILD}" "${SD_CPP_BUILD}/bin" "${SD_CPP_BUILD}/lib"
  NO_DEFAULT_PATH)

if(NOT SD_INCLUDE_DIR OR NOT SD_STB_DIR OR NOT SD_LIB)
  message(FATAL_ERROR "Could not find stable-diffusion headers or library. Build stable-diffusion.cpp first.")
endif()

set(SD_STATIC_LIBS
  "${SD_CPP_BUILD}/ggml/src/libggml.a"
  "${SD_CPP_BUILD}/ggml/src/libggml-cpu.a"
  "${SD_CPP_BUILD}/ggml/src/ggml-vulkan/libggml-vulkan.a"
  "${SD_CPP_BUILD}/ggml/src/libggml-base.a"
  "${SD_CPP_BUILD}/thirdparty/libwebp/libwebpdemux.a"
  "${SD_CPP_BUILD}/thirdparty/libwebp/libwebpmux.a"
  "${SD_CPP_BUILD}/thirdparty/libwebp/libwebp.a"
  "${SD_CPP_BUILD}/thirdparty/libwebp/libsharpyuv.a"
  "${SD_CPP_BUILD}/thirdparty/libwebm/libwebm.a")

add_executable(sd-worker sd_worker.cpp)
target_include_directories(sd-worker PRIVATE "${SD_INCLUDE_DIR}" "${SD_STB_DIR}")
target_link_libraries(sd-worker PRIVATE "${SD_LIB}" ${SD_STATIC_LIBS} gomp pthread dl vulkan m)
set_target_properties(sd-worker PROPERTIES
  BUILD_RPATH "$ORIGIN"
  INSTALL_RPATH "$ORIGIN")
