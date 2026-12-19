set(MC286_BUILD_TESTS ${XTCE_BUILD_TESTS})
add_subdirectory(mc286)

add_library(xtce_core STATIC AtaDevice.cpp HardDisk.cpp IdeController.cpp Memory.cpp Machine.cpp MachineConfig.cpp
    Rtc.cpp TemporaryFilePath.cpp
    vga/Vga.cpp vga/VgaDisplay.cpp vga/Crtc.cpp vga/AttributeController.cpp
    vga/GraphicsController.cpp vga/Sequencer.cpp)
target_compile_features(xtce_core PUBLIC cxx_std_20)
target_include_directories(xtce_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../SDL/include
)
target_link_libraries(xtce_core PUBLIC marty_mc286)
target_compile_definitions(xtce_core PUBLIC BLIP_PHASE_BITS=8)

# Embed the default VGA BIOS. Other option ROMs load from [[rom]] entries.
function(embed_option_rom symbol filename)
    set(binary "${CMAKE_CURRENT_SOURCE_DIR}/../../roms/${filename}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${binary}")
    file(READ "${binary}" hex HEX)
    string(REGEX REPLACE "(..)" "0x\\1,\n" bytes "${hex}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${symbol}.inc" "static constexpr uint8_t ${symbol}[] = {\n${bytes}};\n")
endfunction()

embed_option_rom(VgaRom VGABIOS-lgpl-latest.at.bin)
target_include_directories(xtce_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
