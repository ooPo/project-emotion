#pragma once

#include "common/types.h"
#include "gs/display.h"
#include "gs/gs_renderer.h"
#include "gs/vram.h"

#include <chrono>
#include <functional>
#include <memory>
#include <vector>

// Pixels sent to local memory while draws were queued, written in order with them.
struct GsUpload {
    Psm psm; // The destination, as BITBLTBUF and TRXPOS give it
    u32 base;
    u32 width;
    u32 left;
    u32 top;
    u32 columns; // The area's width, from TRXREG
    u32 x;       // Where the first pixel goes, within the area
    u32 y;
    std::vector<u32> pixels;
    VramPages pages; // Every page the area covers

    void apply(Vram& vram) const;
};

// A CLUT load from local memory, made in order with the draws around it: `to` becomes `from` with
// the entries TEX0 asks for read from VRAM.
struct GsClutLoad {
    u64 tex0;
    u64 texclut;
    std::shared_ptr<const GsClut> from;
    std::shared_ptr<GsClut> to;
    VramPages pages; // Every page it reads

    void apply(const Vram& vram) const;
};

// Fills the entries of `clut` that a load with TEX0 and TEXCLUT replaces.
void load_gs_clut(GsClut& clut, const Vram& vram, u64 tex0, u64 texclut);

// Where the GS's draws, uploads and CLUT loads go, in order: drawing threads on the CPU, or the
// GPU. Either way, the GS's own VRAM must hold everything sent so far once finish() returns, and
// the GS may then read and write it directly until it next sends something.
//
// Sending waits while most_in_flight things sent aren't done yet, so that drawing can't fall
// behind without limit: each holds its pixels and CLUT until it's done, and a game that draws
// faster than the host can would otherwise fill memory, and run faster than it can be shown. The
// wait counts as the GS waiting for drawing.
inline constexpr std::size_t most_in_flight = 32768;
class GsDrawing {
public:
    virtual ~GsDrawing() = default;

    virtual void submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut) = 0;
    // Writes pixels, or loads a CLUT, in turn with the primitives around them. Each counts as
    // drawing nothing.
    virtual void submit(std::shared_ptr<const GsUpload> upload) = 0;
    virtual void submit(std::shared_ptr<const GsClutLoad> load) = 0;

    // Runs `task` on the drawing side, in turn with what was sent before it, with `pages` of the
    // GS's VRAM up to date and nothing else promised, as for composing the display while drawing
    // goes on. It counts as drawing nothing.
    using Task = std::function<void(const Vram&)>;
    virtual void submit(Task task, const VramPages& pages) = 0;

    // Brings the GS's VRAM up to date with everything sent.
    virtual void finish() = 0;

    // Waits until everything sent has been done, tasks included, without promising the GS's
    // VRAM is up to date.
    virtual void settle() = 0;

    // Whether nothing sent is still to land in the GS's VRAM.
    virtual bool idle() const = 0;

    // Draws with this renderer from now on, where the backend draws through one. Only between
    // draws, so finish() first.
    virtual void use(GsRenderer&) {}

    // Host time spent so far: drawing, summed over every thread, and waiting in finish().
    struct HostTime {
        std::chrono::nanoseconds drawing{};
        std::chrono::nanoseconds waiting{};
        u32 threads = 1;
        // Making draws ready for the GPU, where that has a thread of its own.
        std::chrono::nanoseconds preparing{};
    };
    virtual HostTime host_time() const = 0;
};
