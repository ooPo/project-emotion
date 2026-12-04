find_package(Boost 1.83 CONFIG REQUIRED COMPONENTS context)

add_library(ps2_common STATIC common/log.cpp common/perf_map.cpp common/ps2_float.cpp common/ps2_float_vector.cpp
            common/thread_name.cpp common/usage.cpp)
target_include_directories(ps2_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ps2_common PRIVATE ps2_warnings)

add_library(ps2_sim STATIC sim/clock.cpp sim/det_log.cpp sim/fiber.cpp sim/process.cpp sim/scheduler.cpp)
find_package(Threads REQUIRED)
target_link_libraries(ps2_sim PUBLIC ps2_common Boost::context Threads::Threads PRIVATE ps2_warnings)

add_library(ps2_bus STATIC bus/bus.cpp)
target_link_libraries(ps2_bus PUBLIC ps2_common PRIVATE ps2_warnings)

# The JIT's IR and its back ends (docs/jit-ir.md), which the EE's and the VUs' JITs share.
find_package(asmjit CONFIG REQUIRED)
add_library(ps2_jit STATIC jit/code_buffer.cpp jit/ir.cpp jit/ir_eval.cpp jit/ir_liveness.cpp
            jit/ir_x64.cpp jit/ir_a64.cpp)
target_link_libraries(ps2_jit PUBLIC ps2_common PRIVATE ps2_warnings asmjit::asmjit)

add_library(ps2_vu STATIC vu/vector_unit.cpp vu/vu_arithmetic.cpp vu/vu_capture.cpp vu/vu_core.cpp vu/vu_hazards.cpp
            vu/vu_jit.cpp vu/vu_lower.cpp)
target_link_libraries(ps2_vu PUBLIC ps2_bus ps2_jit PRIVATE ps2_warnings)

add_library(ps2_iop STATIC
    iop/cdvd.cpp
    iop/dvd_timing.cpp
    iop/disc_boot.cpp
    iop/disc_image.cpp
    iop/host_files.cpp
    iop/memory_card.cpp
    iop/iop.cpp
    iop/iop_timing.cpp
    iop/iop_dmac.cpp
    iop/iop_intc.cpp
    iop/iop_registers.cpp
    iop/iop_timers.cpp
    iop/pad.cpp
    iop/sif.cpp
    iop/sio2.cpp
    iop/spu2.cpp
    iop/spu2_reverb.cpp
    iop/spu2_voice.cpp
)
target_link_libraries(ps2_iop PUBLIC ps2_bus ps2_sim PRIVATE ps2_warnings)

add_library(ps2_ipu STATIC ipu/ipu.cpp ipu/ipu_bitstream.cpp ipu/ipu_macroblock.cpp ipu/ipu_tables.cpp)
target_link_libraries(ps2_ipu PUBLIC ps2_bus ps2_sim PRIVATE ps2_warnings)

add_library(ps2_vif STATIC vif/vif.cpp)
target_link_libraries(ps2_vif PUBLIC ps2_bus ps2_sim ps2_vu PRIVATE ps2_warnings)

add_library(ps2_ee STATIC
    ee/ee.cpp
    ee/ee_dmac.cpp
    ee/ee_decoder.cpp
    ee/ee_exceptions.cpp
    ee/ee_fpu.cpp
    ee/ee_intc.cpp
    ee/ee_interpreter.cpp
    ee/ee_jit.cpp
    ee/ee_link.cpp
    ee/ee_link_a64.cpp
    ee/ee_poll_loop.cpp
    ee/ee_poll_skip.cpp
    ee/ee_mmi.cpp
    ee/ee_mmu.cpp
    ee/ee_state.cpp
    ee/ee_system_registers.cpp
    ee/ee_timers.cpp
)
target_link_libraries(ps2_ee PUBLIC ps2_bus ps2_iop ps2_sim ps2_vu ps2_jit PRIVATE ps2_warnings asmjit::asmjit)

add_library(ps2_gs STATIC
    gif/gif.cpp
    gs/coverage.cpp
    gs/display.cpp
    gs/draw_thread.cpp
    gs/gs.cpp
    gs/gs_usage.cpp
    gs/interpolation.cpp
    gs/software_renderer.cpp
    gs/texture.cpp
    gs/video_clock.cpp
    gs/vram.cpp
)
find_package(Threads REQUIRED)
target_link_libraries(ps2_gs PUBLIC ps2_bus ps2_sim Threads::Threads PRIVATE ps2_warnings)

# The GPU GS, through Vulkan compute. Shaders are compiled to SPIR-V at build time and built into
# the executable as headers.
find_package(Vulkan COMPONENTS glslc)
if(Vulkan_FOUND AND Vulkan_GLSLC_EXECUTABLE)
    set(PS2_SHADERS clut draw upload)
    set(shader_headers "")
    foreach(shader ${PS2_SHADERS})
        set(source ${CMAKE_CURRENT_SOURCE_DIR}/gs/vulkan/shaders/${shader}.comp)
        set(words ${CMAKE_CURRENT_BINARY_DIR}/gs/vulkan/shaders/${shader}.inc)
        set(header ${CMAKE_CURRENT_BINARY_DIR}/gs/vulkan/shaders/${shader}.h)
        # glslc writes the SPIR-V as a C initializer of 32-bit words, which the header includes.
        # (Converting the binary in a CMake script had come to take most of an hour for draw's.)
        add_custom_command(
            OUTPUT ${words}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/gs/vulkan/shaders
            COMMAND ${Vulkan_GLSLC_EXECUTABLE} --target-env=vulkan1.2 -O -mfmt=c -o ${words} ${source}
            DEPENDS ${source}
            COMMENT "Compiling shader ${shader}")
        file(CONFIGURE OUTPUT ${header} CONTENT "#pragma once
// Built from a shader; don't edit.
#include <cstdint>
inline constexpr std::uint32_t ${shader}_spirv[] =
#include \"${shader}.inc\"
;
")
        list(APPEND shader_headers ${words} ${header})
    endforeach()
    add_library(ps2_gs_vulkan STATIC gs/vulkan/gpu_drawing.cpp gs/vulkan/gpu_primitive.cpp
                                     gs/vulkan/gpu_vram.cpp
                                     gs/vulkan/vulkan_context.cpp
                                     ${shader_headers})
    target_include_directories(ps2_gs_vulkan PUBLIC ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(ps2_gs_vulkan PUBLIC ps2_gs Vulkan::Vulkan PRIVATE ps2_warnings)
    target_compile_definitions(ps2_gs_vulkan PUBLIC PS2_HAS_VULKAN=1)
    # Vulkan's structures are filled with designated initializers, leaving the rest zero on purpose.
    target_compile_options(ps2_gs_vulkan PRIVATE -Wno-missing-field-initializers)
endif()

add_library(ps2_machine STATIC machine/elf.cpp machine/machine.cpp machine/overlap.cpp
                                machine/ps2.cpp)
target_link_libraries(ps2_machine PUBLIC ps2_bus ps2_ee ps2_gs ps2_iop ps2_ipu ps2_sim ps2_vif PRIVATE ps2_warnings)

# The emulator as a target of ps2mcp's (docs/ps2mcp-target.md): its protocol, answered against a
# machine. The socket is the program's (app/target_link.cpp).
add_library(ps2_target STATIC target/frames.cpp target/sequence.cpp target/target.cpp)
target_link_libraries(ps2_target PUBLIC ps2_machine PRIVATE ps2_warnings)

find_package(SDL3 CONFIG REQUIRED)

add_library(ps2_host STATIC host/audio.cpp host/window.cpp)
target_link_libraries(ps2_host PUBLIC ps2_gs PRIVATE SDL3::SDL3 ps2_warnings)

add_library(ps2_app STATIC app/gs_record.cpp app/input_script.cpp app/options.cpp app/output.cpp
                           app/stats.cpp app/watch.cpp)
target_link_libraries(ps2_app PUBLIC ps2_machine PRIVATE ps2_warnings)

add_executable(ps2emu app/main.cpp app/run.cpp app/target_link.cpp)
target_link_libraries(ps2emu PRIVATE ps2_app ps2_host ps2_machine ps2_target ps2_warnings)
if(TARGET ps2_gs_vulkan)
    target_link_libraries(ps2emu PRIVATE ps2_gs_vulkan)
endif()

# Runs GS probe commands through the emulator's GS, to compare with a real PS2's.
add_executable(gs-replay app/gs_replay.cpp)
target_link_libraries(gs-replay PRIVATE ps2_gs ps2_warnings)
if(TARGET ps2_gs_vulkan)
    target_link_libraries(gs-replay PRIVATE ps2_gs_vulkan)
endif()
add_executable(vu-replay app/vu_replay.cpp)
target_link_libraries(vu-replay PRIVATE ps2_machine ps2_vu ps2_sim ps2_warnings)
