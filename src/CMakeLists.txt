find_package(Boost 1.83 CONFIG REQUIRED COMPONENTS context)

add_library(ps2_common STATIC common/log.cpp)
target_include_directories(ps2_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ps2_common PRIVATE ps2_warnings)

add_library(ps2_sim STATIC sim/fiber.cpp sim/process.cpp sim/scheduler.cpp)
target_link_libraries(ps2_sim PUBLIC ps2_common Boost::context PRIVATE ps2_warnings)

add_library(ps2_bus STATIC bus/bus.cpp)
target_link_libraries(ps2_bus PUBLIC ps2_common PRIVATE ps2_warnings)

add_library(ps2_ee STATIC ee/ee.cpp ee/ee_decoder.cpp ee/ee_interpreter.cpp ee/ee_state.cpp)
target_link_libraries(ps2_ee PUBLIC ps2_bus ps2_sim PRIVATE ps2_warnings)

add_library(ps2_machine STATIC machine/elf.cpp machine/machine.cpp machine/ps2.cpp)
target_link_libraries(ps2_machine PUBLIC ps2_bus ps2_ee ps2_sim PRIVATE ps2_warnings)

add_executable(ps2emu app/main.cpp)
target_link_libraries(ps2emu PRIVATE ps2_machine ps2_warnings)
