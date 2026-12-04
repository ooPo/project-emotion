#include "gs/gs.h"

#include "gs/coverage.h"
#include "gs/gs_usage.h"

#include "common/bits.h"
#include "gs/software_renderer.h"

#include <algorithm>
#include <array>

namespace {

constexpr u32 csr_address = 0x12001000;
constexpr u32 imr_address = 0x12001010;
constexpr u32 busdir_address = 0x12001040;
constexpr u32 siglblid_address = 0x12001080;
constexpr u32 privileged_stride = 0x10;

constexpr u64 csr_signal = 1u << 0;
constexpr u64 csr_finish = 1u << 1;
constexpr u64 csr_hsync = 1u << 2;
constexpr u64 csr_vsync = 1u << 3;
constexpr u64 csr_flags = 0x1F;
constexpr u64 csr_reset = 1u << 9;
constexpr u64 csr_field = 1u << 13;
constexpr u64 csr_fifo_empty = 1u << 14;

// These identify the chip. They come from PCSX2 by memory, and need confirming on hardware.
constexpr u64 csr_revision = 0x1B;
constexpr u64 csr_id = 0x55;

constexpr unsigned imr_shift = 8; // IMR's mask bits sit eight above the CSR flags

constexpr u32 transfer_host_to_local = 0;
constexpr u32 transfer_local_to_host = 1;
constexpr u32 transfer_local_to_local = 2;

constexpr u32 coordinate_range = 2048;
constexpr u64 bytes_per_block = 256;

// Bits of VRAM a texel occupies. Formats that share a word still take the whole word.
constexpr u64 stored_bits_per_pixel(Psm psm) {
    switch (psm) {
    case Psm::Ct16:
    case Psm::Ct16s:
    case Psm::Z16:
    case Psm::Z16s: return 16;
    case Psm::T8: return 8;
    case Psm::T4: return 4;
    default: return 32;
    }
}

} // namespace

Gs::Gs(Scheduler& scheduler)
    : scheduler_{scheduler}, video_{scheduler, "gs", privileged_},
      finish_event_{
          scheduler.register_event("gs.finish", [this](u32) { raise_status(csr_finish); })},
      renderer_{std::make_unique<SoftwareRenderer>()},
      drawing_{std::make_unique<GsDrawThread>(*renderer_, vram_, GsDrawThread::default_bands())} {
    registers_[reg_prmodecont] = 1;
    video_.on_line = [this](const GsBeam& beam) { begin_line(beam); };
    video_.on_vblank = [this](bool high) {
        if (high) {
            raise_status(csr_vsync);
            if (counting_pictures_) {
                // After the lines before it, which may still be being composed.
                const auto count = [this](const Vram&) {
                    const u64 picture = hash_frame(scanout_);
                    ++pictures_.fields;
                    pictures_.new_pictures += picture != last_picture_ ? 1 : 0;
                    last_picture_ = picture;
                };
                if (composing_) {
                    drawing_->submit(count, {});
                } else {
                    count(vram_);
                }
            }
        }
    };
}

void Gs::raise_status(u32 flag) {
    if (flag == csr_finish) {
        ++finishes_;
        last_finish_ = scheduler_.now();
        if (finish_kept_) {
            ++finishes_kept_;
            return;
        }
        if (finishes_to_swallow_ > 0) {
            --finishes_to_swallow_;
            return;
        }
    }
    csr_ |= flag;
    update_interrupt();
}

void Gs::keep_finish(bool kept) {
    finish_kept_ = kept;
    finishes_kept_ = 0;
    tell_quiet();
}

void Gs::set_finish() {
    csr_ |= csr_finish;
    interrupt_line_ = (csr_ & unmasked_sources()) != 0; // Raised already, by rule
}

void Gs::raise_finish() {
    csr_ |= csr_finish;
    update_interrupt();
}

u64 Gs::interrupt_sources() const {
    const u64 sources = beam_interrupts_ ? csr_flags : csr_flags & ~(csr_hsync | csr_vsync);
    return sources & ~(imr_ >> imr_shift);
}

u64 Gs::status_flags() const {
    return csr_ & csr_flags;
}

// The line follows whichever flags are set and unmasked, so unmasking a flag that went up long ago
// interrupts straight away. gsKit installs its h-sync handler that way, and waits on it forever.
void Gs::update_interrupt() {
    const bool asserted = (csr_ & unmasked_sources()) != 0;
    const bool rising = asserted && !interrupt_line_;

    interrupt_line_ = asserted;

    if (rising && on_interrupt) {
        on_interrupt();
    }
}

Gs::~Gs() {
    drawing_.reset();
}

// The CSR flags that raise on_interrupt.
u64 Gs::unmasked_sources() const {
    return finish_kept_ ? interrupt_sources() & ~csr_finish : interrupt_sources();
}

void Gs::tell_quiet() {
    const u64 sources = unmasked_sources();
    if (on_quiet) {
        on_quiet(sources == 0);
    }
    if (on_quiet_but_for_writes) {
        on_quiet_but_for_writes(sources != 0 && (sources & ~(csr_signal | csr_finish)) == 0);
    }
}

void Gs::begin_line(const GsBeam& beam) {
    // A line that shows draws still to land is composed by the drawing side, in turn with them,
    // so the GS needn't wait: what's on screen isn't something the guest can see. Until that's
    // done, every line goes the same way, so that only one side writes the picture at a time.
    const VramPages displayed = displayed_pages(privileged_);
    if (composing_ || drawn_pages_.overlaps(displayed)) {
        submit_upload();
        composing_ = true;
        drawing_->submit([this, registers = privileged_, beam](
                             const Vram& vram) { compose_line(registers, vram, beam, scanout_); },
                         displayed);
    } else {
        compose_line(privileged_, vram_, beam, scanout_);
    }
    raise_status(csr_hsync);
}

void Gs::write_register(u8 address, u64 value) {
    if (on_register_write) {
        on_register_write(address, value);
    }
    registers_[address] = value;

    switch (address) {
    case reg_prim: queued_ = 0; break;
    case reg_xyzf2: kick_vertex(value, true, true); break;
    case reg_xyz2: kick_vertex(value, false, true); break;
    case reg_xyzf3: kick_vertex(value, true, false); break;
    case reg_xyz3: kick_vertex(value, false, false); break;
    case reg_tex0_1:
    case reg_tex0_2:
        load_clut(value);
        set_automatic_mip_bases(address - reg_tex0_1, value);
        break;
    case reg_tex2_1:
    case reg_tex2_2: {
        // TEX2 is a shortcut for rewriting the format and CLUT fields of TEX0.
        constexpr u64 tex2_fields = 0xFFFFFFE003F00000;
        u64& tex0 = registers_[address - reg_tex2_1 + reg_tex0_1];
        tex0 = (tex0 & ~tex2_fields) | (value & tex2_fields);
        load_clut(tex0);
        break;
    }
    case reg_trxdir: start_transfer(static_cast<u32>(value & 3)); break;
    case reg_hwreg:
        if (transfer_active_) {
            write_transfer_bytes(value);
        }
        break;
    case reg_signal: {
        const u32 mask = static_cast<u32>(value >> 32);
        signal_id_ = (signal_id_ & ~mask) | (static_cast<u32>(value) & mask);
        raise_status(csr_signal);
        break;
    }
    case reg_finish: {
        // FINISH waits for drawing to end, unlike SIGNAL. When it ends is known already, without
        // waiting for the drawing thread.
        const Tick now = scheduler_.now();
        if (busy_until_ > now) {
            // It's raised then, and until then the GS may interrupt with nothing more written.
            interrupt_causes.settled_after.store(
                std::max(interrupt_causes.settled_after.load(std::memory_order_relaxed),
                         busy_until_),
                std::memory_order_release);
            scheduler_.schedule(busy_until_, finish_event_);
        } else {
            raise_status(csr_finish);
        }
        break;
    }
    case reg_label: {
        const u32 mask = static_cast<u32>(value >> 32);
        label_id_ = (label_id_ & ~mask) | (static_cast<u32>(value) & mask);
        break;
    }
    default: break;
    }
}

namespace {

constexpr u32 vertices_needed(u64 type) {
    switch (type) {
    case 0: return 1;
    case 1:
    case 2:
    case 6: return 2;
    default: return 3;
    }
}

} // namespace

void Gs::kick_vertex(u64 packed, bool has_fog, bool draws) {
    const u64 prim = registers_[reg_prim];
    const u64 type = bits(prim, 2, 0);
    const u64 attributes = registers_[reg_prmodecont] != 0 ? prim : registers_[reg_prmode];
    const u32 context = bit(attributes, 9) ? 1 : 0;
    const u64 offset = registers_[reg_xyoffset_1 + context];
    const u64 rgbaq = registers_[reg_rgbaq];
    const u64 st = registers_[reg_st];
    const u64 uv = registers_[reg_uv];

    GsVertex vertex{};
    vertex.x = static_cast<s32>(bits(packed, 15, 0)) - static_cast<s32>(bits(offset, 15, 0));
    vertex.y = static_cast<s32>(bits(packed, 31, 16)) - static_cast<s32>(bits(offset, 47, 32));
    vertex.z = has_fog ? static_cast<u32>(bits(packed, 55, 32)) : static_cast<u32>(packed >> 32);
    vertex.r = static_cast<u8>(rgbaq);
    vertex.g = static_cast<u8>(rgbaq >> 8);
    vertex.b = static_cast<u8>(rgbaq >> 16);
    vertex.a = static_cast<u8>(rgbaq >> 24);
    vertex.q = static_cast<u32>(rgbaq >> 32);
    vertex.fog = static_cast<u8>(has_fog ? packed >> 56 : registers_[reg_fog] >> 56);
    vertex.s = static_cast<u32>(st) & 0xFFFFFF00;
    vertex.t = static_cast<u32>(st >> 32) & 0xFFFFFF00;
    vertex.u = static_cast<u32>(bits(uv, 13, 0));
    vertex.v = static_cast<u32>(bits(uv, 29, 16));

    queue_[queued_++] = vertex;

    if (queued_ < vertices_needed(type)) {
        return;
    }

    if (draws && type != 7) {
        draw_primitive();
    }

    switch (static_cast<GsPrimitiveType>(type)) {
    case GsPrimitiveType::LineStrip:
        queue_[0] = queue_[1];
        queued_ = 1;
        break;
    case GsPrimitiveType::TriangleStrip:
        queue_[0] = queue_[1];
        queue_[1] = queue_[2];
        queued_ = 2;
        break;
    case GsPrimitiveType::TriangleFan:
        queue_[1] = queue_[2];
        queued_ = 2;
        break;
    default: queued_ = 0; break;
    }
}

void Gs::draw_primitive() {
    const u64 prim = registers_[reg_prim];
    const u64 attributes = registers_[reg_prmodecont] != 0 ? prim : registers_[reg_prmode];
    const u32 context = bit(attributes, 9) ? 1 : 0;

    GsPrimitive primitive{};
    primitive.type = static_cast<GsPrimitiveType>(bits(prim, 2, 0));
    primitive.vertices = queue_;
    primitive.gouraud = bit(attributes, 3);
    primitive.textured = bit(attributes, 4);
    primitive.fogged = bit(attributes, 5);
    primitive.blended = bit(attributes, 6);
    primitive.antialiased = bit(attributes, 7);
    primitive.use_uv = bit(attributes, 8);
    primitive.frame = registers_[reg_frame_1 + context];
    primitive.zbuf = registers_[reg_zbuf_1 + context];
    primitive.test = registers_[reg_test_1 + context];
    primitive.alpha = registers_[reg_alpha_1 + context];
    primitive.scissor = registers_[reg_scissor_1 + context];
    primitive.tex0 = registers_[reg_tex0_1 + context];
    primitive.tex1 = registers_[reg_tex1_1 + context];
    primitive.miptbp1 = registers_[reg_miptbp1_1 + context];
    primitive.miptbp2 = registers_[reg_miptbp2_1 + context];
    primitive.clamp = registers_[reg_clamp_1 + context];
    primitive.fba = registers_[reg_fba_1 + context];
    primitive.texa = registers_[reg_texa];
    primitive.fogcol = registers_[reg_fogcol];
    primitive.colclamp = registers_[reg_colclamp];
    primitive.pabe = registers_[reg_pabe];
    primitive.dthe = registers_[reg_dthe];
    primitive.dimx = registers_[reg_dimx];
    primitive.scanmsk = registers_[reg_scanmsk];

    gs_usage::note_primitive(primitive, attributes, registers_[reg_prmodecont] != 0);
    // With FIX, a line's colour doesn't step along it: every pixel has the first vertex's, where
    // flat shading takes the last's (gs-probe's game-primitives). Not measured on triangles.
    if (bit(attributes, 10) &&
        (primitive.type == GsPrimitiveType::Line || primitive.type == GsPrimitiveType::LineStrip)) {
        GsVertex& last = primitive.vertices[1];
        const GsVertex& first = primitive.vertices[0];
        last.r = first.r;
        last.g = first.g;
        last.b = first.b;
        last.a = first.a;
    }
    // Format 0x09 isn't a texture format, but a PS2 samples it as PSMCT24 (scripts/gs-probe's
    // odd-textures), and Final Fantasy X draws with it. The census keeps what was written.
    constexpr u64 tex0_psm = u64{0x3F} << 20;
    if ((primitive.tex0 & tex0_psm) == u64{0x09} << 20) {
        primitive.tex0 = (primitive.tex0 & ~tex0_psm) | u64{0x01} << 20;
    }
    submit_upload();
    drawing_->submit(primitive, clut_);

    // The GS draws 16 plain or 8 textured pixels each cycle at best, so this is optimistic. Each
    // primitive starts when it's sent, or when the one before it ends.
    const u64 pixels_per_cycle = primitive.textured ? 8 : 16;
    const Tick cost = (covered_pixels(primitive) / pixels_per_cycle + 1) * ticks_per_bus_cycle;
    busy_until_ = std::max(busy_until_, scheduler_.now()) + cost;

    // Drawing can only reach as far down as the scissor allows.
    const u32 lines = static_cast<u32>(bits(primitive.scissor, 58, 48)) + 1;
    const u32 width = static_cast<u32>(bits(primitive.frame, 21, 16));

    drawn_pages_.add(image_pages(static_cast<u32>(bits(primitive.frame, 8, 0)) * 32, width, lines,
                                 static_cast<Psm>(bits(primitive.frame, 29, 24))));
    if (!bit(primitive.zbuf, 32)) {
        drawn_pages_.add(image_pages(static_cast<u32>(bits(primitive.zbuf, 8, 0)) * 32, width,
                                     lines, z_buffer_layout(primitive)));
    }
}

// Brings VRAM up to date.
void Gs::finish_drawing() {
    submit_upload();
    if (drawing_->idle()) {
        composing_ = false; // Nothing queued, lines included
        return;
    }
    drawing_->finish();
    drawn_pages_ = {};
    composing_ = false;
}

// With MTBA set, levels 1 to 3 follow each other in memory, each halved in both directions.
void Gs::set_automatic_mip_bases(u32 context, u64 tex0) {
    if (!bit(registers_[reg_tex1_1 + context], 9)) {
        return;
    }

    const auto psm = static_cast<Psm>(bits(tex0, 25, 20));
    u64 base = bits(tex0, 13, 0);
    u64 width_units = bits(tex0, 19, 14);
    u64 size = u64{1} << bits(tex0, 29, 26);
    u64 packed = 0;

    for (unsigned level = 0; level < 3; ++level) {
        base += size * size * stored_bits_per_pixel(psm) / 8 / bytes_per_block;
        size = std::max<u64>(size / 2, 1);
        width_units = std::max<u64>(width_units / 2, 1);
        packed |= (base | (width_units << 14)) << (level * 20);
    }

    registers_[reg_miptbp1_1 + context] = packed;
}

void Gs::load_clut(u64 tex0) {
    const auto psm = static_cast<Psm>(bits(tex0, 25, 20));
    const bool four_bit = psm == Psm::T4 || psm == Psm::T4hl || psm == Psm::T4hh;
    const bool eight_bit = psm == Psm::T8 || psm == Psm::T8h;
    const auto base = static_cast<u32>(bits(tex0, 50, 37));
    const auto control = static_cast<u32>(bits(tex0, 63, 61));

    if (!four_bit && !eight_bit) {
        return;
    }

    bool load = false;

    switch (control) {
    case 1: load = true; break;
    case 2:
        load = true;
        clut_base_0_ = base;
        break;
    case 3:
        load = true;
        clut_base_1_ = base;
        break;
    case 4:
        load = base != clut_base_0_;
        clut_base_0_ = base;
        break;
    case 5:
        load = base != clut_base_1_;
        clut_base_1_ = base;
        break;
    default: break;
    }

    if (!load) {
        return;
    }

    // Draws already sent keep the CLUT they had. With draws queued, the load waits in line
    // behind them, since they might write what it reads.
    submit_upload();
    auto loaded = std::make_shared<GsClut>();
    if (drawing_->idle()) {
        *loaded = *clut_;
        load_gs_clut(*loaded, vram_, tex0, registers_[reg_texclut]);
    } else {
        // The area it reads: a 16x16 or 8x2 block, or with CSM2, a row of the buffer TEXCLUT
        // describes.
        const u64 texclut = registers_[reg_texclut];
        const auto format = static_cast<Psm>(bits(tex0, 54, 51));
        const VramPages pages =
            bit(tex0, 55) ? image_pages(base, std::max(1u, static_cast<u32>(bits(texclut, 5, 0))),
                                        static_cast<u32>(bits(texclut, 21, 12)) + 1, format)
                          : image_pages(base, 1, 16, Psm::Ct32);
        drawing_->submit(
            std::make_shared<const GsClutLoad>(GsClutLoad{tex0, texclut, clut_, loaded, pages}));
    }
    clut_ = std::move(loaded);
}

void Gs::start_transfer(u32 direction) {
    submit_upload();
    transfer_x_ = 0;
    transfer_y_ = 0;
    transfer_bytes_.clear();
    transfer_active_ = false;

    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];
    const u64 size = registers_[reg_trxreg];
    transfer_pages_ =
        image_pages(static_cast<u32>(bits(buffer, 45, 32)), static_cast<u32>(bits(buffer, 53, 48)),
                    static_cast<u32>(bits(position, 58, 48) + bits(size, 43, 32)),
                    static_cast<Psm>(bits(buffer, 61, 56)));

    gs_usage::note_transfer(direction, buffer);
    if (direction != transfer_local_to_local &&
        (bits(size, 11, 0) == 0 || bits(size, 43, 32) == 0) && warned_(0x10000 | direction)) {
        logging::warn("gs",
                      "a transfer with an empty area: BITBLTBUF {:#018x} TRXPOS {:#018x} "
                      "TRXREG {:#018x}, direction {}",
                      buffer, position, size, direction);
    }
    switch (direction) {
    case transfer_host_to_local: transfer_active_ = true; break;
    case transfer_local_to_host: transfer_active_ = true; break;
    case transfer_local_to_local: copy_local_to_local(); break;
    default: break;
    }
}

void Gs::advance_transfer() {
    const u64 size = registers_[reg_trxreg];

    if (++transfer_x_ >= bits(size, 11, 0)) {
        transfer_x_ = 0;
        if (++transfer_y_ >= bits(size, 43, 32)) {
            transfer_active_ = false;
        }
    }
}

// The same as write_transfer_pixel() for each, with the registers read once. Whether drawing is
// idle can't change between them, since only the GS gives the drawing threads work.
void Gs::write_transfer_pixels(std::span<const u32> pixels) {
    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];
    const auto psm = static_cast<Psm>(bits(buffer, 61, 56));
    const auto base = static_cast<u32>(bits(buffer, 45, 32));
    const auto width = static_cast<u32>(bits(buffer, 53, 48));
    const auto left = static_cast<u32>(bits(position, 42, 32));
    const auto top = static_cast<u32>(bits(position, 58, 48));
    if (drawing_->idle() && !upload_) {
        VramSurface surface = vram_.surface(psm, base, width);
        for (const u32 pixel : pixels) {
            if (!transfer_active_) {
                break;
            }
            surface.write((left + transfer_x_) % coordinate_range,
                          (top + transfer_y_) % coordinate_range, pixel);
            advance_transfer();
        }
    } else if (const u32 columns = static_cast<u32>(bits(registers_[reg_trxreg], 11, 0));
               columns != 0 && transfer_active_) {
        // As many as are left of the area, in one go, and the position moved past them.
        const u64 total = u64{columns} * bits(registers_[reg_trxreg], 43, 32);
        const u64 done = u64{transfer_y_} * columns + transfer_x_;
        const auto taken = static_cast<std::size_t>(std::min<u64>(pixels.size(), total - done));
        start_upload();
        upload_->pixels.insert(upload_->pixels.end(), pixels.begin(), pixels.begin() + taken);
        const u64 reached = done + taken;
        transfer_x_ = static_cast<u32>(reached % columns);
        transfer_y_ = static_cast<u32>(reached / columns);
        transfer_active_ = reached < total;
    } else {
        for (const u32 pixel : pixels) {
            if (!transfer_active_) {
                break;
            }
            queue_transfer_pixel(pixel);
            advance_transfer();
        }
    }
    if (!transfer_active_) {
        submit_upload();
    }
}

// Queued draws might read what an upload replaces, or write over it later, so it waits in line
// behind them. Until then, its pages count as being drawn.
void Gs::queue_transfer_pixel(u32 value) {
    start_upload();
    upload_->pixels.push_back(value);
}

void Gs::start_upload() {
    if (!upload_) {
        const u64 buffer = registers_[reg_bitbltbuf];
        const u64 position = registers_[reg_trxpos];
        const u64 size = registers_[reg_trxreg];
        upload_ = std::make_shared<GsUpload>(GsUpload{
            .psm = static_cast<Psm>(bits(buffer, 61, 56)),
            .base = static_cast<u32>(bits(buffer, 45, 32)),
            .width = static_cast<u32>(bits(buffer, 53, 48)),
            .left = static_cast<u32>(bits(position, 42, 32)),
            .top = static_cast<u32>(bits(position, 58, 48)),
            .columns = static_cast<u32>(bits(size, 11, 0)),
            .x = transfer_x_,
            .y = transfer_y_,
            .pixels = {},
            .pages = transfer_pages_,
        });
        upload_->pixels.reserve(bits(size, 11, 0) * bits(size, 43, 32));
        drawn_pages_.add(transfer_pages_);
    }
}

void Gs::write_transfer_pixel(u32 value) {
    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];

    if (drawing_->idle() && !upload_) {
        vram_.write_pixel(
            static_cast<Psm>(bits(buffer, 61, 56)), static_cast<u32>(bits(buffer, 45, 32)),
            static_cast<u32>(bits(buffer, 53, 48)),
            (static_cast<u32>(bits(position, 42, 32)) + transfer_x_) % coordinate_range,
            (static_cast<u32>(bits(position, 58, 48)) + transfer_y_) % coordinate_range, value);
    } else {
        queue_transfer_pixel(value);
    }

    advance_transfer();
    if (!transfer_active_) {
        submit_upload();
    }
}

void Gs::submit_upload() {
    if (upload_) {
        drawing_->submit(std::move(upload_));
        upload_.reset();
    }
}

// Transfer data packs pixels with no regard for doublewords, so bytes queue between writes.
void Gs::write_transfer_bytes(u64 value) {
    const auto format = static_cast<Psm>(bits(registers_[reg_bitbltbuf], 61, 56));
    const unsigned bits_per_pixel = transfer_bits_per_pixel(format);

    // Most formats fit a whole number of pixels in a doubleword, so one that starts with nothing
    // queued decodes straight from it.
    if (transfer_bytes_.empty() && 64 % bits_per_pixel == 0) {
        std::array<u32, 16> pixels;
        const unsigned count = 64 / bits_per_pixel;
        const u64 mask = bits_per_pixel == 32 ? 0xFFFFFFFF : (u64{1} << bits_per_pixel) - 1;
        for (unsigned i = 0; i < count; ++i) {
            pixels[i] = static_cast<u32>((value >> (i * bits_per_pixel)) & mask);
        }
        write_transfer_pixels(std::span{pixels}.first(count));
        return;
    }

    for (unsigned i = 0; i < 8; ++i) {
        transfer_bytes_.push_back(static_cast<u8>(value >> (i * 8)));
    }

    const auto psm = static_cast<Psm>(bits(registers_[reg_bitbltbuf], 61, 56));
    const unsigned pixel_bits = transfer_bits_per_pixel(psm);
    const std::size_t pixel_bytes = pixel_bits / 8;
    std::size_t used = 0;

    if (pixel_bits == 4) {
        for (; used < transfer_bytes_.size() && transfer_active_; ++used) {
            write_transfer_pixel(transfer_bytes_[used] & 0xF);
            if (transfer_active_) {
                write_transfer_pixel(transfer_bytes_[used] >> 4);
            }
        }
    } else {
        while (used + pixel_bytes <= transfer_bytes_.size() && transfer_active_) {
            u32 pixel = 0;
            for (std::size_t i = 0; i < pixel_bytes; ++i) {
                pixel |= u32{transfer_bytes_[used + i]} << (i * 8);
            }
            write_transfer_pixel(pixel);
            used += pixel_bytes;
        }
    }

    transfer_bytes_.erase(transfer_bytes_.begin(),
                          transfer_bytes_.begin() + static_cast<std::ptrdiff_t>(used));
}

u32 Gs::read_transfer_pixel() {
    finish_drawing();
    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];

    const u32 value = vram_.read_pixel(
        static_cast<Psm>(bits(buffer, 29, 24)), static_cast<u32>(bits(buffer, 13, 0)),
        static_cast<u32>(bits(buffer, 21, 16)),
        (static_cast<u32>(bits(position, 10, 0)) + transfer_x_) % coordinate_range,
        (static_cast<u32>(bits(position, 26, 16)) + transfer_y_) % coordinate_range);

    advance_transfer();
    return value;
}

u64 Gs::read_hwreg() {
    const auto psm = static_cast<Psm>(bits(registers_[reg_bitbltbuf], 29, 24));
    const unsigned pixel_bits = transfer_bits_per_pixel(psm);
    const std::size_t pixel_bytes = pixel_bits / 8;

    while (transfer_bytes_.size() < 8 && transfer_active_) {
        if (pixel_bits == 4) {
            const u32 low = read_transfer_pixel();
            const u32 high = transfer_active_ ? read_transfer_pixel() : 0;
            transfer_bytes_.push_back(static_cast<u8>(low | (high << 4)));
        } else {
            const u32 pixel = read_transfer_pixel();
            for (std::size_t i = 0; i < pixel_bytes; ++i) {
                transfer_bytes_.push_back(static_cast<u8>(pixel >> (i * 8)));
            }
        }
    }

    u64 value = 0;
    const std::size_t available = std::min<std::size_t>(transfer_bytes_.size(), 8);
    for (std::size_t i = 0; i < available; ++i) {
        value |= u64{transfer_bytes_[i]} << (i * 8);
    }
    transfer_bytes_.erase(transfer_bytes_.begin(),
                          transfer_bytes_.begin() + static_cast<std::ptrdiff_t>(available));
    return value;
}

void Gs::copy_local_to_local() {
    finish_drawing();
    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];
    const u64 size = registers_[reg_trxreg];

    const auto source_psm = static_cast<Psm>(bits(buffer, 29, 24));
    const auto source_base = static_cast<u32>(bits(buffer, 13, 0));
    const auto source_width = static_cast<u32>(bits(buffer, 21, 16));
    const auto destination_psm = static_cast<Psm>(bits(buffer, 61, 56));
    const auto destination_base = static_cast<u32>(bits(buffer, 45, 32));
    const auto destination_width = static_cast<u32>(bits(buffer, 53, 48));

    const auto source_x = static_cast<u32>(bits(position, 10, 0));
    const auto source_y = static_cast<u32>(bits(position, 26, 16));
    const auto destination_x = static_cast<u32>(bits(position, 42, 32));
    const auto destination_y = static_cast<u32>(bits(position, 58, 48));
    const auto order = static_cast<u32>(bits(position, 60, 59));

    const auto width = static_cast<u32>(bits(size, 11, 0));
    const auto height = static_cast<u32>(bits(size, 43, 32));

    for (u32 row = 0; row < height; ++row) {
        const u32 y = (order & 1) != 0 ? height - 1 - row : row;
        for (u32 column = 0; column < width; ++column) {
            const u32 x = (order & 2) != 0 ? width - 1 - column : column;
            const u32 pixel = vram_.read_pixel(source_psm, source_base, source_width,
                                               (source_x + x) % coordinate_range,
                                               (source_y + y) % coordinate_range);
            vram_.write_pixel(destination_psm, destination_base, destination_width,
                              (destination_x + x) % coordinate_range,
                              (destination_y + y) % coordinate_range, pixel);
        }
    }
}

u128 Gs::read(u32 address, unsigned size) {
    constexpr u32 register_size = 8;

    // Registers are read by byte too: gsKit fetches the field flag from CSR's second byte.
    if (size < register_size) {
        const u32 offset = address % register_size;
        u128 value{};
        value.dwords[0] = read(address - offset, register_size).dwords[0] >> (offset * 8);
        return value;
    }

    u128 value{};

    switch (address) {
    case csr_address:
        value.dwords[0] = (csr_ & csr_flags) | (video_.odd_field() ? csr_field : 0) |
                          csr_fifo_empty | (csr_revision << 16) | (csr_id << 24);
        break;
    case imr_address: value.dwords[0] = imr_; break;
    case busdir_address: value.dwords[0] = busdir_; break;
    case siglblid_address: value.dwords[0] = u64{signal_id_} | (u64{label_id_} << 32); break;
    default: {
        const u32 index = (address - base_address) / privileged_stride;
        if (index < privileged_.size()) {
            value.dwords[0] = privileged_[index];
        } else if (warned_(address)) {
            logging::warn("gs", "unknown register read at {:#010x}", address);
        }
        break;
    }
    }
    return value;
}

void Gs::write(u32 address, unsigned, u128 value) {
    const u64 written = value.dwords[0];

    switch (address) {
    case csr_address:
        csr_ &= ~(written & csr_flags);
        if ((written & csr_reset) != 0) {
            csr_ = 0;
            transfer_active_ = false;
            submit_upload();
        }
        update_interrupt();
        break;
    case imr_address:
        imr_ = written;
        // With FINISH kept the write comes as a message and changes FINISH's mask alone, which
        // is no source then, so there's nothing to tell; and only the EE's side may tell.
        if (!finish_kept_) {
            tell_quiet(); // First, since unmasking a flag already up interrupts at once
        }
        update_interrupt();
        break;
    case busdir_address: busdir_ = written; break;
    case siglblid_address:
        signal_id_ = static_cast<u32>(written);
        label_id_ = static_cast<u32>(written >> 32);
        break;
    default: {
        const u32 index = (address - base_address) / privileged_stride;
        if (index < privileged_.size()) {
            gs_usage::note_privileged(index, written);
            privileged_[index] = written;
            privileged_written_ |= 1u << index;
            ++privileged_writes_;
        } else if (warned_(address)) {
            logging::warn("gs", "unknown register write at {:#010x}", address);
        }
        break;
    }
    }
}
