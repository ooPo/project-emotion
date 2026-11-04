#include "machine/ps2.h"

#include "ee/ee_interpreter.h"

#include <algorithm>
#include <cassert>
#include <memory>

Ps2 make_ps2(std::span<const u8> bios, Ps2Layout layout) {
    assert(bios.size() <= ps2_rom_size);

    MachineBuilder m;

    // The EE's side: domain 0.
    auto& bus = m.add<Bus>();
    auto& ram = m.add<Memory>(ps2_ram_size);
    auto& rom = m.add<Memory>(ps2_rom_size);
    auto& vector_units = m.add<VectorUnits>();
    auto& ee = m.add<Ee>(std::make_unique<EeInterpreter>(bus, &vector_units));
    auto& intc = m.add<EeIntc>();
    auto& timers = m.add<EeTimers>();
    auto& boot_status = m.add<EeBootStatusRegisters>();
    auto& dmac = m.add<EeDmac>(bus, std::span<u8>{ee.state().scratchpad});
    // VU1, VIF1 and the GIF make up the graphics side, and the GS follows them; each can run in
    // a domain of its own. Devices go in the same order either way, so that one domain runs
    // exactly as before.
    const bool graphics_thread = layout == Ps2Layout::Threads;
    const auto graphics_side = [&] {
        if (graphics_thread) {
            m.use_domain(2);
        }
    };
    const auto gs_side = [&] {
        if (graphics_thread) {
            m.use_domain(3);
        }
    };
    const auto ee_side = [&] { m.use_domain(0); };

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
    auto& vu1_code_port =
        m.add<MemoryPort>(vector_units.vu1().code(), VectorUnits::vu1_code_address);
    auto& vu1_data_port =
        m.add<MemoryPort>(vector_units.vu1().data(), VectorUnits::vu1_data_address);
    ee_side();

    // The EE reaches the graphics side's registers directly, or by waiting until that side
    // stands at the EE's time. The status registers that software polls may answer from a read
    // a moment old.
    constexpr u32 gif_stat = Gif::register_address + 0x20;
    constexpr u32 gs_csr = Gs::base_address + 0x1000;
    auto& gif_on_ee = m.reach(&ee, gif, {{gif_stat, 4}});
    auto& gs_on_ee = m.reach(&ee, gs, {{gs_csr, 4}, {gs_csr, 8}});
    auto& vif1_on_ee = m.reach(&ee, vif1, {{Vif::register_address(1), 4}});
    auto& vif_gif_registers = m.add<VifGifRegisters>(gif_on_ee, vif0, vif1_on_ee);

    // VU1's registers and state, as the EE reads them through VU0, the same way. What the EE
    // changes there reaches VU1 as messages.
    if (graphics_thread) {
        vector_units.share_vu1({
            .synchronize = m.synchronizer(&vector_units, &vu1_core),
            .write_window = m.link(&vector_units, &vu1_core,
                                   [&vector_units](u32 quadword, u32 lane, u32 value) {
                                       vector_units.write_vu1_window(quadword, lane, value);
                                   }),
            .start = m.link(&vector_units, &vu1_core,
                            [&vu1_core](u32 address) { vu1_core.start(address); }),
            .reset =
                m.link(&vector_units, &vu1_core, [&vector_units] { vector_units.vu1().reset(); }),
        });
    }

    // The IOP's side, which can run in a domain of its own.
    const bool iop_thread = layout != Ps2Layout::OneDomain;
    if (iop_thread) {
        m.use_domain(1);
    }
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
    auto& system_registers = m.add<EeSystemRegisters>(intc, m.reach(&ee, sif_ee_port,
                                                                    {{Sif::ee_base + 0x00, 4},
                                                                     {Sif::ee_base + 0x10, 4},
                                                                     {Sif::ee_base + 0x20, 4},
                                                                     {Sif::ee_base + 0x30, 4},
                                                                     {Sif::ee_base + 0x40, 4}}));

    m.connect(dmac.gif_output, gif.paths[Gif::path3], "gif.path3", Gif::fifo_capacity);
    m.share_input(gif.fifo_output, gif.paths[Gif::path3]);
    m.connect(dmac.vif0_output, vif0.input, "vif0", Vif::fifo_capacity(0));
    m.connect(dmac.vif1_output, vif1.input, "vif1", Vif::fifo_capacity(1));
    m.share_input(vif0.fifo_output, vif0.input);
    m.share_input(vif1.fifo_output, vif1.input);
    m.connect(vu1_core.gif_output, gif.paths[Gif::path1], "gif.path1", Gif::fifo_capacity);
    m.connect(vif1.gif_output, gif.paths[Gif::path2], "gif.path2", Gif::fifo_capacity);
    m.connect(dmac.ipu_output, ipu.input, "ipu.in", Ipu::fifo_capacity);
    m.share_input(ipu.fifo_output, ipu.input);
    m.connect(ipu.output, dmac.ipu_input, "ipu.out", Ipu::fifo_capacity);
    m.connect(dmac.sif1_output, iop_dmac.sif1_input, "sif1", Sif::fifo_capacity);
    m.connect(iop_dmac.sif0_output, dmac.sif0_input, "sif0", Sif::fifo_capacity);
    // A VIF1 download reads the GS directly, or through a channel from another domain.
    if (graphics_thread) {
        m.connect(gs.download_output, dmac.vif1_download_input, "gs.download",
                  Vif::fifo_capacity(1));
    }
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
    if (graphics_thread) {
        bus.map_device(VectorUnits::vu1_code_address,
                       static_cast<u32>(vector_units.vu1().code().size()),
                       m.reach(&ee, vu1_code_port));
        bus.map_device(VectorUnits::vu1_data_address,
                       static_cast<u32>(vector_units.vu1().data().size()),
                       m.reach(&ee, vu1_data_port));
    }
    // The EE can reach IOP RAM directly, which in another domain means waiting for the IOP.
    if (iop_thread) {
        bus.map_device(ps2_iop_ram_on_ee, static_cast<u32>(ps2_iop_ram_size),
                       m.reach(&ee, iop_ram_port));
    } else {
        bus.map_memory(ps2_iop_ram_on_ee, iop_ram, Bus::Access::ReadWrite);
    }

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
    bus.map_device(Gs::base_address, Gs::mapped_size, gs_on_ee);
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
    vector_units.busy = [&vu0_core, &vu1_core](u32 unit) {
        return (unit == 0 ? vu0_core : vu1_core).running();
    };
    vu0_core.on_idle = [&vif0] { vif0.wake(); };
    vu1_core.on_idle = [&vif1] { vif1.wake(); };
    vif0.on_interrupt = [&intc] { intc.raise(EeIntc::vif0); };
    vif1.on_interrupt = m.link(&vif1, &intc, [&intc] { intc.raise(EeIntc::vif1); });
    vif1.on_path3_mask = [&gif](bool masked) { gif.set_vif_path3_mask(masked); };
    timers.on_interrupt = [&intc](u32 timer) { intc.raise(EeIntc::timer0 + timer); };
    intc.on_int0 = [&ee](bool asserted) { ee.set_interrupt_line(cop0::cause_ip2, asserted); };
    dmac.on_int1 = [&ee](bool asserted) { ee.set_interrupt_line(cop0::cause_ip3, asserted); };
    dmac.on_condition = [&ee](bool condition) { ee.set_cp0_condition(condition); };
    // The GIF's writes reach the GS as messages from another domain, each an address and a
    // doubleword in halves. The EE reading downloads through the GIF's FIFO waits for the GS.
    const auto write_gs = m.link(&gif, &gs, [&gs](u8 address, u32 low, u32 high) {
        gs.write_register(address, (u64{high} << 32) | low);
    });
    gif.on_gs_write = [write_gs](u8 address, u64 value) {
        write_gs(address, static_cast<u32>(value), static_cast<u32>(value >> 32));
    };
    gif.on_gs_read = [&gs, synchronize = m.synchronizer(&ee, &gs)] {
        u64 value = 0;
        synchronize([&] { value = gs.read_hwreg(); });
        return value;
    };
    if (!graphics_thread) {
        dmac.gs_read = [&gs] { return gs.read_hwreg(); };
    }
    ipu.on_interrupt = [&intc] { intc.raise(EeIntc::ipu); };
    gs.on_interrupt = m.link(&gs, &intc, [&intc] { intc.raise(EeIntc::gs); });
    // The blanks reach the EE and IOP, as messages from another domain.
    auto iop_hblank = m.link(&gs, &iop_timers, [&iop_timers] { iop_timers.hblank(); });
    auto iop_vblank = m.link(&gs, &iop_intc, [&iop_intc](bool high) {
        iop_intc.raise(high ? IopIntc::vblank_start : IopIntc::vblank_end);
    });
    auto ee_hblank = m.link(
        &gs, &timers, [&timers](bool high) { timers.set_gate(EeTimers::Gate::HBlank, high); });
    auto ee_vblank = m.link(&gs, &intc, [&intc](bool high) {
        intc.raise(high ? EeIntc::vblank_start : EeIntc::vblank_end);
    });
    auto ee_vblank_gate = m.link(
        &gs, &timers, [&timers](bool high) { timers.set_gate(EeTimers::Gate::VBlank, high); });
    gs.on_hblank = [ee_hblank, iop_hblank](bool high) {
        ee_hblank(high);
        if (high) {
            iop_hblank();
        }
    };
    gs.on_vblank = [ee_vblank, iop_vblank, ee_vblank_gate](bool high) {
        ee_vblank(high);
        iop_vblank(high);
        ee_vblank_gate(high);
    };
    dmac.publish_signals();

    Machine machine = m.build();
    Scheduler& iop_scheduler = machine.scheduler(iop_thread ? 1 : 0);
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
    };
}
