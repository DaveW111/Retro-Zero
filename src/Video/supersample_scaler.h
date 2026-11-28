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
// The filter is separable and pure fixed point (no floats per pixel), with
// weight tables cached until the source or destination size changes.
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
    // weights[offset[i]] and always sum to kWeightOne.
    struct Axis {
        std::vector<uint32_t> first;
        std::vector<uint32_t> count;
        std::vector<uint32_t> offset;
        std::vector<uint16_t> weights;
    };

    static void build_axis(Axis &axis, unsigned src_n, unsigned dst_n);
    void ensure_tables(unsigned src_w, unsigned src_h, unsigned dst_w, unsigned dst_h);

    unsigned src_w_ = 0;
    unsigned src_h_ = 0;
    unsigned dst_w_ = 0;
    unsigned dst_h_ = 0;
    Axis x_axis_;
    Axis y_axis_;

    // Source row unpacked to 8-bit channels.
    std::vector<uint8_t> line_r_;
    std::vector<uint8_t> line_g_;
    std::vector<uint8_t> line_b_;

    // Horizontally resampled rows (src_h x dst_w), 8.8 fixed point.
    std::vector<uint16_t> mid_r_;
    std::vector<uint16_t> mid_g_;
    std::vector<uint16_t> mid_b_;

    // Vertical accumulators for one destination row.
    std::vector<uint32_t> acc_r_;
    std::vector<uint32_t> acc_g_;
    std::vector<uint32_t> acc_b_;
};

#endif // CP0_SUPERSAMPLE_SCALER_H
