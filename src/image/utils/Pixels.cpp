#include "Pixels.hpp"
#include "../../helpers/Memory.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

using namespace Hyprgraphics;

namespace {
    struct SChannelIndex {
        size_t r;
        size_t g;
        size_t b;
        size_t a;
    };

    // offset for each channel depending on channel order
    constexpr auto CHANNEL_INDEX_LOOKUP = []() consteval {
        std::array<SChannelIndex, 4> idx{};

        idx[CHANNEL_ORDER_RGBA] = {.r=0, .g=1, .b=2, .a=3};
        idx[CHANNEL_ORDER_BGRA] = {.r=2, .g=1, .b=0, .a=3};
        idx[CHANNEL_ORDER_ARGB] = {.r=1, .g=2, .b=3, .a=0};
        idx[CHANNEL_ORDER_ABGR] = {.r=3, .g=2, .b=1, .a=0};

        return idx;
    }();

    // same as CHANNEL_INDEX_LOOKUP but for 3-channel pixels
    constexpr auto CHANNEL_INDEX_LOOKUP_3 = []() consteval {
        std::array<SChannelIndex, 4> idx{CHANNEL_INDEX_LOOKUP};

        idx[CHANNEL_ORDER_ARGB] = idx[CHANNEL_ORDER_RGBA];
        idx[CHANNEL_ORDER_ABGR] = idx[CHANNEL_ORDER_BGRA];

        return idx;
    }();
}

static cairo_format_t cairoFormatOf(const SPixelView& view) {
    return view.hasAlpha ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24;
}

const uint8_t* Hyprgraphics::SPixelView::at(size_t x, size_t y) const {
    return data + (y * stride) + (x * BYTES_PER_PIXEL);
}

bool Hyprgraphics::pixelFormatHasAlpha(ePixelFormat format) {
    return format == PIXEL_FORMAT_ARGB8888 || format == PIXEL_FORMAT_ABGR8888 || format == PIXEL_FORMAT_RGBA8888 || format == PIXEL_FORMAT_BGRA8888;
}

eChannelOrder Hyprgraphics::pixelFormatOrder(ePixelFormat format) {
    switch (format) {
        case PIXEL_FORMAT_ARGB8888:
        case PIXEL_FORMAT_XRGB8888:
            return CHANNEL_ORDER_BGRA;

        case PIXEL_FORMAT_ABGR8888:
        case PIXEL_FORMAT_XBGR8888:
            return CHANNEL_ORDER_RGBA;

        case PIXEL_FORMAT_BGRA8888:
        case PIXEL_FORMAT_BGRX8888:
            return CHANNEL_ORDER_ARGB;

        case PIXEL_FORMAT_RGBA8888:
        case PIXEL_FORMAT_RGBX8888:
            return CHANNEL_ORDER_ABGR;
    }

    std::unreachable();
}

void Hyprgraphics::unpackPixels(const SPixelView& view, size_t x, size_t y, std::span<uint8_t> dst, size_t channels, eChannelOrder order) {
    const uint8_t* src = view.at(x, y);

    const SChannelIndex& SRC_IDX = CHANNEL_INDEX_LOOKUP[view.order];
    const SChannelIndex& DST_IDX = (channels == 4 ? CHANNEL_INDEX_LOOKUP : CHANNEL_INDEX_LOOKUP_3)[order];

    for (size_t i = 0; i + channels <= dst.size(); i += channels, src += BYTES_PER_PIXEL) {
        dst[i + DST_IDX.r] = src[SRC_IDX.r];
        dst[i + DST_IDX.g] = src[SRC_IDX.g];
        dst[i + DST_IDX.b] = src[SRC_IDX.b];

        if (channels != 4)
            continue;

        const uint32_t ALPHA = view.hasAlpha ? src[SRC_IDX.a] : 0xFF;
        dst[i + DST_IDX.a]   = ALPHA;

        if (ALPHA == 0xFF)
            continue;

        dst[i + DST_IDX.r] = ALPHA ? std::min((dst[i + DST_IDX.r] * 255U + ALPHA / 2) / ALPHA, 255U) : 0;
        dst[i + DST_IDX.g] = ALPHA ? std::min((dst[i + DST_IDX.g] * 255U + ALPHA / 2) / ALPHA, 255U) : 0;
        dst[i + DST_IDX.b] = ALPHA ? std::min((dst[i + DST_IDX.b] * 255U + ALPHA / 2) / ALPHA, 255U) : 0;
    }
}

SPixelView Hyprgraphics::viewOf(CPixelBuffer& buffer) {
    return {
        .data     = buffer.data().data(),
        .width    = sc<size_t>(buffer.size().x),
        .height   = sc<size_t>(buffer.size().y),
        .stride   = buffer.stride(),
        .order    = pixelFormatOrder(buffer.format()),
        .hasAlpha = buffer.hasAlpha(),
    };
}

SPixelView Hyprgraphics::viewOf(CCairoSurface& surface, bool hasAlpha) {
    cairo_surface_flush(surface.cairo());

    const auto SIZE = surface.size();

    return {
        .data     = surface.data(),
        .width    = sc<size_t>(SIZE.x),
        .height   = sc<size_t>(SIZE.y),
        .stride   = sc<size_t>(surface.stride()),
        .order    = CHANNEL_ORDER_NATIVE,
        .hasAlpha = hasAlpha,
    };
}

cairo_surface_t* Hyprgraphics::surfaceOf(const SP<CPixelBuffer>& buffer) {
    const auto VIEW = viewOf(*buffer);

    if (VIEW.order != CHANNEL_ORDER_NATIVE)
        return copyPixels(VIEW);

    auto* surface = cairo_image_surface_create_for_data(cc<uint8_t*>(VIEW.data), cairoFormatOf(VIEW), VIEW.width, VIEW.height, VIEW.stride);

    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        return surface;

    static cairo_user_data_key_t key;
    auto*                        owner = new SP<CPixelBuffer>(buffer);

    if (cairo_surface_set_user_data(surface, &key, owner, [](void* data) { delete sc<SP<CPixelBuffer>*>(data); }) != CAIRO_STATUS_SUCCESS) {
        delete owner;
        cairo_surface_destroy(surface);
        return copyPixels(VIEW);
    }

    return surface;
}

cairo_surface_t* Hyprgraphics::copyPixels(const SPixelView& view) {
    auto surface = cairo_image_surface_create(cairoFormatOf(view), view.width, view.height);

    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        return surface;

    const auto   DATA   = cairo_image_surface_get_data(surface);
    const size_t STRIDE = cairo_image_surface_get_stride(surface);

    for (size_t y = 0; y < view.height; ++y) {
        const uint8_t* src = view.at(0, y);
        uint8_t*       dst = DATA + (y * STRIDE);

        const auto &SRC_IDX = CHANNEL_INDEX_LOOKUP[view.order];
        const auto &DST_IDX = CHANNEL_INDEX_LOOKUP[CHANNEL_ORDER_NATIVE];
        for (size_t x = 0; x < view.width; ++x, src += BYTES_PER_PIXEL, dst += BYTES_PER_PIXEL) {
            dst[DST_IDX.r] = src[SRC_IDX.r];
            dst[DST_IDX.g] = src[SRC_IDX.g];
            dst[DST_IDX.b] = src[SRC_IDX.b];
            dst[DST_IDX.a] = view.hasAlpha ? src[SRC_IDX.a] : 0xFF;
        }
    }

    cairo_surface_mark_dirty(surface);

    return surface;
}
