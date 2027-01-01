#pragma once

#include <hyprgraphics/image/Image.hpp>
#include "../../helpers/Memory.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace Hyprgraphics {
    constexpr size_t BYTES_PER_PIXEL = 4;

    enum eChannelOrder : uint8_t {
        CHANNEL_ORDER_RGBA,
        CHANNEL_ORDER_BGRA,
        CHANNEL_ORDER_ARGB,
        CHANNEL_ORDER_ABGR,
    };

    // native-endian ARGB32 order, same as cairo
    constexpr eChannelOrder CHANNEL_ORDER_NATIVE = std::endian::native == std::endian::little ? CHANNEL_ORDER_BGRA : CHANNEL_ORDER_ARGB;

    // a non-owning view of 32-bit, premultiplied pixels
    struct SPixelView {
        const uint8_t* data       = nullptr;
        size_t         width      = 0;
        size_t         height     = 0;
        size_t         stride     = 0;
        eChannelOrder  order      = CHANNEL_ORDER_BGRA;
        bool           hasAlpha   = false;

        const uint8_t* at(size_t x, size_t y) const;
    };

    bool          pixelFormatHasAlpha(ePixelFormat);
    eChannelOrder pixelFormatOrder(ePixelFormat);

    // unpacks dst.size() / channels pixels, starting at (x, y).
    // 4 channels: straight alpha. 3 channels: no alpha, blended onto black.
    void       unpackPixels(const SPixelView&, size_t x, size_t y, std::span<uint8_t> dst, size_t channels, eChannelOrder order);

    SPixelView viewOf(CPixelBuffer&);
    SPixelView viewOf(CCairoSurface&, bool hasAlpha); // flushes the surface

    // cairo surface in the buffer's memory for native orders, keeping the buffer alive. A copy with the channels swapped otherwise.
    cairo_surface_t* surfaceOf(const SP<CPixelBuffer>&);

    // newly allocated cairo surface with the pixels converted.
    cairo_surface_t* copyPixels(const SPixelView&);
};
