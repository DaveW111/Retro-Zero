#include "supersample_scaler.h"

#include <algorithm>

namespace {
// Fixed-point unit for tap weights: every destination pixel's weights sum to this.
constexpr uint32_t kWeightShift = 8;
constexpr uint32_t kWeightOne = 1u << kWeightShift;

inline uint8_t expand5(uint32_t v) { return static_cast<uint8_t>((v << 3) | (v >> 2)); }
inline uint8_t expand6(uint32_t v) { return static_cast<uint8_t>((v << 2) | (v >> 4)); }

// Unpacks one source row into separate 8-bit R, G and B arrays.
void unpack_row(const uint8_t *row, unsigned w, SupersampleScaler::SrcFormat format,
                uint8_t *r, uint8_t *g, uint8_t *b)
{
    switch (format) {
    case SupersampleScaler::SrcFormat::RGB565: {
        const uint16_t *src = reinterpret_cast<const uint16_t *>(row);
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t p = src[x];
            r[x] = expand5((p >> 11) & 0x1f);
            g[x] = expand6((p >> 5) & 0x3f);
            b[x] = expand5(p & 0x1f);
        }
        break;
    }
    case SupersampleScaler::SrcFormat::XRGB8888: {
        const uint32_t *src = reinterpret_cast<const uint32_t *>(row);
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t p = src[x];
            r[x] = static_cast<uint8_t>(p >> 16);
            g[x] = static_cast<uint8_t>(p >> 8);
            b[x] = static_cast<uint8_t>(p);
        }
        break;
    }
    case SupersampleScaler::SrcFormat::RGB1555: {
        const uint16_t *src = reinterpret_cast<const uint16_t *>(row);
        for (unsigned x = 0; x < w; ++x) {
            const uint32_t p = src[x];
            r[x] = expand5((p >> 10) & 0x1f);
            g[x] = expand5((p >> 5) & 0x1f);
            b[x] = expand5(p & 0x1f);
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

    for (unsigned i = 0; i < dst_n; ++i) {
        const uint64_t start = static_cast<uint64_t>(i) * src_n;
        const uint64_t end = start + src_n;
        const unsigned j0 = static_cast<unsigned>(start / dst_n);
        const unsigned j1 = std::min(src_n - 1u, static_cast<unsigned>((end - 1u) / dst_n));

        axis.first[i] = j0;
        axis.count[i] = j1 - j0 + 1u;
        axis.offset[i] = static_cast<uint32_t>(axis.weights.size());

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
        // fold the difference into the dominant tap so flat colors stay exact.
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

    line_r_.resize(src_w);
    line_g_.resize(src_w);
    line_b_.resize(src_w);

    const size_t mid = static_cast<size_t>(src_h) * dst_w;
    mid_r_.resize(mid);
    mid_g_.resize(mid);
    mid_b_.resize(mid);

    acc_r_.resize(dst_w);
    acc_g_.resize(dst_w);
    acc_b_.resize(dst_w);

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
    const uint32_t *xf = x_axis_.first.data();
    const uint32_t *xc = x_axis_.count.data();
    const uint32_t *xo = x_axis_.offset.data();
    const uint16_t *xw = x_axis_.weights.data();

    // Pass 1: horizontal resample of every source row into the mid buffers.
    for (unsigned sy = 0; sy < src_h; ++sy) {
        const unsigned row_index = bottom_up ? (src_h - 1u - sy) : sy;
        unpack_row(src_bytes + static_cast<size_t>(row_index) * src_pitch, src_w, format,
                   line_r_.data(), line_g_.data(), line_b_.data());

        uint16_t *mr = mid_r_.data() + static_cast<size_t>(sy) * dst_w;
        uint16_t *mg = mid_g_.data() + static_cast<size_t>(sy) * dst_w;
        uint16_t *mb = mid_b_.data() + static_cast<size_t>(sy) * dst_w;

        for (unsigned x = 0; x < dst_w; ++x) {
            const uint8_t *lr = line_r_.data() + xf[x];
            const uint8_t *lg = line_g_.data() + xf[x];
            const uint8_t *lb = line_b_.data() + xf[x];
            const uint16_t *w = xw + xo[x];
            uint32_t r = 0, g = 0, b = 0;
            for (uint32_t k = 0; k < xc[x]; ++k) {
                r += static_cast<uint32_t>(lr[k]) * w[k];
                g += static_cast<uint32_t>(lg[k]) * w[k];
                b += static_cast<uint32_t>(lb[k]) * w[k];
            }
            mr[x] = static_cast<uint16_t>(r);
            mg[x] = static_cast<uint16_t>(g);
            mb[x] = static_cast<uint16_t>(b);
        }
    }

    // Pass 2: vertical resample of the mid buffers, packed to RGB565.
    constexpr uint32_t kTotalShift = kWeightShift * 2u;
    constexpr uint32_t kRound = 1u << (kTotalShift - 1u);
    uint32_t *ar = acc_r_.data();
    uint32_t *ag = acc_g_.data();
    uint32_t *ab = acc_b_.data();

    for (unsigned y = 0; y < dst_h; ++y) {
        std::fill(acc_r_.begin(), acc_r_.end(), kRound);
        std::fill(acc_g_.begin(), acc_g_.end(), kRound);
        std::fill(acc_b_.begin(), acc_b_.end(), kRound);

        const uint16_t *w = y_axis_.weights.data() + y_axis_.offset[y];
        for (uint32_t k = 0; k < y_axis_.count[y]; ++k) {
            const size_t base = static_cast<size_t>(y_axis_.first[y] + k) * dst_w;
            const uint16_t *mr = mid_r_.data() + base;
            const uint16_t *mg = mid_g_.data() + base;
            const uint16_t *mb = mid_b_.data() + base;
            const uint32_t wk = w[k];
            for (unsigned x = 0; x < dst_w; ++x) {
                ar[x] += mr[x] * wk;
                ag[x] += mg[x] * wk;
                ab[x] += mb[x] * wk;
            }
        }

        uint16_t *out = reinterpret_cast<uint16_t *>(
            reinterpret_cast<uint8_t *>(dst) + static_cast<size_t>(y) * dst_pitch);
        for (unsigned x = 0; x < dst_w; ++x) {
            const uint32_t r = ar[x] >> kTotalShift;
            const uint32_t g = ag[x] >> kTotalShift;
            const uint32_t b = ab[x] >> kTotalShift;
            out[x] = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        }
    }
}
