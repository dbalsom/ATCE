set(MC286_BUILD_TESTS ${XTCE_BUILD_TESTS})
add_subdirectory(mc286)

add_library(atce_core STATIC AtaDevice.cpp HardDisk.cpp IdeController.cpp Memory.cpp Machine.cpp MachineConfig.cpp
    Rtc.cpp Serial.cpp Uart16550A.cpp TemporaryFilePath.cpp
    vga/Vga.cpp vga/VgaDisplay.cpp vga/Crtc.cpp vga/AttributeController.cpp
    vga/GraphicsController.cpp vga/Sequencer.cpp)
target_compile_features(atce_core PUBLIC cxx_std_20)
target_include_directories(atce_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../SDL/include
)
target_link_libraries(atce_core PUBLIC marty_mc286)
target_compile_definitions(atce_core PUBLIC BLIP_PHASE_BITS=8)

# Embed the default VGA BIOS. Other option ROMs load from [[rom]] entries.
function(embed_option_rom symbol filename)
    set(binary "${CMAKE_CURRENT_SOURCE_DIR}/../../roms/${filename}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${binary}")
    file(READ "${binary}" hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1,\n" bytes "${hex}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${symbol}.inc" "static constexpr uint8_t ${symbol}[] = {\n${bytes}};\n")
endfunction()

embed_option_rom(VgaRom VGABIOS-lgpl-latest.at.bin)
target_include_directories(atce_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

option(ATCE_PROFILE_CORE "Train GCC on a small 286 workload for native Release builds" ON)
if(ATCE_PROFILE_CORE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
   CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 12 AND CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT CMAKE_CROSSCOMPILING AND NOT CMAKE_CONFIGURATION_TYPES)
    include(profile/Profile.cmake)
endif()
