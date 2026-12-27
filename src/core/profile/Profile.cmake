# Profiles for GCC PGO training

# Train a private copy of the two libraries. Use the same language standard,
# definitions and headers as the shipping objects so GCC can match the profiles.
get_target_property(cpu_sources marty_mc286 SOURCES)
get_target_property(core_sources atce_core SOURCES)
list(TRANSFORM cpu_sources PREPEND "mc286/")
add_library(train_cpu OBJECT ${cpu_sources})
add_library(train_core OBJECT ${core_sources})
get_target_property(cpu_features marty_mc286 INTERFACE_COMPILE_FEATURES)
target_compile_features(train_cpu PUBLIC ${cpu_features})
target_compile_features(train_core PUBLIC cxx_std_20 ${cpu_features})
target_include_directories(train_cpu PUBLIC "$<TARGET_PROPERTY:marty_mc286,INCLUDE_DIRECTORIES>")
target_include_directories(train_core PUBLIC "$<TARGET_PROPERTY:atce_core,INCLUDE_DIRECTORIES>")
target_compile_definitions(train_core PUBLIC "$<TARGET_PROPERTY:atce_core,COMPILE_DEFINITIONS>")

# Let GCC inline across the 286 decoder, execution unit and generated microcode.
# Use the same translation unit for instrumentation and profile use.
set_target_properties(train_cpu marty_mc286 PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 0)

add_executable(atce_train profile/Train.cpp)
target_link_libraries(atce_train PRIVATE train_core train_cpu)
target_link_options(atce_train PRIVATE -fprofile-generate)
set_target_properties(atce_train PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

# GCC derives local function IDs from its auxiliary output path. Give both
# passes the same -dumpdir, keeping the CPU and motherboard Memory.cpp apart.
set(stamp "${CMAKE_CURRENT_BINARY_DIR}/trained.h")
add_custom_command(OUTPUT "${stamp}"
    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/ClearProfiles.cmake"
    COMMAND atce_train
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS atce_train "${CMAKE_CURRENT_LIST_DIR}/ClearProfiles.cmake"
    COMMENT "Training mc286 and AT bus code" VERBATIM)
add_custom_target(atce_profile DEPENDS "${stamp}")
function(use_training target trainer)
    set(counters "${CMAKE_CURRENT_BINARY_DIR}/profiles/${target}/")
    file(MAKE_DIRECTORY "${counters}")
    add_dependencies(${target} atce_profile)
    target_compile_options(${trainer} PRIVATE -fprofile-generate -dumpdir "${counters}")
    # Including the stamp invalidates optimized objects whenever training changes.
    target_compile_options(${target} PRIVATE -fprofile-use -dumpdir "${counters}" -include "${stamp}")
endfunction()
use_training(marty_mc286 train_cpu)
use_training(atce_core train_core)
