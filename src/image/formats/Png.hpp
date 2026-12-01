#pragma once

#include "../utils/EncodeSink.hpp"
#include "../utils/Pixels.hpp"

#include <cairo/cairo.h>
#include <string>
#include <expected>
#include <png.h>
#include <span>
#include <cstdint>

namespace PNG {
    std::expected<cairo_surface_t*, std::string> createSurfaceFromPNG(const std::string&);
    std::expected<cairo_surface_t*, std::string> createSurfaceFromPNG(const std::span<const uint8_t>);
    std::expected<void, std::string>             encode(const Hyprgraphics::SPixelView&, const Hyprgraphics::SImageEncodeOptions&, const Hyprgraphics::EncodeSink&);
};
