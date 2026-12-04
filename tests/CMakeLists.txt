# Debian's Catch2 can't be installed for two architectures at once, so a cross build makes its
# own, at the version Debian has.
option(PS2_FETCH_CATCH2 "Build Catch2 from its source rather than finding it" OFF)
if(PS2_FETCH_CATCH2)
    include(FetchContent)
    FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.7.1)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
else()
    find_package(Catch2 3 REQUIRED)
endif()
include(Catch)

add_executable(ps2_tests
    sanitizers.cpp
    app/input_script_test.cpp
    app/options_test.cpp
    bus/bus_test.cpp
    common/bits_test.cpp
    common/log_test.cpp
    common/ps2_float_test.cpp
    common/ps2_float_vector_test.cpp
    common/types_test.cpp
    common/usage_test.cpp
    common/state_archive_test.cpp
    ee/decoder_test.cpp
    ee/dmac_test.cpp
    ee/ee_test.cpp
    ee/exceptions_test.cpp
    ee/fpu_test.cpp
    ee/intc_test.cpp
    ee/interpreter_test.cpp
    ee/spinning_thread_test.cpp
    ee/timing_test.cpp
    ee/jit_test.cpp
    jit/backend_test.cpp
    ee/mmi_test.cpp
    ee/mmu_test.cpp
    ee/poll_loop_test.cpp
    ee/programs_test.cpp
    ee/system_registers_test.cpp
    ee/timers_test.cpp
    gs/gif_test.cpp
    iop/disc_boot_test.cpp
    iop/disc_image_test.cpp
    iop/dvd_timing_test.cpp
    iop/iop_test.cpp
    iop/iop_timing_test.cpp
    iop/memory_card_test.cpp
    iop/spu2_test.cpp
    ipu/ipu_test.cpp
    vif/vif_test.cpp
    vu/vu_core_test.cpp
    vu/vu_benchmark_test.cpp
    machine/elf_test.cpp
    machine/machine_test.cpp
    machine/overlap_test.cpp
    machine/snapshot_test.cpp
    sim/channel_test.cpp
    sim/clock_test.cpp
    sim/event_test.cpp
    sim/fiber_test.cpp
    sim/scheduler_test.cpp
    target/frames_test.cpp
    target/target_test.cpp
    vu/vector_unit_test.cpp
    vu/vu_arithmetic_test.cpp
    vu/vu_capture_test.cpp
    vu/vu_jit_test.cpp
)
target_link_libraries(ps2_tests PRIVATE ps2_app ps2_common ps2_machine ps2_target ps2_warnings
                                        Catch2::Catch2WithMain)
target_compile_definitions(ps2_tests PRIVATE
    PS2_TEST_PROGRAM_DIR="${CMAKE_CURRENT_SOURCE_DIR}/ee/programs"
)
catch_discover_tests(ps2_tests)

# The GS's tests are a program of their own, as the GS is a library of its own: linking it takes
# 2 seconds where linking every test with the whole emulator takes 16, which a change to the GS
# otherwise waits for each time (scripts/gs-check). gs/gif_test.cpp builds a machine, so it stays
# with the rest.
add_executable(ps2_gs_tests
    sanitizers.cpp
    gs/coverage_test.cpp
    gs/display_test.cpp
    gs/draw_thread_test.cpp
    gs/gs_test.cpp
    gs/interpolation_test.cpp
    gs/rasterizer_test.cpp
    gs/vram_test.cpp
)
target_link_libraries(ps2_gs_tests PRIVATE ps2_gs ps2_warnings Catch2::Catch2WithMain)
if(TARGET ps2_gs_vulkan)
    target_sources(ps2_gs_tests PRIVATE gs/gpu_vram_test.cpp)
    target_link_libraries(ps2_gs_tests PRIVATE ps2_gs_vulkan)
endif()
catch_discover_tests(ps2_gs_tests)
