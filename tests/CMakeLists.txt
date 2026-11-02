find_package(Catch2 3 REQUIRED)
include(Catch)

add_executable(ps2_tests
    bus/bus_test.cpp
    common/bits_test.cpp
    common/log_test.cpp
    common/ps2_float_test.cpp
    common/types_test.cpp
    ee/decoder_test.cpp
    ee/dmac_test.cpp
    ee/ee_test.cpp
    ee/exceptions_test.cpp
    ee/fpu_test.cpp
    ee/intc_test.cpp
    ee/interpreter_test.cpp
    ee/mmi_test.cpp
    ee/mmu_test.cpp
    ee/programs_test.cpp
    ee/system_registers_test.cpp
    ee/timers_test.cpp
    gs/display_test.cpp
    gs/gif_test.cpp
    gs/gs_test.cpp
    gs/rasterizer_test.cpp
    gs/vram_test.cpp
    iop/disc_boot_test.cpp
    iop/iop_test.cpp
    iop/memory_card_test.cpp
    iop/spu2_test.cpp
    ipu/ipu_test.cpp
    vif/vif_test.cpp
    vu/vu_core_test.cpp
    machine/elf_test.cpp
    machine/machine_test.cpp
    sim/channel_test.cpp
    sim/event_test.cpp
    sim/fiber_test.cpp
    sim/scheduler_test.cpp
    vu/vector_unit_test.cpp
    vu/vu_arithmetic_test.cpp
)
target_link_libraries(ps2_tests PRIVATE ps2_common ps2_machine ps2_warnings Catch2::Catch2WithMain)
target_compile_definitions(ps2_tests PRIVATE
    PS2_TEST_PROGRAM_DIR="${CMAKE_CURRENT_SOURCE_DIR}/ee/programs"
)
catch_discover_tests(ps2_tests)
