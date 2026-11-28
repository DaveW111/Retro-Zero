#include "supersample_scaler.h"

// This file is the per-frame hot path of the 4:3 SS mode; let GCC vectorize
// it (NEON on the Cardputer) even though the project builds with -O2.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O3")
#endif

#include <algorithm>

namespace {
// Fixed-point unit for tap weights: every destination pixel's weights sum to this.
constexpr uint32_t kWeightShift = 8;
constexpr uint32_t kWeightOne = 1u << kWeightShift;

// Three 16-bit lanes: R at bit 32, G at bit 16, B at bit 0.
constexpr uint64_t kLaneRound = 0x0000008000800080ull;  // +0.5 in each lane before >> 8

inline uint64_t lanes(uint32_t r, uint32_t g, uint32_t b)
{
    return (static_cast<uint64_t>(r) << 32) | (static_cast<uint64_t>(g) << 16) | b;
}

// Horizontal pass with a fixed tap count N (zero-padded weights), so the
// inner loop unrolls completely. Writes one planar R|G|B uint16 row.
template <unsigned N>
void filter_row_fixed(const uint64_t *line, const uint32_t *first, const uint16_t *weights,
                      unsigned dst_w, uint16_t *out)
{
    uint16_t *out_r = out;
    uint16_t *out_g = out + dst_w;
    uint16_t *out_b = out + 2u * dst_w;
    for (unsigned x = 0; x < dst_w; ++x) {
        const uint64_t *l = line + first[x];
        const uint16_t *w = weights + static_cast<size_t>(x) * N;
        uint64_t acc = kLaneRound;
        for (unsigned k = 0; k < N; ++k) {
            acc += l[k] * w[k];
        }
        acc >>= kWeightShift;
        out_r[x] = static_cast<uint16_t>((acc >> 32) & 0xff);
        out_g[x] = static_cast<uint16_t>((acc >> 16) & 0xff);
        out_b[x] = static_cast<uint16_t>(acc & 0xff);
    }
}

inline uint32_t expand5(uint32_t v) { return (v << 3) | (v >> 2); }
inline uint32_t expand6(uint32_t v) { return (v << 2) | (v >> 4); }

// Unpacks one source row into 8-bit-per-lane pixels.
void unpack_row(const uint8_t *row, unsigned w, SupersampleScaler::SrcFormat format, uint64_t *out)
{
    switch (format) {
    case SupersampleScaler::SrcFormat::RGB565: {
        const uint16_t *src = reinterpret_cast<const uint16_t *>(row);
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t p = src[x];
            out[x] = lanes(expand5((p >> 11) & 0x1f), expand6((p >> 5) & 0x3f), expand5(p & 0x1f));
        }
        break;
    }
    case SupersampleScaler::SrcFormat::XRGB8888: {
        const uint32_t *src = reinterpret_cast<const uint32_t *>(row);
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t p = src[x];
            out[x] = lanes((p >> 16) & 0xff, (p >> 8) & 0xff, p & 0xff);
        }
        break;
    }
    case SupersampleScaler::SrcFormat::RGB1555: {
        const uint16_t *src = reinterpret_cast<const uint16_t *>(row);
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t p = src[x];
            out[x] = lanes(expand5((p >> 10) & 0x1f), expand5((p >> 5) & 0x1f), expand5(p & 0x1f));
        }
        break;
    }
    }
}
} // namespace

// Builds coverage weights for one axis. Working in units where a source pixel
// is dst_n wide and a destination pixel is src_n wide keeps everything integer:
// destination pixel i covers [i*src_n, (i+1)*src_n), source pixel j covers
// [j*dst_n, (j+1)*dst_n), and the weight of j is its overlap / src_n.
void SupersampleScaler::build_axis(Axis &axis, unsigned src_n, unsigned dst_n)
{
    axis.first.assign(dst_n, 0);
    axis.count.assign(dst_n, 0);
    axis.offset.assign(dst_n, 0);
    axis.weights.clear();
    axis.max_count = 0;

    for (unsigned i = 0; i < dst_n; ++i) {
        const uint64_t start = static_cast<uint64_t>(i) * src_n;
        const uint64_t end = start + src_n;
        const unsigned j0 = static_cast<unsigned>(start / dst_n);
        const unsigned j1 = std::min(src_n - 1u, static_cast<unsigned>((end - 1u) / dst_n));

        axis.first[i] = j0;
        axis.count[i] = j1 - j0 + 1u;
        axis.offset[i] = static_cast<uint32_t>(axis.weights.size());
        axis.max_count = std::max(axis.max_count, axis.count[i]);

        uint32_t sum = 0;
        size_t largest = axis.weights.size();
        for (unsigned j = j0; j <= j1; ++j) {
            const uint64_t px_start = static_cast<uint64_t>(j) * dst_n;
            const uint64_t px_end = px_start + dst_n;
            const uint64_t overlap = std::min(end, px_end) - std::max(start, px_start);
            const uint32_t w = static_cast<uint32_t>((overlap * kWeightOne + src_n / 2u) / src_n);
            if (axis.weights.size() == largest || w > axis.weights[largest]) {
                largest = axis.weights.size();
            }
            axis.weights.push_back(static_cast<uint16_t>(w));
            sum += w;
        }

        // Rounding can leave the taps a unit or two away from kWeightOne;
        // fold the difference into the dominant tap so flat colors stay exact
        // and no lane can overflow 16 bits.
        axis.weights[largest] = static_cast<uint16_t>(
            static_cast<int32_t>(axis.weights[largest]) +
            static_cast<int32_t>(kWeightOne) - static_cast<int32_t>(sum));
    }
}

void SupersampleScaler::ensure_tables(unsigned src_w, unsigned src_h,
                                      unsigned dst_w, unsigned dst_h)
{
    if (src_w == src_w_ && src_h == src_h_ && dst_w == dst_w_ && dst_h == dst_h_) {
        return;
    }

    build_axis(x_axis_, src_w, dst_w);
    build_axis(y_axis_, src_h, dst_h);

    // Fixed-width copy of the horizontal weights, padded with zero taps.
    const unsigned n = x_axis_.max_count;
    x_padded_weights_.assign(static_cast<size_t>(dst_w) * n, 0);
    for (unsigned x = 0; x < dst_w; ++x) {
        for (unsigned k = 0; k < x_axis_.count[x]; ++k) {
            x_padded_weights_[static_cast<size_t>(x) * n + k] =
                x_axis_.weights[x_axis_.offset[x] + k];
        }
    }

    // Padded so zero-weight taps past the last source pixel stay in bounds.
    line_.assign(static_cast<size_t>(src_w) + n, 0);
    ring_rows_ = y_axis_.max_count;
    ring_.resize(static_cast<size_t>(ring_rows_) * dst_w * 3u);
    acc_.resize(static_cast<size_t>(dst_w) * 3u);

    src_w_ = src_w;
    src_h_ = src_h;
    dst_w_ = dst_w;
    dst_h_ = dst_h;
}

void SupersampleScaler::scale(const void *src, unsigned src_w, unsigned src_h, size_t src_pitch,
                              SrcFormat format, bool bottom_up,
                              uint16_t *dst, unsigned dst_w, unsigned dst_h, size_t dst_pitch)
{
    if (!src || !dst || src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0) {
        return;
    }

    ensure_tables(src_w, src_h, dst_w, dst_h);

    const uint8_t *src_bytes = static_cast<const uint8_t *>(src);
    const size_t row_len = static_cast<size_t>(dst_w) * 3u;
    uint64_t *line = line_.data();
    const uint32_t *xf = x_axis_.first.data();
    const uint16_t *xpw = x_padded_weights_.data();

    // Source rows are filtered horizontally on demand, in order, into a ring
    // that only needs to hold the rows one destination row reads.
    unsigned next_row = 0;
    auto filter_row = [&](unsigned sy) {
        const unsigned row_index = bottom_up ? (src_h - 1u - sy) : sy;
        unpack_row(src_bytes + static_cast<size_t>(row_index) * src_pitch, src_w, format, line);
        uint16_t *out = ring_.data() + static_cast<size_t>(sy % ring_rows_) * row_len;
        switch (x_axis_.max_count) {
        case 1: filter_row_fixed<1>(line, xf, xpw, dst_w, out); break;
        case 2: filter_row_fixed<2>(line, xf, xpw, dst_w, out); break;
        case 3: filter_row_fixed<3>(line, xf, xpw, dst_w, out); break;
        case 4: filter_row_fixed<4>(line, xf, xpw, dst_w, out); break;
        case 5: filter_row_fixed<5>(line, xf, xpw, dst_w, out); break;
        case 6: filter_row_fixed<6>(line, xf, xpw, dst_w, out); break;
        default: {
            // Extreme downscales only (more than 6 source pixels per output).
            const uint32_t *xc = x_axis_.count.data();
            const uint32_t *xo = x_axis_.offset.data();
            const uint16_t *xw = x_axis_.weights.data();
            for (unsigned x = 0; x < dst_w; ++x) {
                const uint64_t *l = line + xf[x];
                uint64_t acc = kLaneRound;
                for (uint32_t k = 0; k < xc[x]; ++k) {
                    acc += l[k] * xw[xo[x] + k];
                }
                acc >>= kWeightShift;
                out[x] = static_cast<uint16_t>((acc >> 32) & 0xff);
                out[dst_w + x] = static_cast<uint16_t>((acc >> 16) & 0xff);
                out[2u * dst_w + x] = static_cast<uint16_t>(acc & 0xff);
            }
            break;
        }
        }
    };

    uint16_t *acc = acc_.data();
    for (unsigned y = 0; y < dst_h; ++y) {
        const unsigned first = y_axis_.first[y];
        const unsigned count = y_axis_.count[y];
        while (next_row < first + count) {
            filter_row(next_row++);
        }

        // Vertical pass on planar uint16 rows: 8-bit values times weights that
        // sum to 256 fit in 16 bits, so this vectorizes 8 lanes wide.
        const uint16_t *w = y_axis_.weights.data() + y_axis_.offset[y];
        const uint16_t *planar = acc;
        if (count == 1) {
            planar = ring_.data() + static_cast<size_t>(first % ring_rows_) * row_len;
        } else {
            for (size_t i = 0; i < row_len; ++i) {
                acc[i] = static_cast<uint16_t>(kWeightOne / 2u);
            }
            for (unsigned k = 0; k < count; ++k) {
                const uint16_t *row = ring_.data() + static_cast<size_t>((first + k) % ring_rows_) * row_len;
                const uint16_t wk = w[k];
                for (size_t i = 0; i < row_len; ++i) {
                    acc[i] = static_cast<uint16_t>(acc[i] + row[i] * wk);
                }
            }
            for (size_t i = 0; i < row_len; ++i) {
                acc[i] = static_cast<uint16_t>(acc[i] >> kWeightShift);
            }
        }

        const uint16_t *pr = planar;
        const uint16_t *pg = planar + dst_w;
        const uint16_t *pb = planar + 2u * dst_w;
        uint16_t *out = reinterpret_cast<uint16_t *>(
            reinterpret_cast<uint8_t *>(dst) + static_cast<size_t>(y) * dst_pitch);
        for (unsigned x = 0; x < dst_w; ++x) {
            out[x] = static_cast<uint16_t>(((pr[x] >> 3) << 11) | ((pg[x] >> 2) << 5) | (pb[x] >> 3));
        }
    }
}
