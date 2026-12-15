set(MC286_BUILD_TESTS ${XTCE_BUILD_TESTS})
add_subdirectory(mc286)

add_library(xtce_core STATIC AtaDevice.cpp HardDisk.cpp IdeController.cpp Memory.cpp Machine.cpp MachineConfig.cpp
    Cga.cpp Crtc.cpp Rtc.cpp TemporaryFilePath.cpp)
target_compile_features(xtce_core PUBLIC cxx_std_20)
target_include_directories(xtce_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../SDL/include
)
target_link_libraries(xtce_core PUBLIC marty_mc286)
target_compile_definitions(xtce_core PUBLIC BLIP_PHASE_BITS=8)
