cmake_minimum_required(VERSION 3.16)

# set the output directory for built objects.
# This makes sure that the dynamic library goes into the build directory automatically.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")

# prevent installing to system directories. 
set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}" CACHE INTERNAL "")

# Declare the project
project(atce)

if (APPLE OR EMSCRIPTEN)
    set(BUILD_SHARED_LIBS OFF CACHE INTERNAL "")    # Disable shared builds on platforms where it does not make sense to use them
endif()

if(MSVC)
    if(NOT CMAKE_GENERATOR STREQUAL "Ninja")
        add_compile_options(/MP)				# parallelize each target, unless Ninja is the generator
        add_compile_options(/std:c++latest)
    endif()
endif()

# Set the name of the executable
set(EXECUTABLE_NAME ${PROJECT_NAME})

add_executable(${EXECUTABLE_NAME})

if(WIN32)
    # Explorer and SDL both use the executable's first icon group.
    enable_language(RC)
    target_sources(${EXECUTABLE_NAME} PRIVATE resources/ATCE.rc)
    set_source_files_properties(resources/ATCE.rc PROPERTIES
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/resources"
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/ATCE.ico")
endif()

# Keep locally built ROMs, assembler listings and host tools out of the bundle.
set(vgabios_sources
    BUGS COPYING ChangeLog Makefile Notes README README.md TODO
    at-int10.h at-shifts.sed biossums.c clext.c dataseghack
    vbe.c vbe.h vbe_display_api.txt vbetables-gen.c vgabios.c vgabios.h vgafonts.h vgatables.h
    tests/check_cpu.py tests/testbios.c
    tests/lfbprof/Makefile tests/lfbprof/lfbprof.c tests/lfbprof/lfbprof.h)
list(TRANSFORM vgabios_sources PREPEND "firmware/vgabios/source/")

# Keep paths in the shipped configuration relative to its own directory.
foreach(asset IN ITEMS atce.default.toml atce.example.toml roms/ide_at.bin
        firmware/vgabios/README.md firmware/vgabios/COPYING ${vgabios_sources}
        packaging/xub/README.md packaging/xub/XUB-Copyrights.txt packaging/xub/XUB-LICENSE.txt)
    set(asset_source "${CMAKE_CURRENT_SOURCE_DIR}/${asset}")
    if(asset STREQUAL "packaging/xub/README.md" AND DEFINED ENV{GITHUB_ACTIONS})
        set(repo "$ENV{GITHUB_SERVER_URL}/$ENV{GITHUB_REPOSITORY}")
        configure_file("${asset_source}" "${CMAKE_CURRENT_BINARY_DIR}/generated/${asset}" COPYONLY)
        set(asset_source "${CMAKE_CURRENT_BINARY_DIR}/generated/${asset}")
        file(APPEND "${asset_source}" "\n[Browse this build's XUB source](${repo}/tree/$ENV{GITHUB_SHA}/firmware/xub) "
            "or [download the source archive](${repo}/archive/$ENV{GITHUB_SHA}.zip).\n")
    endif()
    if(APPLE)
        get_filename_component(asset_dir "${asset}" DIRECTORY)
        target_sources(${EXECUTABLE_NAME} PRIVATE "${asset_source}")
        # Ship the VGA BIOS sources without compiling them into the host app.
        set_source_files_properties("${asset_source}" PROPERTIES
            HEADER_FILE_ONLY TRUE
            MACOSX_PACKAGE_LOCATION "Resources/${asset_dir}")
    elseif(CMAKE_CONFIGURATION_TYPES)
        foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
            configure_file("${asset_source}" "${CMAKE_BINARY_DIR}/${config}/${asset}" COPYONLY)
        endforeach()
    else()
        configure_file("${asset_source}" "${CMAKE_BINARY_DIR}/${CMAKE_BUILD_TYPE}/${asset}" COPYONLY)
    endif()
endforeach()

target_include_directories(${EXECUTABLE_NAME}
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src/moo
        ${CMAKE_SOURCE_DIR}/src/third_party/blip_buffer
        ${CMAKE_SOURCE_DIR}/src/third_party/CLI11)

# Add your sources to the target
target_sources(${EXECUTABLE_NAME} 
    PRIVATE
        src/main.cpp
        src/benchmark.cpp
        src/benchmark.h
        src/atce.h
        src/third_party/blip_buffer/Blip_Buffer.cpp
)

option(XTCE_DEBUG_SYMBOLS "Include application debug symbols in optimized builds" OFF)
option(XTCE_BUILD_TESTS "Build CPU and device regression tests" OFF)
if(XTCE_BUILD_TESTS)
    enable_testing()
endif()
add_subdirectory(src/core)
add_subdirectory(src/frontend)
add_subdirectory(src/gui)
target_link_libraries(${EXECUTABLE_NAME} PRIVATE atce_core)

if(XTCE_BUILD_TESTS)
    add_subdirectory(tests)
endif()

# Keep symbols for CLion runtime inspection without changing optimization.
if(XTCE_DEBUG_SYMBOLS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${EXECUTABLE_NAME} PRIVATE -g)
endif()

# Set C++ version
target_compile_features(${EXECUTABLE_NAME} PUBLIC cxx_std_20)

# on Web targets, we need CMake to generate a HTML webpage. 
if(EMSCRIPTEN)
	set(CMAKE_EXECUTABLE_SUFFIX ".html" CACHE INTERNAL "")
endif()

# Helper to silence dev warnings inside a subdirectory's CMakeLists.txt
macro(add_subdirectory_quiet dir)
    # Backup current setting
    set(_no_dev_backup "$CACHE{CMAKE_SUPPRESS_DEVELOPER_WARNINGS}")
    # Turn off dev warnings
    set(CMAKE_SUPPRESS_DEVELOPER_WARNINGS ON CACHE INTERNAL "" FORCE)
    # Please for the love of God just shut up about CMake deprecations
    set(CMAKE_WARN_DEPRECATED OFF CACHE BOOL "" FORCE)
    # Add the subdirectory as usual
    add_subdirectory(${dir} ${ARGN})
    # Restore previous setting
    set(CMAKE_SUPPRESS_DEVELOPER_WARNINGS ${_no_dev_backup} CACHE INTERNAL "" FORCE)
endmacro()

# Configure SDL by calling its CMake file.
# we use EXCLUDE_FROM_ALL so that its install targets and configs don't
# pollute upwards into our configuration.
add_subdirectory_quiet(SDL EXCLUDE_FROM_ALL)

# Add ImGui
add_library(imgui STATIC
        imgui/imgui.cpp
        imgui/imgui_draw.cpp
        imgui/imgui_tables.cpp
        imgui/imgui_widgets.cpp
        imgui/imgui_demo.cpp
        imgui/backends/imgui_impl_sdl3.cpp
        imgui/backends/imgui_impl_sdlrenderer3.cpp
)

target_compile_features(imgui PRIVATE cxx_std_20)

target_include_directories(imgui
        PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/imgui
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/imgui
                ${CMAKE_CURRENT_SOURCE_DIR}/imgui/backends
)

# Link ImGui to SDL
target_link_libraries(imgui PUBLIC SDL3::SDL3)

# Keep SDL_mixer for additional sound sources, with only PCM/WAV support.
set(SDLMIXER_VENDORED ON)
set(SDLMIXER_WAVE ON CACHE BOOL "Enable WAVE audio" FORCE)
foreach(decoder IN ITEMS
        AIFF AU VOC
        FLAC FLAC_LIBFLAC FLAC_DRFLAC
        GME MOD MOD_XMP
        MP3 MP3_DRMP3 MP3_MPG123
        MIDI MIDI_FLUIDSYNTH MIDI_TIMIDITY
        OPUS VORBIS_STB VORBIS_VORBISFILE VORBIS_TREMOR
        WAVPACK)
    set(SDLMIXER_${decoder} OFF CACHE BOOL "Unused SDL_mixer decoder" FORCE)
endforeach()
add_subdirectory_quiet(SDL_mixer EXCLUDE_FROM_ALL)

# Only zlib is needed from the SDL_image tree, for compressed SST files.
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "Build unused zlib example programs" FORCE)
add_subdirectory_quiet(SDL_image/external/zlib EXCLUDE_FROM_ALL)

# Create a canonical ZLIB::ZLIB alias from whatever target zlib’s CMake defines
if (TARGET zlibstatic)
    add_library(ZLIB::ZLIB ALIAS zlibstatic)
elseif (TARGET zlib)
    add_library(ZLIB::ZLIB ALIAS zlib)
else()
    message(FATAL_ERROR "Could not find zlib or zlibstatic target in SDL_image/external/zlib")
endif()

target_compile_definitions(${EXECUTABLE_NAME} PRIVATE MOO_USE_ZLIB)

# Link SDL to our executable. This also makes its include directory available to us.
target_link_libraries(${EXECUTABLE_NAME} PUBLIC
    imgui
    SDL3_mixer::SDL3_mixer
    SDL3::SDL3
    ZLIB::ZLIB
)

target_compile_definitions(${EXECUTABLE_NAME} PUBLIC SDL_MAIN_USE_CALLBACKS)

# set some extra configs for each platform
set_target_properties(${EXECUTABLE_NAME} PROPERTIES 
    # Launch without a console window when opened from Explorer.
    WIN32_EXECUTABLE TRUE
    # On macOS, make a proper .app bundle instead of a bare executable
    MACOSX_BUNDLE TRUE
    # Set the Info.plist file for Apple Mobile platforms. Without this file, your app
    # will not launch. 
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/Info.plist.in"

    # in Xcode, create a Scheme in the schemes dropdown for the app.
    XCODE_GENERATE_SCHEME TRUE
    # Identification for Xcode
    XCODE_ATTRIBUTE_BUNDLE_IDENTIFIER "com.dbalsom.atce"
	XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.dbalsom.atce"
	XCODE_ATTRIBUTE_CURRENTYEAR "${CURRENTYEAR}"
)

# MinGW's runtime DLLs need to be beside the Windows GUI executable when it
# is launched from Explorer or a shell without the compiler on PATH.
if(MINGW)
    get_filename_component(compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    foreach(runtime libstdc++-6.dll libwinpthread-1.dll libgcc_s_seh-1.dll libgcc_s_dw2-1.dll libgcc_s_sjlj-1.dll)
        set(runtime_path "${compiler_bin}/${runtime}")
        if(EXISTS "${runtime_path}")
            add_custom_command(TARGET ${EXECUTABLE_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${runtime_path}" "$<TARGET_FILE_DIR:${EXECUTABLE_NAME}>"
                VERBATIM)
        endif()
    endforeach()
endif()

# on Visual Studio, set our app as the default project
set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT "${EXECUTABLE_NAME}")

# Stage the macOS app where the DMG workflow expects it.
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    install(TARGETS ${EXECUTABLE_NAME}
        BUNDLE DESTINATION release COMPONENT Runtime
    )

    # Fix dependencies in the installed app that will actually go into the DMG.
    install(CODE "
        include(BundleUtilities)
        fixup_bundle(
            \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/release/${EXECUTABLE_NAME}.app\"
            \"\"
            \"${CMAKE_BINARY_DIR}/$<CONFIG>;${CMAKE_BINARY_DIR}\")
    " COMPONENT Runtime)
    set(CPACK_GENERATOR "DragNDrop")
    include(CPack)
endif()
