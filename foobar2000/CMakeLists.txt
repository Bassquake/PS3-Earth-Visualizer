# Builds the foobar2000 component foo_ps3_earth.dll, a panel that shows the Earth. See build_foobar2000.ps1.
#
# It needs Visual Studio with "Desktop development with C++": foobar2000 passes C++ objects to its components, which only
# works when both come from the same kind of compiler. FOOBAR2000_SDK is the unpacked SDK from foobar2000.org.

cmake_minimum_required(VERSION 3.25)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../CMakeLists.txt" version REGEX "^project\\(PS3Earth VERSION ")
string(REGEX MATCH "[0-9]+\\.[0-9]+(\\.[0-9]+)?" version "${version}")   # the same as the program's
# foobar2000 brings its own C++ runtime, which may be older than this compiler. So the component has one inside.
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
project(foo_ps3_earth VERSION ${version} LANGUAGES C CXX)
if(NOT MSVC)
    message(FATAL_ERROR "foobar2000 components need the compiler of Visual Studio")
endif()
cmake_path(GET CMAKE_CURRENT_SOURCE_DIR PARENT_PATH earth)

set(FOOBAR2000_SDK "" CACHE PATH "The unpacked foobar2000 SDK")
if(NOT EXISTS "${FOOBAR2000_SDK}/foobar2000/SDK/foobar2000.h")
    message(FATAL_ERROR "FOOBAR2000_SDK must be the folder of the unpacked foobar2000 SDK")
endif()

# ---- SDL, inside the component: another component may bring a different SDL3.dll ----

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

# ---- the SDK: the same files as in its own projects ----

function(sdk_library name project)
    file(READ "${FOOBAR2000_SDK}/${project}" text)
    cmake_path(GET project PARENT_PATH folder)
    string(REGEX MATCHALL "<ClCompile Include=\"[^\"]+\"" matches "${text}")
    set(files)
    foreach(match ${matches})
        string(REGEX REPLACE ".*\"([^\"]+)\"" "\\1" file "${match}")
        if(NOT file STREQUAL "nix-objects.cpp")
            list(APPEND files "${FOOBAR2000_SDK}/${folder}/${file}")
        endif()
    endforeach()
    add_library(${name} STATIC ${files})
    target_include_directories(${name} SYSTEM PUBLIC "${FOOBAR2000_SDK}/foobar2000" "${FOOBAR2000_SDK}")
    target_compile_definitions(${name} PUBLIC UNICODE _UNICODE)
    target_compile_features(${name} PUBLIC cxx_std_20)
    target_compile_options(${name} PRIVATE /MP /W0)
endfunction()
sdk_library(pfc pfc/pfc.vcxproj)
sdk_library(foobar2000_sdk foobar2000/SDK/foobar2000_SDK.vcxproj)
sdk_library(component_client foobar2000/foobar2000_component_client/foobar2000_component_client.vcxproj)

# ---- the component ----

configure_file(foo_ps3_earth.rc.in foo_ps3_earth.rc @ONLY)
add_library(foo_ps3_earth SHARED panel.cpp engine.cpp track.cpp "${CMAKE_CURRENT_BINARY_DIR}/foo_ps3_earth.rc")
target_compile_definitions(foo_ps3_earth PRIVATE EARTH_VERSION="${PROJECT_VERSION}" NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(foo_ps3_earth PRIVATE /W4 /wd4456 /wd4458 /utf-8 /permissive-)   # not about hidden names
target_link_libraries(foo_ps3_earth PRIVATE component_client foobar2000_sdk pfc SDL3::SDL3-static
    "${FOOBAR2000_SDK}/foobar2000/shared/shared-x64.lib" comdlg32)
