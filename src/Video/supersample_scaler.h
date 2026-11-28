#ifndef CP0_SUPERSAMPLE_SCALER_H
#define CP0_SUPERSAMPLE_SCALER_H

#include <cstddef>
#include <cstdint>
#include <vector>

// Area-averaging ("box filter") resampler used by the 4:3 SS view mode.
//
// The core renders at its native resolution; every destination pixel is the
// coverage-weighted average of all source pixels that fall under it, so no
// source pixel is ever skipped. When an axis is upscaled instead (for example
// Game Boy 144 lines -> 170), the same math degrades to "sharp bilinear":
// pixels stay crisp and only the seams between them are blended.
//
// Implementation notes (tuned for the Cardputer Zero's Cortex-A53):
// - Separable, pure fixed point, weight tables cached until sizes change.
// - Horizontal pass: pixels are held as three 16-bit lanes in one uint64_t
//   (R<<32 | G<<16 | B), so one 64-bit multiply-add filters all three
//   channels; the tap count is a template constant so the loop fully unrolls.
//   Weights sum to 256 and channels are 8-bit, so a lane never exceeds 65408.
// - Vertical pass and RGB565 packing work on planar uint16 rows, which the
//   compiler turns into 8-wide NEON multiply-accumulates.
// - Horizontally filtered rows live in a small ring buffer (a few rows), not a
//   whole intermediate frame, so the working set stays in cache.
class SupersampleScaler {
public:
    enum class SrcFormat {
        RGB565,
        XRGB8888,
        RGB1555,
    };

    // Resamples src (src_w x src_h, src_pitch bytes per row) into an RGB565
    // destination (dst_w x dst_h, dst_pitch bytes per row). bottom_up reads
    // source rows in reverse order (GLES readback).
    void scale(const void *src, unsigned src_w, unsigned src_h, size_t src_pitch,
               SrcFormat format, bool bottom_up,
               uint16_t *dst, unsigned dst_w, unsigned dst_h, size_t dst_pitch);

private:
    // Per-axis tap table: destination pixel i reads count[i] consecutive
    // source pixels starting at first[i]; weights for those taps start at
    // weights[offset[i]] and always sum to 256.
    struct Axis {
        std::vector<uint32_t> first;
        std::vector<uint32_t> count;
        std::vector<uint32_t> offset;
        std::vector<uint16_t> weights;
        unsigned max_count = 0;
    };

    static void build_axis(Axis &axis, unsigned src_n, unsigned dst_n);
    void ensure_tables(unsigned src_w, unsigned src_h, unsigned dst_w, unsigned dst_h);

    unsigned src_w_ = 0;
    unsigned src_h_ = 0;
    unsigned dst_w_ = 0;
    unsigned dst_h_ = 0;
    Axis x_axis_;
    Axis y_axis_;

    std::vector<uint16_t> x_padded_weights_; // dst_w * x_axis_.max_count, zero padded

    std::vector<uint64_t> line_;  // one source row in 8-bit lanes, zero padded
    std::vector<uint16_t> ring_;  // ring_rows_ filtered rows, each planar R|G|B
    std::vector<uint16_t> acc_;   // one destination row, planar R|G|B
    unsigned ring_rows_ = 0;
};

#endif // CP0_SUPERSAMPLE_SCALER_H
