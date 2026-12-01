#pragma once

#include <hyprgraphics/image/Image.hpp>

#include <cstddef>
#include <cstdint>

namespace Hyprgraphics {
    constexpr size_t BYTES_PER_PIXEL = 4;

    enum eChannelOrder : uint8_t {
        CHANNEL_ORDER_RGB,
        CHANNEL_ORDER_BGR,
    };

    // a non-owning view of 32-bit, premultiplied pixels
    struct SPixelView {
        const uint8_t* data     = nullptr;
        size_t         width    = 0;
        size_t         height   = 0;
        size_t         stride   = 0;
        eChannelOrder  order    = CHANNEL_ORDER_BGR;
        bool           hasAlpha = false;

        const uint8_t* at(size_t x, size_t y) const;
    };

    bool          pixelFormatHasAlpha(ePixelFormat);
    eChannelOrder pixelFormatOrder(ePixelFormat);

    // cairo surface in the buffer's memory for BGR orders, nullptr otherwise.
    cairo_surface_t* wrapPixels(const SPixelView&);

    // newly allocated cairo surface with the pixels converted.
    cairo_surface_t* copyPixels(const SPixelView&);
};
