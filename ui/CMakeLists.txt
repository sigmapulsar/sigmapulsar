cmake_minimum_required(VERSION 3.16)
project(sigmapulsar-ui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT IMGUI_ROOT)
  message(FATAL_ERROR "Set IMGUI_ROOT to the Dear ImGui source tree")
endif()
if(NOT SD_CPP_ROOT)
  message(FATAL_ERROR "Set SD_CPP_ROOT to the stable-diffusion.cpp source tree")
endif()

find_package(SDL3 REQUIRED)

find_path(SD_STB_DIR stb_image.h
  PATHS "${SD_CPP_ROOT}/thirdparty"
  NO_DEFAULT_PATH)
if(NOT SD_STB_DIR)
  message(FATAL_ERROR "Could not find stb_image.h in ${SD_CPP_ROOT}/thirdparty")
endif()

add_executable(sigmapulsar-ui
  sd_ui.cpp
  "${IMGUI_ROOT}/imgui.cpp"
  "${IMGUI_ROOT}/imgui_draw.cpp"
  "${IMGUI_ROOT}/imgui_tables.cpp"
  "${IMGUI_ROOT}/imgui_widgets.cpp"
  "${IMGUI_ROOT}/backends/imgui_impl_sdl3.cpp"
  "${IMGUI_ROOT}/backends/imgui_impl_sdlrenderer3.cpp"
)

target_include_directories(sigmapulsar-ui PRIVATE
  "${IMGUI_ROOT}"
  "${IMGUI_ROOT}/backends"
  "${SD_STB_DIR}"
)

target_link_libraries(sigmapulsar-ui PRIVATE SDL3::SDL3 pthread)
