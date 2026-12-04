#include "machine/ps2.h"

#include "machine/overlap.h"

#include "ee/ee_interpreter.h"
#include "ee/ee_jit.h"
#include "vu/vu_arithmetic.h"

#include <algorithm>
#include <cassert>
#include <charconv>
#include <memory>

namespace {

// How long the GIF's writes take to reach the GS: 16 EE cycles. A program that sends the GS a
// LABEL or a SIGNAL and reads SIGLBLID or CSR as soon as its transfer ends finds it there on a
// PS2 (ps2autotests' gs/label and gs/signal), and here only with 32 cycles or fewer; at 64, as
// this was, the read came first. The scenes run as fast with 16.
constexpr Tick gif_to_gs_latency = 16 * ticks_per_ee_cycle;

} // namespace

Ps2 make_ps2(std::span<const u8> bios, Tick lookahead, Ps2Layout layout) {
    assert(bios.size() <= ps2_rom_size);

    const bool reference = layout == Ps2Layout::Reference;
    MachineBuilder m{Scheduler::default_slice, reference ? reference_latency : lookahead};

    // The EE's side: domain 0.
    auto& bus = m.add<Bus>();
    auto& ram = m.add<Memory>(ps2_ram_size);
    auto& rom = m.add<Memory>(ps2_rom_size);
    auto& vector_units = m.add<VectorUnits>();
    auto interpreter = std::make_unique<EeInterpreter>(bus, &vector_units);
    // Poll loops are skipped in the playable emulator, not the reference (docs/layers.md).
    interpreter->skip_poll_loops(layout == Ps2Layout::Domains);
    auto& ee = m.add<Ee>(std::move(interpreter));
    auto& intc = m.add<EeIntc>();
    auto& int0_delay =
        m.add<EeInterruptDelay>(std::string{"ee.int0"}, EeInterruptDelay::int0_delay);
    auto& int1_delay =
        m.add<EeInterruptDelay>(std::string{"ee.int1"}, EeInterruptDelay::int1_delay);
    auto& timers = m.add<EeTimers>();
    auto& boot_status = m.add<EeBootStatusRegisters>();
    auto& dmac = m.add<EeDmac>(bus, std::span<u8>{ee.state().scratchpad});
    // With Ps2Layout::Domains, the machine is four domains, whatever the threads: the EE's, which
    // leads, the IOP's, the graphics side of VU1, VIF1 and the GIF, and the GS. How many threads
    // run them changes only how fast it goes. With Ps2Layout::Reference, the graphics side and the
    // GS are in the EE's.
    const auto use_domain = [&](std::size_t domain) {
        m.use_domain(reference && domain != 1 ? 0 : domain);
    };
    const auto graphics_side = [&] { use_domain(2); };
    const auto gs_side = [&] { use_domain(3); };
    const auto ee_side = [&] { use_domain(0); };

    graphics_side();
    auto& gif = m.add<Gif>();
    gs_side();
    auto& gs = m.add<Gs>();
    ee_side();
    auto& ipu = m.add<Ipu>();
    auto& vu0_core = m.add<VuCore>(vector_units, 0u);
    graphics_side();
    auto& vu1_core = m.add<VuCore>(vector_units, 1u);
    ee_side();
    auto& vif0 = m.add<Vif>(vector_units.vu0(), vu0_core, 0u);
    graphics_side();
    auto& vif1 = m.add<Vif>(vector_units.vu1(), vu1_core, 1u);
    auto& vu1_code_port = m.add<VuCodePort>(vector_units.vu1(), VectorUnits::vu1_code_address);
    auto& vu1_data_port =
        m.add<MemoryPort>(vector_units.vu1().data(), VectorUnits::vu1_data_address);
    ee_side();

    // The EE reaches the graphics side's registers by waiting until that side stands at the EE's
    // time. The status registers that software polls may answer from a read
    // a moment old.
    constexpr u32 gif_stat = Gif::register_address + 0x20;
    constexpr u32 gs_csr = Gs::base_address + 0x1000;
    auto& gif_on_ee = m.reach(&ee, gif, {{gif_stat, 4}});
    auto& gs_on_ee = m.reach(&ee, gs, {{gs_csr, 4}, {gs_csr, 8}});
    // The blanks, worked out on the EE's side from the same registers and time as the GS's own,
    // rather than sent from the GS, which would make them a lookahead late.
    auto& blanks = m.add<GsBlanks>(gs_on_ee);
    auto& vif1_on_ee = m.reach(&ee, vif1, {{Vif::register_address(1), 4}});
    auto& vif_gif_registers = m.add<VifGifRegisters>(gif_on_ee, vif0, vif1_on_ee);

    // VU1's registers and state, as the EE reads them through VU0, the same way. What the EE
    // changes there reaches VU1 as messages.
    vector_units.share_vu1({
        .synchronize = m.synchronizer(&vector_units, &vu1_core),
        .write_window = m.link(&vector_units, &vu1_core,
                               [&vector_units](u32 quadword, u32 lane, u32 value) {
                                   vector_units.write_vu1_window(quadword, lane, value);
                               }),
        .start =
            m.link(&vector_units, &vu1_core, [&vu1_core](u32 address) { vu1_core.start(address); }),
        .reset = m.link(&vector_units, &vu1_core, [&vector_units] { vector_units.vu1().reset(); }),
    });

    // The IOP's side.
    use_domain(1);
    auto& iop_bus = m.add<Bus>();
    auto& iop_ram = m.add<Memory>(ps2_iop_ram_size);
    auto& iop = m.add<Iop>(iop_bus);
    auto& iop_intc = m.add<IopIntc>();
    auto& iop_dmac = m.add<IopDmac>(iop_bus);
    auto& iop_timers = m.add<IopTimers>();
    auto& iop_registers = m.add<IopRegisters>(iop_intc, iop_dmac, iop_timers);
    auto& sio2 = m.add<Sio2>();
    auto& cdvd = m.add<Cdvd>();
    auto& spu2 = m.add<Spu2>();
    auto& sif = m.add<Sif>();
    auto& sif_port = m.add<SifIopPort>(sif);
    auto& sif_ee_port = m.add<SifEePort>(sif);
    auto& iop_ram_port = m.add<MemoryPort>(iop_ram, ps2_iop_ram_on_ee);

    ee_side();
    // The SIF's registers that software polls may answer from a recent read in the playable
    // emulator; the reference waits for the IOP each time.
    IoDevice& sif_on_ee = reference ? m.reach(&ee, sif_ee_port)
                                    : m.reach(&ee, sif_ee_port,
                                              {{Sif::ee_base + 0x00, 4},
                                               {Sif::ee_base + 0x10, 4},
                                               {Sif::ee_base + 0x20, 4},
                                               {Sif::ee_base + 0x30, 4},
                                               {Sif::ee_base + 0x40, 4}});
    auto& system_registers = m.add<EeSystemRegisters>(intc, sif_on_ee);

    // The two channels a list in flight is fed through (machine/overlap.h): VIF1's with room
    // for a frame's list, PATH3's as long as it is.
    MachineBuilder::ChannelFlight path3_flight;
    MachineBuilder::ChannelFlight vif1_flight;
    vif1_flight.stretched = std::size_t{1} << 19;
    m.connect(dmac.gif_output, gif.paths[Gif::path3], "gif.path3", Gif::fifo_capacity,
              &path3_flight);
    m.share_input(gif.fifo_output, gif.paths[Gif::path3]);
    m.connect(dmac.vif0_output, vif0.input, "vif0", Vif::fifo_capacity(0));
    m.connect(dmac.vif1_output, vif1.input, "vif1", Vif::fifo_capacity(1), &vif1_flight);
    m.share_input(vif0.fifo_output, vif0.input);
    m.share_input(vif1.fifo_output, vif1.input);
    m.connect(vu1_core.gif_output, gif.paths[Gif::path1], "gif.path1", Gif::fifo_capacity);
    m.connect(vif1.gif_output, gif.paths[Gif::path2], "gif.path2", Gif::fifo_capacity);
    m.connect(dmac.ipu_output, ipu.input, "ipu.in", Ipu::fifo_capacity);
    m.share_input(ipu.fifo_output, ipu.input);
    m.connect(ipu.output, dmac.ipu_input, "ipu.out", Ipu::fifo_capacity);
    m.connect(dmac.sif1_output, iop_dmac.sif1_input, "sif1", Sif::fifo_capacity);
    m.connect(iop_dmac.sif0_output, dmac.sif0_input, "sif0", Sif::fifo_capacity);
    gif.attach();
    vif0.attach();
    vif1.attach();
    ipu.attach();
    dmac.attach();
    iop_dmac.attach();

    std::ranges::copy(bios, rom.bytes().begin());

    bus.map_memory(0, ram, Bus::Access::ReadWrite);
    bus.map_memory(ps2_rom_base, rom, Bus::Access::ReadOnly);
    vector_units.map(bus);
    bus.map_device(VectorUnits::vu1_code_address,
                   static_cast<u32>(vector_units.vu1().code().size()), m.reach(&ee, vu1_code_port));
    bus.map_device(VectorUnits::vu1_data_address,
                   static_cast<u32>(vector_units.vu1().data().size()), m.reach(&ee, vu1_data_port));
    // The EE can reach IOP RAM, by waiting for the IOP.
    bus.map_device(ps2_iop_ram_on_ee, static_cast<u32>(ps2_iop_ram_size),
                   m.reach(&ee, iop_ram_port));

    iop_bus.map_memory(0, iop_ram, Bus::Access::ReadWrite);
    iop_bus.map_memory(ps2_rom_base, rom, Bus::Access::ReadOnly);
    iop_bus.map_device(Sif::iop_base, Bus::page_size, sif_port);
    iop_bus.map_device(IopRegisters::base_address, IopRegisters::mapped_size, iop_registers);
    iop_bus.map_device(Sio2::base_address, Sio2::mapped_size, sio2);
    iop_bus.map_device(Cdvd::base_address, Cdvd::mapped_size, cdvd);
    iop_bus.map_device(Spu2::base_address, Spu2::mapped_size, spu2);
    iop_bus.before_device_access = [&iop] { iop.catch_up(); };
    iop_bus.after_device_access = [&iop] { iop.update_budget(); };
    bus.map_device(EeTimers::base_address, EeTimers::mapped_size, timers);
    // OSDSYS reads the disc type straight from the EE, without going through the IOP.
    bus.map_device(Cdvd::base_address, Cdvd::mapped_size, m.reach(&ee, cdvd));
    bus.map_device(EeBootStatusRegisters::base_address, EeBootStatusRegisters::mapped_size,
                   boot_status);
    bus.map_device(Ipu::register_address, Bus::page_size, ipu);
    bus.map_device(Ipu::fifo_address, Bus::page_size, ipu);
    bus.map_device(Gif::register_address, Bus::page_size, vif_gif_registers);
    bus.map_device(Vif::fifo_address(0), Bus::page_size, vif0);
    bus.map_device(Vif::fifo_address(1), Bus::page_size, vif1_on_ee);
    bus.map_device(Gif::fifo_address, Bus::page_size, gif_on_ee);
    bus.map_device(EeDmac::base_address, EeDmac::mapped_size, dmac);
    bus.map_device(Gs::base_address, Gs::mapped_size, blanks);
    bus.map_device(EeSystemRegisters::base_address, EeSystemRegisters::mapped_size,
                   system_registers);

    bus.before_device_access = [&ee] { ee.catch_up(); };
    bus.after_device_access = [&ee] { ee.update_budget(); };
    iop_intc.on_interrupt = [&iop](bool asserted) { iop.set_interrupt_line(asserted); };
    iop_dmac.on_interrupt = [&iop_intc] { iop_intc.raise(IopIntc::dma); };
    iop_timers.on_interrupt = [&iop_intc](u32 timer) {
        iop_intc.raise(timer < 3 ? IopIntc::timer0 + timer : IopIntc::timer3 + timer - 3);
    };
    cdvd.on_interrupt = [&iop_intc] { iop_intc.raise(IopIntc::cdvd); };
    cdvd.on_data_ready = [&iop_dmac] { iop_dmac.wake(IopDmac::channel_cdvd); };
    iop_dmac.cdvd_read = [&cdvd] { return cdvd.read_data(); };
    iop_dmac.cdvd_data_ready = [&cdvd] { return cdvd.data_ready(); };
    iop_dmac.sio2_write = [&sio2](u8 value) { sio2.write_data(value); };
    iop_dmac.sio2_read = [&sio2] { return sio2.read_data(); };
    iop_dmac.sio2_input_block = [&sio2](u32 bytes) { sio2.set_input_block(bytes); };
    iop_dmac.sio2_output_block = [&sio2](u32 bytes) { sio2.pad_next_reply(bytes); };
    iop_dmac.sio2_replies_ready = [&sio2] { return sio2.replies_ready(); };
    iop_dmac.spu2_auto_dma = [&spu2](u32 core) { return spu2.auto_dma(core); };
    iop_dmac.spu2_ready = [&spu2](u32 core) { return spu2.dma_ready(core); };
    iop_dmac.spu2_write = [&spu2](u32 core, u16 value) { spu2.dma_write(core, value); };
    iop_dmac.spu2_read = [&spu2](u32 core) { return spu2.dma_read(core); };
    iop_dmac.spu2_finished = [&spu2](u32 core) { spu2.dma_finished(core); };
    spu2.on_dma_request = [&iop_dmac](u32 core) {
        iop_dmac.wake(core == 0 ? IopDmac::channel_spu2_core0 : IopDmac::channel_spu2_core1);
    };
    spu2.on_interrupt = [&iop_intc] { iop_intc.raise(IopIntc::spu2); };
    sio2.on_replies_ready = [&iop_dmac] { iop_dmac.wake(IopDmac::channel_sio2_out); };
    sio2.on_interrupt = [&iop_intc] { iop_intc.raise(IopIntc::sio2); };
    vector_units.on_start = [&vu0_core, &vu1_core](u32 unit, u32 address) {
        (unit == 0 ? vu0_core : vu1_core).start(address);
    };
    vector_units.finish_vu0 = [&vu0_core] { vu0_core.finish(); };
    vector_units.busy = [&vu0_core, &vu1_core](u32 unit) {
        return (unit == 0 ? vu0_core : vu1_core).running();
    };
    vector_units.vif0_working = [&vif0] { return vif0.working(); };
    vector_units.catch_up = [&ee] { ee.catch_up(); };
    vu0_core.on_idle = [&vif0] { vif0.wake(); };
    vu1_core.on_idle = [&vif1] { vif1.wake(); };
    vif0.on_interrupt = [&intc] { intc.raise(EeIntc::vif0); };
    vif1.on_interrupt = m.link(&vif1, &intc, [&intc] { intc.raise(EeIntc::vif1); });
    vif1.on_path3_mask = [&gif](bool masked) { gif.set_vif_path3_mask(masked); };
    timers.on_interrupt = [&intc](u32 timer) { intc.raise(EeIntc::timer0 + timer); };
    // INT0 and INT1 reach the core a little after they're raised, as on a PS2; see
    // EeInterruptDelay.
    int0_delay.on_line = [&ee](bool asserted) { ee.set_interrupt_line(cop0::cause_ip2, asserted); };
    intc.on_int0 = [&int0_delay](bool asserted) { int0_delay.set(asserted); };
    int1_delay.on_line = [&ee](bool asserted) { ee.set_interrupt_line(cop0::cause_ip3, asserted); };
    dmac.on_int1 = [&int1_delay](bool asserted) { int1_delay.set(asserted); };
    dmac.on_condition = [&ee](bool condition) { ee.set_cp0_condition(condition); };
    // The GIF's writes reach the GS as messages from another domain, each an address and a
    // doubleword in halves. The GS never speaks to the GIF, so they can arrive almost at once,
    // keeping the GS close behind. The EE reading downloads through the GIF's FIFO waits for the
    // GS.
    m.set_latency(&gif, &gs, gif_to_gs_latency);
    const auto write_gs = m.link(&gif, &gs, [&gs](u8 address, u32 low, u32 high) {
        gs.write_register(address, (u64{high} << 32) | low);
    });
    gif.on_gs_write = [write_gs](u8 address, u64 value) {
        write_gs(address, static_cast<u32>(value), static_cast<u32>(value >> 32));
    };
    // Between domains, a call's writes go together, as the same messages at less cost.
    gif.on_gs_writes = m.link_many(&gif, &gs, [&gs](const Clock::Arguments& write) {
        gs.write_register(static_cast<u8>(write[0]), (u64{write[2]} << 32) | write[1]);
    });
    // And an IMAGE packet's quadwords go as themselves, half as many items as their writes.
    if (auto post = m.link_many(&gif, &gs, [&gs](const Clock::Arguments& quadword) {
            gs.write_register(Gs::reg_hwreg, (u64{quadword[1]} << 32) | quadword[0]);
            gs.write_register(Gs::reg_hwreg, (u64{quadword[3]} << 32) | quadword[2]);
        })) {
        static_assert(sizeof(Clock::Arguments) == sizeof(u128));
        gif.on_gs_image = [post](std::span<const u128> quadwords) {
            post(std::span<const Clock::Arguments>{
                reinterpret_cast<const Clock::Arguments*>(quadwords.data()), quadwords.size()});
        };
    }
    // Downloads come out of the GS by reading it, from the EE through the GIF's FIFO, or from
    // VIF1's channel, each waiting for the GS to stand at its time.
    const auto read_gs = [&gs, synchronize = m.synchronizer(&ee, &gs)] {
        u64 value = 0;
        synchronize([&] { value = gs.read_hwreg(); });
        return value;
    };
    gif.on_gs_read = read_gs;
    dmac.gs_read = read_gs;
    ipu.on_interrupt = [&intc] { intc.raise(EeIntc::ipu); };
    // The GS's own interrupt: SIGNAL, FINISH and the like from the GS, and HSINT and VSINT, which
    // follow the beam, from the blanks on the EE's side.
    gs.on_interrupt = m.link(&gs, &intc, [&intc] { intc.raise(EeIntc::gs); });
    gs.leave_beam_interrupts();
    gs.on_quiet = m.quieter(&gs);
    if (!reference) {
        gif.interrupting_write = &gs.interrupt_causes.last_write;
        gs.on_quiet_but_for_writes = m.quieter_but_for(&gs, &gif, gs.interrupt_causes.last_write,
                                                       gs.interrupt_causes.settled_after);
    }
    gs.tell_quiet();
    blanks.on_interrupt = [&intc] { intc.raise(EeIntc::gs); };
    // The realtime machine's overlap, there for it to take (RealtimeLicences::overlap).
    Overlap* overlap = nullptr;
    if (MachineBuilder::RuleQuiet quiet = m.quieter_by_rule(&vif1); quiet.set && vif1_flight.fly) {
        overlap = &m.add<Overlap>(Overlap::Machine{
                                      .with_graphics = m.synchronizer(&dmac, &vif1),
                                      .with_gs = m.synchronizer(&dmac, &gs),
                                      .fly_channels =
                                          [vif1_flight, path3_flight](bool flying) {
                                              vif1_flight.fly(flying);
                                              path3_flight.fly(flying);
                                          },
                                      .channels_told =
                                          [vif1_flight, path3_flight] {
                                              return vif1_flight.told() + path3_flight.told();
                                          },
                                      .quiet_graphics = quiet.set,
                                      .graphics_sent = quiet.sent,
                                      .graphics_late = quiet.late,
                                  },
                                  vif1, gs, blanks);
        const auto post = m.link(&blanks, &gs, [&gs](u32 address, u32 low, u32 high) {
            u128 value{};
            value.dwords[0] = (u64{high} << 32) | low;
            gs.write(address, 8, value);
        });
        blanks.post_write = [post](u32 address, u64 value) {
            post(address, static_cast<u32>(value), static_cast<u32>(value >> 32));
        };
        blanks.on_land = [overlap] { overlap->land(); };
    }
    // The blanks reach the EE at once, and the IOP as messages from the leading domain, which
    // arrive at the time they were sent.
    auto iop_hblank = m.link(&blanks, &iop_timers, [&iop_timers] { iop_timers.hblank(); });
    auto iop_vblank = m.link(&blanks, &iop_intc, [&iop_intc](bool high) {
        iop_intc.raise(high ? IopIntc::vblank_start : IopIntc::vblank_end);
    });
    blanks.on_hblank = [&timers, iop_hblank](bool high) {
        timers.set_gate(EeTimers::Gate::HBlank, high);
        if (high) {
            iop_hblank();
        }
    };
    blanks.on_vblank = [&intc, &timers, iop_vblank](bool high) {
        intc.raise(high ? EeIntc::vblank_start : EeIntc::vblank_end);
        iop_vblank(high);
        timers.set_gate(EeTimers::Gate::VBlank, high);
    };
    dmac.publish_signals();

    // A compiled block of the EE's costs what its instructions do together, so cutting one where
    // a run happens to stop would change the cycles; the EE finishes it instead (EeJit::run()).
    if (!reference) {
        m.let_leader_pass(256 * ticks_per_ee_cycle);
    }

    Machine machine = m.build();
    Scheduler& iop_scheduler = machine.scheduler(machine.domains() > 1 ? 1 : 0);
    return Ps2{
        .machine = std::move(machine),
        .bus = bus,
        .ram = ram,
        .ee = ee,
        .intc = intc,
        .timers = timers,
        .dmac = dmac,
        .gif = gif,
        .gs = gs,
        .vector_units = vector_units,
        .vu0_core = vu0_core,
        .vu1_core = vu1_core,
        .vif0 = vif0,
        .vif1 = vif1,
        .iop_scheduler = iop_scheduler,
        .iop_bus = iop_bus,
        .iop = iop,
        .iop_intc = iop_intc,
        .iop_dmac = iop_dmac,
        .iop_timers = iop_timers,
        .sio2 = sio2,
        .cdvd = cdvd,
        .spu2 = spu2,
        .ipu = ipu,
        .overlap = overlap,
    };
}

Ps2 make_reference(std::span<const u8> bios) {
    use_exact_vu_floats(true);
    use_fast_outer_products(false);
    use_lazy_vu_flags(false);
    Ps2 ps2 = make_ps2(bios, reference_latency, Ps2Layout::Reference);
    auto engine = std::make_unique<EeInterpreter>(ps2.bus, &ps2.vector_units);
    engine->use_timing(true);
    ps2.ee.set_engine(std::move(engine));
    ps2.machine.set_threads(0);
    return ps2;
}

Ps2 make_playable(std::span<const u8> bios, const PlayableSettings& settings) {
    assert(!settings.unit_costs || settings.jit_ee);
    use_exact_vu_floats(settings.exact_floats);
    use_fast_outer_products(false); // The realtime machine's to take
    use_lazy_vu_flags(false);
    Ps2 ps2 = make_ps2(bios, settings.lookahead, Ps2Layout::Domains);
    if (settings.jit_ee) {
        auto engine = std::make_unique<EeJit>(ps2.bus, &ps2.vector_units);
        engine->use_unit_costs(settings.unit_costs);
        ps2.ee.set_engine(std::move(engine));
    }
    ps2.vu0_core.use_jit(settings.jit_vu0);
    ps2.vu1_core.use_jit(settings.jit_vu1);
    ps2.machine.set_threads(settings.threaded ? ps2.machine.domains() - 1 : 0);
    ps2.machine.cut_steps(settings.cut_steps);
    const Granularity& g = settings.granularity;
    ps2.vif1.set_granularity(g.vif1_words, g.vu1_catch_up_each_word);
    ps2.vu1_core.set_granularity(g.vu1_burst_cycles, g.path1_quadwords);
    ps2.gif.set_granularity(g.gif_quadwords);
    ps2.dmac.set_granularity(g.dmac_quadwords);
    return ps2;
}

std::optional<RealtimeLicences> licences_named(std::string_view list) {
    if (list == "all") {
        return RealtimeLicences{};
    }
    const RealtimeLicences all;
    RealtimeLicences taken{.lookahead = MachineBuilder::default_window,
                           .path1_direct = false,
                           .vif1_bulk_unpack = false,
                           .vif1_span_cycles = 0,
                           .call_polls = false,
                           .spinning_threads = false,
                           .fast_outer_products = false,
                           .lazy_vu_flags = false,
                           .overlap = false,
                           .granularity = PlayableSettings{}.granularity};
    if (list == "none") {
        return taken;
    }
    while (!list.empty()) {
        const std::size_t comma = list.find(',');
        const std::string_view name = list.substr(0, comma);
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
        if (name == "lookahead") {
            taken.lookahead = all.lookahead;
        } else if (name == "path1") {
            taken.path1_direct = true;
        } else if (name == "unpack") {
            taken.vif1_bulk_unpack = true;
        } else if (name == "steps") {
            taken.granularity = all.granularity;
        } else if (name == "polls") {
            taken.call_polls = true;
        } else if (name == "idle") {
            taken.spinning_threads = true;
        } else if (name == "outer") {
            taken.fast_outer_products = true;
        } else if (name == "flags") {
            taken.lazy_vu_flags = true;
        } else if (name == "overlap") {
            taken.overlap = true;
        } else if (name == "span") {
            taken.vif1_span_cycles = RealtimeLicences::span_cycles;
        } else if (name.starts_with("span=")) {
            u32 cycles = 0;
            const std::string_view digits = name.substr(5);
            const auto [end, error] =
                std::from_chars(digits.data(), digits.data() + digits.size(), cycles);
            if (error != std::errc{} || end != digits.data() + digits.size() || cycles == 0) {
                return std::nullopt;
            }
            taken.vif1_span_cycles = cycles;
        } else {
            return std::nullopt;
        }
    }
    return taken;
}

Ps2 make_realtime(std::span<const u8> bios, const RealtimeSettings& settings) {
    PlayableSettings playable = settings.playable;
    if (playable.lookahead == MachineBuilder::default_window) {
        playable.lookahead = settings.licences.lookahead;
    }
    playable.granularity = settings.licences.granularity;
    Ps2 ps2 = make_playable(bios, playable);
    ps2.vif1.unpack_in_bulk(settings.licences.vif1_bulk_unpack);
    ps2.vif1.set_span(settings.licences.vif1_span_cycles);
    use_fast_outer_products(settings.licences.fast_outer_products);
    use_lazy_vu_flags(settings.licences.lazy_vu_flags);
    ps2.ee.next_engine().follow_call_polls(settings.licences.call_polls);
    ps2.ee.next_engine().skip_spinning_threads(settings.licences.spinning_threads);
    if (settings.licences.overlap && ps2.overlap != nullptr) {
        ps2.dmac.set_list_flight(ps2.overlap);
    }
    if (settings.licences.vif1_span_cycles != 0) {
        Gif& gif = ps2.gif;
        ps2.vif1.direct_to_gif = [&gif](const u128& quadword) {
            return gif.take_directly(Gif::path2, quadword);
        };
        ps2.vif1.direct_sent = [&gif] { gif.send_writes(); };
        ps2.vif1.direct_can_run_to_gif = [&gif] { return gif.can_take_directly(Gif::path2); };
        ps2.vif1.direct_run_to_gif = [&gif](std::span<const u128> quadwords) {
            gif.take_run_directly(Gif::path2, quadwords);
        };
    }
    if (settings.licences.path1_direct) {
        Gif& gif = ps2.gif;
        ps2.vu1_core.kick_directly = [&gif](const u128& quadword) {
            return gif.take_directly(Gif::path1, quadword);
        };
        ps2.vu1_core.kicked_directly = [&gif] { gif.send_writes(); };
    }
    return ps2;
}
