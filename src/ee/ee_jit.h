#pragma once

#include "bus/bus.h"
#include "ee/ee_engine.h"
#include "ee/ee_interpreter.h"
#include "vu/vector_unit.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

// Compiles EE code to x86-64, a block at a time. The integer instructions that most code is made
// of, and branches, become native code. The rest, such as loads, stores and the coprocessors, go
// to the interpreter one at a time. Guest time and state stay exactly as the interpreter would
// leave them, so the two engines give the same frames, and the interpreter can stand in wherever
// a block can't run.
class EeJit final : public EeEngine {
public:
    explicit EeJit(Bus& bus, VectorUnits* vector_units = nullptr);
    ~EeJit() override;

    EeJit(const EeJit&) = delete;
    EeJit& operator=(const EeJit&) = delete;

    u64 run(EeState& state, u64 max_cycles) override;
    u64 take_elapsed_cycles() override { return interpreter_.take_elapsed_cycles(); }
    void set_remaining_cycles(u64 cycles) override { interpreter_.set_remaining_cycles(cycles); }
    void set_breakpoint(u32 address, Breakpoint action) override {
        interpreter_.set_breakpoint(address, std::move(action));
    }
    void forget_code() override;

    // Runs one instruction through the interpreter, for a block. Returns whether the block may
    // carry on.
    bool run_in_interpreter(EeState& state, u64 raw_and_op, u32 address, u32 pending,
                            u32 left_and_delay);

private:
    struct Block {
        u32 virtual_start;
        u32 physical_start;
        u32 length; // Instructions, at most, including a final delay slot
        const u8* code;
    };

    // What's known about a page of guest memory that holds compiled code.
    struct CodePage {
        std::bitset<1024> words;         // Each word that some block was compiled from
        std::vector<u32> virtual_starts; // The blocks compiled from it
    };

    struct Recent {
        u32 pc = no_pc;
        const Block* block = nullptr;
    };

    static constexpr u32 no_pc = 1; // No instruction is at an odd address
    static constexpr std::size_t recent_blocks = 4096;
    static constexpr u32 longest_block = 64;

    const Block* find_block(EeState& state);
    const Block* compile(u32 virtual_start, u32 physical_start);
    void write_trampoline();
    void register_unwind_info();
    void watched_write(u32 address, unsigned bytes);
    void forget_page(u32 page);
    void forget_recent();
    bool compare_due(const EeState& state, u32 length) const;

    Bus& bus_;
    EeInterpreter interpreter_;

    std::span<u8> code_;
    std::size_t code_used_ = 0;
    std::size_t blocks_start_ = 0;
    u64 (*enter_)(EeState*, EeJit*, const u8*) = nullptr;
    const u8* exit_ = nullptr;
    std::vector<u8> unwind_info_;

    std::unordered_map<u32, std::unique_ptr<Block>> blocks_;
    std::unordered_map<u32, CodePage> code_pages_;
    std::array<Recent, recent_blocks> recent_;
    u64 forgotten_ = 0; // Counts pages forgotten, so a block can tell its own page went
};
