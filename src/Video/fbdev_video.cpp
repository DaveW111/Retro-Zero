#include "fbdev_video.h"

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace {
uint16_t xrgb8888_to_rgb565(uint32_t p)
{
    uint8_t r = (p >> 16) & 0xff;
    uint8_t g = (p >> 8) & 0xff;
    uint8_t b = p & 0xff;
    return static_cast<uint16_t>(((r & 0xf8) << 8) |
                                 ((g & 0xfc) << 3) |
                                 (b >> 3));
}

uint16_t rgba8888_to_rgb565(uint32_t p)
{
    const uint8_t r = p & 0xff;
    const uint8_t g = (p >> 8) & 0xff;
    const uint8_t b = (p >> 16) & 0xff;
    return static_cast<uint16_t>(((r & 0xf8) << 8) |
                                 ((g & 0xfc) << 3) |
                                 (b >> 3));
}

uint16_t rgb1555_to_rgb565(uint16_t p)
{
    // 0RGB1555: [0][R4..R0][G4..G0][B4..B0]
    uint16_t r5 = (p >> 10) & 0x1f;
    uint16_t g5 = (p >> 5) & 0x1f;
    uint16_t b5 = p & 0x1f;
    // Expand G from 5 to 6 bits for RGB565.
    uint16_t g6 = static_cast<uint16_t>((g5 << 1) | (g5 >> 4));
    return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}
}

// Opens and maps /dev/fb0, then prepares scaling and backlight control.
bool FbdevVideo::init(const char *path)
{
    fd_ = open(path, O_RDWR);
    if (fd_ < 0) {
        perror("open /dev/fb0");
        return false;
    }

    fb_var_screeninfo vinfo {};
    fb_fix_screeninfo finfo {};
    if (ioctl(fd_, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fd_, FBIOGET_FSCREENINFO, &finfo) < 0) {
        perror("FBIOGET_*SCREENINFO");
        shutdown();
        return false;
    }

    width_ = vinfo.xres;
    height_ = vinfo.yres;
    bpp_ = vinfo.bits_per_pixel;
    line_length_ = finfo.line_length;
    fb_size_ = static_cast<size_t>(line_length_) * height_;

    std::cout << "fb0: " << width_ << "x" << height_
              << " " << bpp_ << "bpp line_length=" << line_length_ << "\n";

    const char *vsync_env = std::getenv("CP0_FBDEV_VSYNC");
    if (vsync_env && vsync_env[0] == '0') {
        vsync_enabled_ = false;
    }
    std::cout << "fb0 vsync: " << (vsync_enabled_ ? "enabled" : "disabled") << "\n";

    if (bpp_ != 16) {
        std::cerr << "Only 16bpp framebuffers are supported in this prototype\n";
        shutdown();
        return false;
    }

    fb_ = static_cast<uint8_t *>(mmap(nullptr, fb_size_, PROT_READ | PROT_WRITE,
                                      MAP_SHARED, fd_, 0));
    if (fb_ == MAP_FAILED) {
        fb_ = nullptr;
        perror("mmap /dev/fb0");
        shutdown();
        return false;
    }

    clear_bars_next_frame_ = true;
    init_backlight();
    return true;
}

// Unmaps and closes the framebuffer device.
void FbdevVideo::shutdown()
{
    if (fb_) {
        munmap(fb_, fb_size_);
        fb_ = nullptr;
    }
    if (fd_ >= 0) {
        close(fd_);
        fd_ = -1;
    }
}

void FbdevVideo::set_pixel_format(retro_pixel_format format)
{
    core_format_ = format;
}

void FbdevVideo::wait_for_vsync()
{
    if (!vsync_enabled_ || !vsync_supported_ || fd_ < 0) {
        return;
    }

#ifdef FBIO_WAITFORVSYNC
    int arg = 0;
    if (ioctl(fd_, FBIO_WAITFORVSYNC, &arg) < 0) {
        vsync_supported_ = false;
        if (errno != ENOTTY && errno != EINVAL) {
            std::perror("FBIO_WAITFORVSYNC");
        } else {
            std::cerr << "fb0: FBIO_WAITFORVSYNC not supported by driver\n";
        }
    }
#else
    vsync_supported_ = false;
#endif
}

FbdevVideo::Placement FbdevVideo::compute_destination(unsigned src_w, unsigned src_h)
{
    Placement p {0, 0, width_, height_, 0, 0, src_w, src_h};

    auto fit_box = [&](unsigned num, unsigned den) {
        // Largest num:den box that fits the panel, centered.
        p.dst_h = height_;
        p.dst_w = (height_ * num) / den;
        if (p.dst_w > width_) {
            p.dst_w = width_;
            p.dst_h = std::min(height_, (width_ * den) / num);
        }
        p.dst_x = (width_ - p.dst_w) / 2u;
        p.dst_y = (height_ - p.dst_h) / 2u;
    };

    switch (view_mode_) {
    case ViewMode::Fullscreen:
        break;
    case ViewMode::Aspect4x3:
    case ViewMode::Aspect4x3SS:
        fit_box(4u, 3u);
        break;
    case ViewMode::Aspect3x2:
    case ViewMode::Aspect3x2SS:
        fit_box(3u, 2u);
        break;
    case ViewMode::Original:
        // 1:1 pixels. Smaller frames are centered with borders; larger
        // frames show their centered region (cropped equally on each side).
        p.dst_w = std::min(src_w, width_);
        p.dst_h = std::min(src_h, height_);
        p.dst_x = (width_ - p.dst_w) / 2u;
        p.dst_y = (height_ - p.dst_h) / 2u;
        p.src_w = p.dst_w;
        p.src_h = p.dst_h;
        p.src_x = (src_w - p.dst_w) / 2u;
        p.src_y = (src_h - p.dst_h) / 2u;
        break;
    }

    const bool covers_panel = p.dst_x == 0 && p.dst_y == 0 &&
                              p.dst_w == width_ && p.dst_h == height_;
    if (covers_panel) {
        clear_bars_next_frame_ = true;
    } else if (clear_bars_next_frame_ ||
               p.dst_x != last_dst_x_ || p.dst_y != last_dst_y_ ||
               p.dst_w != last_dst_w_ || p.dst_h != last_dst_h_) {
        // New or resized picture area (e.g. a core switching resolution in
        // Original mode): wipe old pixels out of the borders once.
        std::memset(fb_, 0, fb_size_);
        clear_bars_next_frame_ = false;
    }
    last_dst_x_ = p.dst_x;
    last_dst_y_ = p.dst_y;
    last_dst_w_ = p.dst_w;
    last_dst_h_ = p.dst_h;
    return p;
}

// Maps each destination column/row to a source column/row inside the
// placement's source rectangle. In Original mode that rectangle is the same
// size as the destination, so the mapping is an exact 1:1 offset copy.
void FbdevVideo::update_scale_luts(const Placement &p)
{
    const Placement &c = lut_placement_;
    if (p.src_x == c.src_x && p.src_y == c.src_y && p.src_w == c.src_w && p.src_h == c.src_h &&
        p.dst_w == c.dst_w && p.dst_h == c.dst_h && x_lut_.size() == p.dst_w &&
        y_lut_.size() == p.dst_h) {
        return;
    }

    x_lut_.resize(p.dst_w);
    y_lut_.resize(p.dst_h);
    for (unsigned x = 0; x < p.dst_w; ++x) {
        x_lut_[x] = p.src_x + static_cast<unsigned>((static_cast<uint64_t>(x) * p.src_w) / p.dst_w);
    }
    for (unsigned y = 0; y < p.dst_h; ++y) {
        y_lut_[y] = p.src_y + static_cast<unsigned>((static_cast<uint64_t>(y) * p.src_h) / p.dst_h);
    }
    lut_placement_ = p;
}

// Converts and displays one software-rendered Libretro frame.
void FbdevVideo::render(const void *data, unsigned src_w, unsigned src_h, size_t pitch)
{
    if (!data || !fb_ || src_w == 0 || src_h == 0) {
        return;
    }

    wait_for_vsync();

    const Placement p = compute_destination(src_w, src_h);
    const uint8_t *bytes = static_cast<const uint8_t *>(data);

    // Unscaled RGB565 (Original mode, or a frame that already fits): row copies.
    if (core_format_ == RETRO_PIXEL_FORMAT_RGB565 &&
        p.src_w == p.dst_w && p.src_h == p.dst_h) {
        for (unsigned y = 0; y < p.dst_h; ++y) {
            const uint8_t *src_row = bytes + (p.src_y + y) * pitch + p.src_x * 2u;
            uint8_t *dst_row = fb_ + (y + p.dst_y) * line_length_ + p.dst_x * 2u;
            std::memcpy(dst_row, src_row, p.dst_w * 2u);
        }
        return;
    }

    if (supersampled()) {
        SupersampleScaler::SrcFormat format = SupersampleScaler::SrcFormat::RGB1555;
        if (core_format_ == RETRO_PIXEL_FORMAT_RGB565) {
            format = SupersampleScaler::SrcFormat::RGB565;
        } else if (core_format_ == RETRO_PIXEL_FORMAT_XRGB8888) {
            format = SupersampleScaler::SrcFormat::XRGB8888;
        }
        uint16_t *dst = reinterpret_cast<uint16_t *>(fb_ + p.dst_y * line_length_) + p.dst_x;
        supersampler_.scale(data, src_w, src_h, pitch, format, false,
                            dst, p.dst_w, p.dst_h, line_length_);
        return;
    }

    update_scale_luts(p);

    for (unsigned y = 0; y < p.dst_h; ++y) {
        const uint8_t *row = bytes + y_lut_[y] * pitch;
        uint16_t *dst = reinterpret_cast<uint16_t *>(fb_ + (y + p.dst_y) * line_length_) + p.dst_x;

        if (core_format_ == RETRO_PIXEL_FORMAT_RGB565) {
            const uint16_t *src = reinterpret_cast<const uint16_t *>(row);
            for (unsigned x = 0; x < p.dst_w; ++x) {
                dst[x] = src[x_lut_[x]];
            }
        } else if (core_format_ == RETRO_PIXEL_FORMAT_XRGB8888) {
            const uint32_t *src = reinterpret_cast<const uint32_t *>(row);
            for (unsigned x = 0; x < p.dst_w; ++x) {
                dst[x] = xrgb8888_to_rgb565(src[x_lut_[x]]);
            }
        } else if (core_format_ == RETRO_PIXEL_FORMAT_0RGB1555) {
            const uint16_t *src = reinterpret_cast<const uint16_t *>(row);
            for (unsigned x = 0; x < p.dst_w; ++x) {
                dst[x] = rgb1555_to_rgb565(src[x_lut_[x]]);
            }
        }
    }
}

// Displays an RGB565 frame, including GLES2 readback output.
void FbdevVideo::render_rgb565(const uint16_t *data, unsigned src_w, unsigned src_h,
                               size_t pitch_pixels, bool bottom_up)
{
    if (!data || !fb_ || src_w == 0 || src_h == 0) {
        return;
    }

    wait_for_vsync();

    const Placement p = compute_destination(src_w, src_h);

    if (!bottom_up && p.src_w == p.dst_w && p.src_h == p.dst_h) {
        for (unsigned y = 0; y < p.dst_h; ++y) {
            const uint16_t *src_row = data + (p.src_y + y) * pitch_pixels + p.src_x;
            uint8_t *dst_row = fb_ + (y + p.dst_y) * line_length_ + p.dst_x * 2u;
            std::memcpy(dst_row, src_row, p.dst_w * 2u);
        }
        return;
    }

    if (supersampled()) {
        uint16_t *dst = reinterpret_cast<uint16_t *>(fb_ + p.dst_y * line_length_) + p.dst_x;
        supersampler_.scale(data, src_w, src_h, pitch_pixels * 2u,
                            SupersampleScaler::SrcFormat::RGB565, bottom_up,
                            dst, p.dst_w, p.dst_h, line_length_);
        return;
    }

    update_scale_luts(p);

    for (unsigned y = 0; y < p.dst_h; ++y) {
        unsigned sy = y_lut_[y];
        if (bottom_up) sy = src_h - 1u - sy;
        const uint16_t *src = data + sy * pitch_pixels;
        uint16_t *dst = reinterpret_cast<uint16_t *>(fb_ + (y + p.dst_y) * line_length_) + p.dst_x;
        for (unsigned x = 0; x < p.dst_w; ++x) {
            dst[x] = src[x_lut_[x]];
        }
    }
}

void FbdevVideo::render_dc_crop_rgba8888(const uint32_t *data, unsigned src_w, unsigned src_h)
{
    if (!data || !fb_ || src_w != 320 || src_h != 240 || width_ != 320 || height_ != 170) {
        return;
    }

    wait_for_vsync();

    for (unsigned y = 0; y < height_; ++y) {
        const unsigned logical_sy = static_cast<unsigned>((static_cast<uint64_t>(y) * src_h) / height_);
        const unsigned gl_sy = src_h - 1u - logical_sy;
        const uint32_t *src = data + gl_sy * src_w;
        uint16_t *dst = reinterpret_cast<uint16_t *>(fb_ + y * line_length_);
        for (unsigned x = 0; x < width_; ++x) {
            dst[x] = rgba8888_to_rgb565(src[x]);
        }
    }
}

void FbdevVideo::render_test_pattern(const char *label)
{
    if (!fb_ || width_ == 0 || height_ == 0) {
        return;
    }

    static const uint16_t colors[] = {
        0xf800, // red
        0x07e0, // green
        0x001f, // blue
        0xffe0, // yellow
        0x07ff, // cyan
        0xf81f, // magenta
        0xffff, // white
        0x0000, // black
    };
    const unsigned bars = sizeof(colors) / sizeof(colors[0]);
    uint64_t checksum = 0;
    size_t nonzero = 0;

    for (unsigned y = 0; y < height_; ++y) {
        uint16_t *dst = reinterpret_cast<uint16_t *>(fb_ + y * line_length_);
        for (unsigned x = 0; x < width_; ++x) {
            uint16_t px = colors[(static_cast<uint64_t>(x) * bars) / width_];
            if ((y / 12u) & 1u) {
                px ^= 0x39e7;
            }
            dst[x] = px;
            checksum = (checksum * 131u) + px;
            if (px) ++nonzero;
        }
    }

    std::cout << "fb0 diag: CPU test pattern"
              << (label ? " " : "") << (label ? label : "")
              << " " << width_ << "x" << height_
              << " nonzero=" << nonzero
              << " checksum=0x" << std::hex << checksum << std::dec << "\n";
}

const char *FbdevVideo::view_mode_name(ViewMode mode)
{
    switch (mode) {
    case ViewMode::Fullscreen: return "fullscreen";
    case ViewMode::Aspect4x3: return "4:3";
    case ViewMode::Aspect4x3SS: return "4:3 SS (supersampled)";
    case ViewMode::Aspect3x2: return "3:2";
    case ViewMode::Aspect3x2SS: return "3:2 SS (supersampled)";
    case ViewMode::Original: return "original (1:1 pixels)";
    }
    return "unknown";
}

void FbdevVideo::toggle_view_mode()
{
    const int next = (static_cast<int>(view_mode_) + 1) % kViewModeCount;
    set_view_mode(static_cast<ViewMode>(next));
}

void FbdevVideo::set_view_mode(ViewMode mode)
{
    view_mode_ = mode;
    clear_bars_next_frame_ = true;
    std::cout << "video view mode: " << view_mode_name(mode) << std::endl;
}

bool FbdevVideo::read_int_file(const std::string &path, int &out) const
{
    FILE *fp = fopen(path.c_str(), "r");
    if (!fp) return false;
    int value = 0;
    const bool ok = fscanf(fp, "%d", &value) == 1;
    fclose(fp);
    if (!ok) return false;
    out = value;
    return true;
}

bool FbdevVideo::write_int_file(const std::string &path, int value) const
{
    FILE *fp = fopen(path.c_str(), "w");
    if (!fp) return false;
    const bool ok = fprintf(fp, "%d\n", value) > 0;
    fclose(fp);
    return ok;
}

bool FbdevVideo::init_backlight()
{
    backlight_brightness_path_.clear();
    backlight_max_ = 0;
    backlight_cur_ = 0;

    const char *forced = std::getenv("CP0_BACKLIGHT_BRIGHTNESS_PATH");
    if (forced && forced[0]) {
        std::string p = forced;
        const std::string dir = p.substr(0, p.find_last_of('/'));
        int maxv = 0;
        int curv = 0;
        if (read_int_file(dir + "/max_brightness", maxv) && read_int_file(p, curv)) {
            backlight_brightness_path_ = p;
            backlight_max_ = maxv;
            backlight_cur_ = curv;
            apply_default_brightness_from_env();
            std::cout << "backlight: using " << backlight_brightness_path_ << "\n";
            return true;
        }
    }

    DIR *dp = opendir("/sys/class/backlight");
    if (!dp) return false;
    dirent *ent = nullptr;
    while ((ent = readdir(dp)) != nullptr) {
        if (ent->d_name[0] == '.') continue;
        std::string dir = std::string("/sys/class/backlight/") + ent->d_name;
        std::string bpath = dir + "/brightness";
        int maxv = 0;
        int curv = 0;
        if (read_int_file(dir + "/max_brightness", maxv) && read_int_file(bpath, curv)) {
            backlight_brightness_path_ = bpath;
            backlight_max_ = maxv;
            backlight_cur_ = curv;
            break;
        }
    }
    closedir(dp);

    if (!backlight_brightness_path_.empty()) {
        apply_default_brightness_from_env();
        std::cout << "backlight: using " << backlight_brightness_path_ << "\n";
        return true;
    }
    return false;
}

void FbdevVideo::apply_default_brightness_from_env()
{
    if (backlight_brightness_path_.empty() || backlight_max_ <= 0) return;

    const char *env = std::getenv("CP0_DEFAULT_BRIGHTNESS_PERCENT");
    if (!env || !env[0]) return;

    int pct = std::atoi(env);
    pct = std::clamp(pct, 0, 100);

    const int range = std::max(0, backlight_max_ - backlight_min_);
    const int target = backlight_min_ + (range * pct) / 100;

    if (!read_int_file(backlight_brightness_path_, backlight_cur_)) return;
    if (target == backlight_cur_) return;
    if (write_int_file(backlight_brightness_path_, target)) {
        backlight_cur_ = target;
    }
}

void FbdevVideo::adjust_brightness_steps(int steps)
{
    if (steps == 0 || backlight_brightness_path_.empty() || backlight_max_ <= 0) return;

    if (!read_int_file(backlight_brightness_path_, backlight_cur_)) return;

    const int quantum = std::max(1, backlight_max_ / 20); // ~5% per step
    const int next = std::clamp(backlight_cur_ + steps * quantum, backlight_min_, backlight_max_);
    if (next == backlight_cur_) return;
    if (write_int_file(backlight_brightness_path_, next)) {
        backlight_cur_ = next;
    }
}
