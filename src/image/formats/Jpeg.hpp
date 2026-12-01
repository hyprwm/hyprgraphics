#pragma once

#include "../utils/EncodeSink.hpp"
#include "../utils/Pixels.hpp"

#include <cairo/cairo.h>
#include <string>
#include <jpeglib.h>
#include <expected>

namespace JPEG {
    std::expected<cairo_surface_t*, std::string> createSurfaceFromJPEG(const std::string&);
    std::expected<void, std::string>             encode(const Hyprgraphics::SPixelView&, const Hyprgraphics::SImageEncodeOptions&, const Hyprgraphics::EncodeSink&);
};
