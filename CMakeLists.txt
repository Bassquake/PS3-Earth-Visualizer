# Builds ps3-earth-visualizer for Windows and Linux on x64 and arm64, and for Macs.
#
# First, on Windows: extract_qrc.ps1, convert_shaders.ps1, compile_shaders.ps1 and prepare_textures.ps1 create
# shaders/ and textures/ from earth.qrc. Both folders work on every platform, so for Linux just copy them over.
#
#   Windows:  build.ps1 [-Arch x64|arm64]     (uses the portable tools in toolchain/)
#   Linux:    cmake --preset linux && cmake --build --preset linux
#             (linux-arm64 instead of linux builds for arm64 on an x64 machine; see cmake/linux-arm64.cmake)
#   macOS:    cmake --preset macos && cmake --build --preset macos
#             (one app for Intel and Apple Silicon. It needs Xcode's command line tools, and no files from earth.qrc:
#             the user gives those to the app. .github/workflows/macos.yml does this on GitHub.)
#   Android:  build_android.ps1               (on Windows, with the SDK and NDK from Android Studio)
#   cpack --preset <name> then makes a zip or tar.gz that runs from any folder.
#
# Linux needs CMake 3.25 and a C++17 compiler. An installed SDL 3.4 or later is used if there is one. Otherwise SDL
# is downloaded and built, which needs its development packages: see docs/README-linux.md in the SDL source.
# This set was tested on Ubuntu 24.04:
#   build-essential cmake pkg-config libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev
#   libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl1-mesa-dev
#   libgl1-mesa-dev libgles2-mesa-dev libdrm-dev libgbm-dev libdbus-1-dev libudev-dev libasound2-dev libpulse-dev
# To run, it needs a Vulkan driver (mesa-vulkan-drivers, or the graphics card's own).

cmake_minimum_required(VERSION 3.25)
project(PS3Earth VERSION 0.5 LANGUAGES C CXX)   # the release version, shown in the window title and package names

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# ---- SDL ----

option(EARTH_SYSTEM_SDL "Use an installed SDL3 when there is one" ON)
if(APPLE)
    set(metal ON)
    set(EARTH_SYSTEM_SDL OFF)   # built in, so that the app needs nothing else
else()
    set(metal OFF)
endif()
option(EARTH_METAL "Convert shaders for Metal. Only Macs draw with it, but --metal can show the result anywhere" ${metal})
option(EARTH_VR "Build the version for VR headsets (Android only; see build_android.ps1 -Vr)" OFF)
set(SDL_RELEASE 3.4.22)
set(SDL_HASH a1835e60125cce9a84ebc6f8cc45895b548d6d4303ff6a35567440b21d3d0fe8)
set(SDL_TAG release-${SDL_RELEASE})
if(EARTH_VR)   # needs OpenXR in SDL, which 3.6 will have. Until then this is a preview of it.
    set(EARTH_SYSTEM_SDL OFF)
    set(SDL_RELEASE 3.5.2)
    set(SDL_HASH 0facef0c3e32161e71c14e353ed6367c9e7698e7340880865b400c5619a3a261)
    set(SDL_TAG preview-${SDL_RELEASE})
endif()
if(EARTH_SYSTEM_SDL)
    find_package(SDL3 3.4 CONFIG QUIET COMPONENTS SDL3-shared)
endif()
if(SDL3_FOUND)
    message(STATUS "Using SDL ${SDL3_VERSION} from ${SDL3_DIR}")
else()
    set(archive "${CMAKE_SOURCE_DIR}/toolchain/SDL3-${SDL_RELEASE}.zip")
    if(NOT EXISTS "${archive}")
        set(archive "https://github.com/libsdl-org/SDL/releases/download/${SDL_TAG}/SDL3-${SDL_RELEASE}.zip")
    endif()
    message(STATUS "Building SDL from ${archive}")
    if(APPLE)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
    else()
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    endif()
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    include(FetchContent)
    FetchContent_Declare(SDL3 URL "${archive}"
        URL_HASH SHA256=${SDL_HASH})
    FetchContent_MakeAvailable(SDL3)
endif()

# ---- SPIRV-Cross, which converts the shaders for Metal ----

if(EARTH_METAL)
    set(tag vulkan-sdk-1.4.370.0)
    set(archive "${CMAKE_SOURCE_DIR}/toolchain/SPIRV-Cross-${tag}.tar.gz")
    if(NOT EXISTS "${archive}")
        set(archive "https://github.com/KhronosGroup/SPIRV-Cross/archive/refs/tags/${tag}.tar.gz")
    endif()
    foreach(part CLI ENABLE_TESTS ENABLE_HLSL ENABLE_CPP ENABLE_REFLECT ENABLE_C_API ENABLE_UTIL)
        set(SPIRV_CROSS_${part} OFF CACHE BOOL "" FORCE)
    endforeach()
    set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
    include(FetchContent)
    FetchContent_Declare(spirv_cross URL "${archive}" SYSTEM
        URL_HASH SHA256=b18cbcbc564ba21853e2d77956de949157cf70cf50928a7f97a5287e70494093)
    FetchContent_MakeAvailable(spirv_cross)
endif()

# ---- the program ----

if(ANDROID)   # the app loads the program as a library; build_android.ps1 makes the APK
    add_library(globe SHARED src/main.cpp)
else()
    add_executable(globe src/main.cpp)
endif()
set_source_files_properties(src/main.cpp PROPERTIES COMPILE_DEFINITIONS "EARTH_VERSION=\"${PROJECT_VERSION}\"")
if(WIN32)
    target_sources(globe PRIVATE src/menu_windows.cpp)
endif()
if(WIN32)   # the icon and version that Explorer shows
    configure_file(src/globe.rc.in globe.rc @ONLY)
    target_sources(globe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/globe.rc")
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/globe.rc" PROPERTIES OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/src/icon.ico")
endif()
target_compile_features(globe PRIVATE cxx_std_17)
if(APPLE)
    target_link_libraries(globe PRIVATE SDL3::SDL3-static)
else()
    target_link_libraries(globe PRIVATE SDL3::SDL3-shared)
endif()
if(EARTH_METAL)
    target_compile_definitions(globe PRIVATE EARTH_METAL)
    target_link_libraries(globe PRIVATE spirv-cross-msl)
endif()
# Everything sits in one folder, which can be moved or copied as a whole.
set_target_properties(globe PROPERTIES
    OUTPUT_NAME ps3-earth-visualizer   # the program's file name
    CXX_EXTENSIONS OFF
    WIN32_EXECUTABLE ON
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/bin>"
    INSTALL_RPATH "$ORIGIN")
if(APPLE)   # an app with everything inside
    set(app "${CMAKE_BINARY_DIR}/bin/PS3 Earth Visualizer.app")
    target_sources(globe PRIVATE src/icon.icns)
    set_source_files_properties(src/icon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(globe PROPERTIES
        OUTPUT_NAME "PS3 Earth Visualizer"
        INSTALL_RPATH ""
        MACOSX_BUNDLE ON
        MACOSX_BUNDLE_BUNDLE_NAME "PS3 Earth Visualizer"
        MACOSX_BUNDLE_GUI_IDENTIFIER com.bassquake.ps3earth
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_ICON_FILE icon.icns
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/package/Info.plist.in")
    # Apple Silicon only starts signed programs. This signature says nothing about who made it.
    add_custom_command(TARGET globe POST_BUILD COMMAND codesign --force --sign - "${app}" VERBATIM)
endif()
if(MSVC)
    target_compile_options(globe PRIVATE /W4 /utf-8)
else()
    target_compile_options(globe PRIVATE -Wall -Wextra)
endif()
if(MINGW)
    target_link_options(globe PRIVATE -static)   # compiler runtime only; SDL stays a DLL
endif()
if(ANDROID)
    set_target_properties(globe PROPERTIES OUTPUT_NAME main)
    if(EARTH_VR)
        # The OpenXR headers, and its loader, which build_android.ps1 puts in the APK. SDL loads that by itself.
        set(openxr openxr_loader_for_android-1.1.65.aar)
        set(archive "${CMAKE_SOURCE_DIR}/toolchain/${openxr}")
        if(NOT EXISTS "${archive}")
            set(archive "https://github.com/KhronosGroup/OpenXR-SDK-Source/releases/download/release-1.1.65/${openxr}")
        endif()
        FetchContent_Declare(openxr URL "${archive}" DOWNLOAD_NAME openxr.zip
            URL_HASH SHA256=a298c326085b09181c85235fb04d37510939bd30938ed4322c093c09780e8643)
        FetchContent_MakeAvailable(openxr)
        target_include_directories(globe SYSTEM PRIVATE "${openxr_SOURCE_DIR}/prefab/modules/headers/include")
        target_compile_definitions(globe PRIVATE EARTH_VR)
    endif()
    return()
endif()
if(WIN32)
    add_custom_command(TARGET globe POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:globe> $<TARGET_FILE_DIR:globe>
        COMMAND_EXPAND_LISTS)
endif()

# ---- shaders and textures, copied to data/ next to the program ----

set(data "${CMAKE_BINARY_DIR}/bin/data")
if(APPLE)
    set(data "${app}/Contents/Resources/data")
endif()
set(data_files)
set(sony_files)   # those made from earth.qrc. They are never packaged: setup.ps1 makes them on the user's PC.
set(own_files)

function(sort_file folder file)
    if(folder MATCHES "^${CMAKE_SOURCE_DIR}/src")
        set(own_files ${own_files} "${file}" PARENT_SCOPE)
    else()
        set(sony_files ${sony_files} "${file}" PARENT_SCOPE)
    endif()
endfunction()

function(stage_file from to)
    if(NOT EXISTS "${from}")
        message(FATAL_ERROR "${from} is missing. Create shaders/ and textures/ with the scripts listed at the top of CMakeLists.txt.")
    endif()
    add_custom_command(OUTPUT "${data}/${to}" DEPENDS "${from}"
        COMMAND ${CMAKE_COMMAND} -E copy "${from}" "${data}/${to}" VERBATIM)
    set(data_files ${data_files} "${data}/${to}" PARENT_SCOPE)
    sort_file("${from}" "${to}")
    set(sony_files ${sony_files} PARENT_SCOPE)
    set(own_files ${own_files} PARENT_SCOPE)
endfunction()

# Shaders are recompiled when DXC is available. It has no Linux arm64 release, so otherwise the binaries that
# compile_shaders.ps1 made are used; they are the same for every processor.
if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
    file(GLOB dxc_hints "${CMAKE_SOURCE_DIR}/toolchain/dxc-*/bin/arm64")
else()
    file(GLOB dxc_hints "${CMAKE_SOURCE_DIR}/toolchain/dxc-*/bin/x64")
endif()
find_program(DXC dxc HINTS ${dxc_hints} DOC "DirectX Shader Compiler (optional)")
if(DXC)
    message(STATUS "Compiling shaders with ${DXC}")
else()
    message(STATUS "DXC not found: using the shader binaries made by compile_shaders.ps1")
endif()

set(shader_formats spv)            # Vulkan
if(WIN32)
    list(APPEND shader_formats dxil)   # Direct3D 12
endif()
foreach(shader lib/gaia/CubeEarthLayer lib/gaia/TiledStars lib/gaia/TiledStarsCopy lib/gaia/Sun lib/gaia/Moon lib/atm/atm tone exposure ui bright merge stars
        lib/glutils/Gaussian lib/glutils/BloomCone lib/glutils/AccGlare lib/glutils/ToneMerge)
    set(folder "${CMAKE_SOURCE_DIR}/shaders")
    if(shader MATCHES "^(tone|exposure|ui|bright|merge|stars)$")
        set(folder "${CMAKE_SOURCE_DIR}/src/shaders")
    elseif(APPLE)
        continue()   # the user gives Sony's files to the app
    endif()
    foreach(stage vert frag)
        set(name "${shader}.${stage}")
        if(stage STREQUAL "vert" AND shader MATCHES "glutils|exposure|^(ui|bright|merge|stars)$|StarsCopy" AND NOT shader MATCHES "Gaussian")
            continue()   # these are used with Gaussian.vert, tone.vert or TiledStars.vert
        endif()
        stage_file("${folder}/${name}.layout" "shaders/${name}.layout")
        foreach(format ${shader_formats})
            if(NOT DXC)
                stage_file("${folder}/${name}.${format}" "shaders/${name}.${format}")
                continue()
            endif()
            set(profile ps_6_0)
            if(stage STREQUAL "vert")
                set(profile vs_6_0)
            endif()
            if(format STREQUAL "spv")
                set(options -spirv -fspv-target-env=vulkan1.0 -fvk-use-dx-position-w)
            else()
                set(options -Wno-ignored-attributes)
            endif()
            set(output "${data}/shaders/${name}.${format}")
            cmake_path(GET output PARENT_PATH output_folder)
            add_custom_command(OUTPUT "${output}" DEPENDS "${folder}/${name}.hlsl"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${output_folder}"
                COMMAND "${DXC}" -nologo -T ${profile} -E main ${options} -Fo "${output}" "${folder}/${name}.hlsl"
                COMMENT "Compiling ${name}.${format}" VERBATIM)
            list(APPEND data_files "${output}")
            sort_file("${folder}" "shaders/${name}.${format}")
        endforeach()
    endforeach()
endforeach()

if(NOT APPLE)
foreach(layer ground_cm specular clouds)
    foreach(face RANGE 5)
        stage_file("${CMAKE_SOURCE_DIR}/textures/${layer}_${face}.png" "textures/${layer}_${face}.png")
    endforeach()
endforeach()
file(GLOB camera_paths CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/camera/*.path")
if(NOT camera_paths)
    message(FATAL_ERROR "camera/ is empty: run prepare_camera.ps1")
endif()
foreach(file ${camera_paths})
    cmake_path(GET file FILENAME name)
    stage_file("${file}" "camera/${name}")
endforeach()
foreach(file stars.png sun_disc.png optical_depth.dump ground_light.dump)
    stage_file("${CMAKE_SOURCE_DIR}/textures/${file}" "textures/${file}")
endforeach()
stage_file("${CMAKE_SOURCE_DIR}/src/icon.png" "icon.png")   # the window's icon on Linux
endif()
add_custom_target(data ALL DEPENDS ${data_files})
add_dependencies(globe data)

# ---- test, install, package ----

include(CTest)
if(BUILD_TESTING)
    # Draws one frame off screen; needs a working Vulkan or Direct3D 12 driver. On a Mac it is the setup screen, with Metal.
    if(APPLE)
        add_test(NAME render COMMAND globe --debug --check "${CMAKE_BINARY_DIR}/render.png")
    else()
        add_test(NAME render COMMAND globe --debug --screenshot "${CMAKE_BINARY_DIR}/render.png")
    endif()
    set_tests_properties(render PROPERTIES TIMEOUT 60 ENVIRONMENT "SDL_ASSERT=abort")
endif()

if(APPLE)
    # Copied as it is, because any change would break its signature.
    install(DIRECTORY "${app}" DESTINATION . USE_SOURCE_PERMISSIONS COMPONENT globe)
else()
    install(TARGETS globe RUNTIME DESTINATION . COMPONENT globe)
    foreach(file ${own_files})   # not the files from earth.qrc
        cmake_path(GET file PARENT_PATH folder)
        install(FILES "${data}/${file}" DESTINATION "data/${folder}" COMPONENT globe)
    endforeach()
endif()
list(JOIN sony_files "\n" text)
file(WRITE "${CMAKE_BINARY_DIR}/files.txt" "${text}\n")
configure_file(package/README.txt README.txt @ONLY)
install(FILES "${CMAKE_BINARY_DIR}/README.txt" DESTINATION . COMPONENT globe)
install(FILES LICENSE DESTINATION licenses RENAME PS3-Earth-Visualizer.txt COMPONENT globe)
file(GLOB sdl_license "${CMAKE_SOURCE_DIR}/toolchain/SDL3-*/LICENSE.txt" "${CMAKE_BINARY_DIR}/_deps/sdl3-src/LICENSE.txt")
if(sdl_license)
    list(GET sdl_license 0 sdl_license)
    install(FILES "${sdl_license}" DESTINATION licenses RENAME SDL3.txt COMPONENT globe)
endif()
if(EARTH_METAL)
    install(FILES "${spirv_cross_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME SPIRV-Cross.txt COMPONENT globe)
endif()
if(MINGW)
    install(FILES "${llvm}/LICENSE.TXT" DESTINATION licenses RENAME LLVM-runtime.txt COMPONENT globe)
    install(FILES "${llvm}/${triple}/share/mingw32/COPYING.MinGW-w64-runtime.txt" "${llvm}/${triple}/share/mingw32/COPYING.winpthreads.txt"
        DESTINATION licenses COMPONENT globe)
endif()
if(WIN32)
    install(FILES $<TARGET_RUNTIME_DLLS:globe> DESTINATION . COMPONENT globe)
elseif(TARGET SDL3-shared AND NOT APPLE)   # built here rather than installed on the system
    install(TARGETS SDL3-shared LIBRARY DESTINATION . NAMELINK_SKIP COMPONENT globe)
endif()

string(TOLOWER "${CMAKE_SYSTEM_NAME}" system)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
    set(arch arm64)
else()
    set(arch x64)
endif()
if(WIN32)   # what setup.ps1 needs. dxil.dll is left out: its license is stricter, and dxc works without it.
    install(FILES setup.ps1 extract_qrc.ps1 convert_shaders.ps1 compile_shaders.ps1 prepare_textures.ps1 prepare_camera.ps1
        "${CMAKE_BINARY_DIR}/files.txt" DESTINATION setup COMPONENT globe)
    install(FILES tools/RsxShaderConverter.cs DESTINATION setup/tools COMPONENT globe)
    file(GLOB dxc_folder "${CMAKE_SOURCE_DIR}/toolchain/dxc-*")
    if(dxc_folder)
        list(GET dxc_folder -1 dxc_folder)
        cmake_path(GET dxc_folder FILENAME dxc_name)
        install(FILES "${dxc_folder}/bin/${arch}/dxc.exe" "${dxc_folder}/bin/${arch}/dxcompiler.dll"
            DESTINATION "setup/toolchain/${dxc_name}/bin/${arch}" COMPONENT globe)
        install(FILES "${dxc_folder}/LICENSE-LLVM.txt" DESTINATION licenses RENAME DirectXShaderCompiler.txt COMPONENT globe)
    else()
        message(WARNING "toolchain/ has no dxc-*: a package made now cannot prepare the files from earth.qrc")
    endif()
endif()
if(APPLE)
    set(system macos)
    set(arch universal)
endif()
set(CPACK_PACKAGE_FILE_NAME "ps3-earth-v${PROJECT_VERSION}-${system}-${arch}")
if(WIN32 OR APPLE)
    set(CPACK_GENERATOR ZIP)
else()
    set(CPACK_GENERATOR TGZ)
endif()
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
set(CPACK_COMPONENTS_ALL globe)
set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
include(CPack)
