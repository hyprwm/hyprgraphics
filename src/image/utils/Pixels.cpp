#include "Pixels.hpp"
#include "../../helpers/Memory.hpp"

#include <algorithm>

using namespace Hyprgraphics;

static cairo_format_t cairoFormatOf(const SPixelView& view) {
    return view.hasAlpha ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24;
}

const uint8_t* Hyprgraphics::SPixelView::at(size_t x, size_t y) const {
    return data + (y * stride) + (x * BYTES_PER_PIXEL);
}

bool Hyprgraphics::pixelFormatHasAlpha(ePixelFormat format) {
    return format == PIXEL_FORMAT_ARGB8888 || format == PIXEL_FORMAT_ABGR8888;
}

eChannelOrder Hyprgraphics::pixelFormatOrder(ePixelFormat format) {
    return format == PIXEL_FORMAT_ARGB8888 || format == PIXEL_FORMAT_XRGB8888 ? CHANNEL_ORDER_BGR : CHANNEL_ORDER_RGB;
}

void Hyprgraphics::unpackPixels(const SPixelView& view, size_t x, size_t y, std::span<uint8_t> dst, size_t channels, eChannelOrder order) {
    const uint8_t* src = view.at(x, y);
    const size_t   R   = view.order == order ? 0 : 2;

    for (size_t i = 0; i + channels <= dst.size(); i += channels, src += BYTES_PER_PIXEL) {
        dst[i + 0] = src[R];
        dst[i + 1] = src[1];
        dst[i + 2] = src[2 - R];

        if (channels != 4)
            continue;

        const uint32_t ALPHA = view.hasAlpha ? src[3] : 0xFF;
        dst[i + 3]           = ALPHA;

        if (ALPHA == 0xFF)
            continue;

        for (size_t c = 0; c < 3; ++c) {
            dst[i + c] = ALPHA ? std::min((dst[i + c] * 255U + ALPHA / 2) / ALPHA, 255U) : 0;
        }
    }
}

cairo_surface_t* Hyprgraphics::wrapPixels(const SPixelView& view) {
    if (view.order != CHANNEL_ORDER_BGR)
        return nullptr;

    return cairo_image_surface_create_for_data(cc<uint8_t*>(view.data), cairoFormatOf(view), view.width, view.height, view.stride);
}

cairo_surface_t* Hyprgraphics::copyPixels(const SPixelView& view) {
    auto surface = cairo_image_surface_create(cairoFormatOf(view), view.width, view.height);

    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
        return surface;

    const auto   DATA   = cairo_image_surface_get_data(surface);
    const size_t STRIDE = cairo_image_surface_get_stride(surface);
    const size_t R      = view.order == CHANNEL_ORDER_RGB ? 0 : 2;

    for (size_t y = 0; y < view.height; ++y) {
        const uint8_t* src = view.at(0, y);
        uint8_t*       dst = DATA + (y * STRIDE);

        for (size_t x = 0; x < view.width; ++x, src += BYTES_PER_PIXEL, dst += BYTES_PER_PIXEL) {
            dst[0] = src[2 - R];
            dst[1] = src[1];
            dst[2] = src[R];
            dst[3] = view.hasAlpha ? src[3] : 0xFF;
        }
    }

    cairo_surface_mark_dirty(surface);

    return surface;
}
