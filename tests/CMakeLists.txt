find_package(Catch2 3 REQUIRED)
include(Catch)

add_executable(ps2_tests
    bus/bus_test.cpp
    common/bits_test.cpp
    common/log_test.cpp
    common/types_test.cpp
    ee/decoder_test.cpp
    ee/ee_test.cpp
    ee/interpreter_test.cpp
    machine/elf_test.cpp
    machine/machine_test.cpp
    sim/channel_test.cpp
    sim/event_test.cpp
    sim/fiber_test.cpp
    sim/scheduler_test.cpp
)
target_link_libraries(ps2_tests PRIVATE ps2_common ps2_machine ps2_warnings Catch2::Catch2WithMain)
catch_discover_tests(ps2_tests)
