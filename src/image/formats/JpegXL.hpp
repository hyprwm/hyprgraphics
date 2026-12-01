#pragma once

#include "../utils/EncodeSink.hpp"
#include "../utils/Pixels.hpp"

#include <cairo/cairo.h>
#include <string>
#include <expected>

namespace JXL {
    std::expected<cairo_surface_t*, std::string> createSurfaceFromJXL(const std::string&);
    std::expected<void, std::string>             encode(const Hyprgraphics::SPixelView&, const Hyprgraphics::SImageEncodeOptions&, const Hyprgraphics::EncodeSink&);
};
