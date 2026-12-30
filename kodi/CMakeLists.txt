# Builds visualization.ps3earth.dll, the Kodi add-on that shows the Earth. See build_kodi.ps1.

cmake_minimum_required(VERSION 3.25)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../CMakeLists.txt" version REGEX "^project\\(PS3Earth VERSION ")
string(REGEX MATCH "[0-9]+\\.[0-9]+(\\.[0-9]+)?" version "${version}")   # the same as the program's
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)   # inside the add-on, so that it needs nothing installed
project(ps3earth_kodi VERSION ${version} LANGUAGES C CXX)
if(NOT MSVC)
    message(FATAL_ERROR "This needs the compiler of Visual Studio")
endif()
cmake_path(GET CMAKE_CURRENT_SOURCE_DIR PARENT_PATH earth)

set(KODI_DEV_KIT "" CACHE PATH "The include folder of Kodi's add-on development kit")
if(NOT EXISTS "${KODI_DEV_KIT}/kodi/AddonBase.h")
    message(FATAL_ERROR "KODI_DEV_KIT must be the folder that has kodi/AddonBase.h")
endif()

# ---- SDL, inside the add-on ----

set(SDL_RELEASE 3.4.22)
set(archive "${earth}/toolchain/SDL3-${SDL_RELEASE}.zip")
if(NOT EXISTS "${archive}")
    set(archive "https://github.com/libsdl-org/SDL/releases/download/release-${SDL_RELEASE}/SDL3-${SDL_RELEASE}.zip")
endif()
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
foreach(part AUDIO CAMERA JOYSTICK HAPTIC HIDAPI SENSOR)   # only its window and graphics parts are used
    set(SDL_${part} OFF CACHE BOOL "" FORCE)
endforeach()
include(FetchContent)
FetchContent_Declare(SDL3 URL "${archive}"
    URL_HASH SHA256=a1835e60125cce9a84ebc6f8cc45895b548d6d4303ff6a35567440b21d3d0fe8)
FetchContent_MakeAvailable(SDL3)

# ---- the add-on ----

configure_file(addon.xml.in addon.xml @ONLY)
add_library(visualization.ps3earth SHARED visualization.cpp engine.cpp prepare.cpp clock.cpp)
target_include_directories(visualization.ps3earth SYSTEM PRIVATE "${KODI_DEV_KIT}")
target_compile_features(visualization.ps3earth PRIVATE cxx_std_20)
target_compile_definitions(visualization.ps3earth PRIVATE EARTH_VERSION="${PROJECT_VERSION}" TARGET_WINDOWS UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(visualization.ps3earth PRIVATE /W4 /wd4456 /wd4458 /utf-8 /permissive-)   # not about hidden names
target_link_libraries(visualization.ps3earth PRIVATE SDL3::SDL3-static d3d11 dxguid d3dcompiler comdlg32 ws2_32)
