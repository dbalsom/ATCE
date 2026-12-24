add_executable(machine_execution_tests MachineExecutionTests.cpp)
target_link_libraries(machine_execution_tests PRIVATE atce_core)
add_test(NAME machine_execution COMMAND machine_execution_tests)
file(GLOB atce_bios_chips CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/roms/BIOS_5170_20OCT87_U27_AWARD_3.03GS_27256.BIN"
    "${PROJECT_SOURCE_DIR}/roms/BIOS_5170_20OCT87_U47_AWARD_3.03GS_27256.BIN")
list(LENGTH atce_bios_chips chip_count)
if(chip_count EQUAL 2)
    add_test(NAME award_5170_reset COMMAND machine_execution_tests "${CMAKE_SOURCE_DIR}/atce.default.toml")
endif()

add_executable(machine_config_tests MachineConfigTests.cpp)
target_link_libraries(machine_config_tests PRIVATE atce_core)
add_test(NAME machine_config COMMAND machine_config_tests)

add_executable(floppy_drop_tests FloppyDropTests.cpp ../src/gui/FloppyDrop.cpp)
target_include_directories(floppy_drop_tests PRIVATE .. "${CMAKE_BINARY_DIR}/src/gui")
target_compile_features(floppy_drop_tests PRIVATE cxx_std_20)
target_link_libraries(floppy_drop_tests PRIVATE imgui)
add_test(NAME floppy_drop COMMAND floppy_drop_tests)

add_executable(ide_tests IdeTests.cpp)
target_link_libraries(ide_tests PRIVATE atce_core)
add_test(NAME ide COMMAND ide_tests "${PROJECT_SOURCE_DIR}/atce.default.toml")

add_executable(test_bus_tests TestBusTests.cpp)
target_link_libraries(test_bus_tests PRIVATE atce_core)
add_test(NAME test_bus COMMAND test_bus_tests)

add_executable(bus_transfer_tests BusTransferTests.cpp)
target_link_libraries(bus_transfer_tests PRIVATE atce_core)
add_test(NAME bus_transfer COMMAND bus_transfer_tests)

add_executable(vga_tests VgaTests.cpp)
target_link_libraries(vga_tests PRIVATE atce_core)
add_test(NAME vga COMMAND vga_tests)

add_executable(serial_tests SerialTests.cpp)
target_link_libraries(serial_tests PRIVATE atce_core)
add_test(NAME serial COMMAND serial_tests)

add_executable(rtc_tests RtcTests.cpp)
target_link_libraries(rtc_tests PRIVATE atce_core)
add_test(NAME rtc COMMAND rtc_tests)

add_executable(pit_tests PitTests.cpp)
target_link_libraries(pit_tests PRIVATE atce_core)
add_test(NAME pit COMMAND pit_tests)
