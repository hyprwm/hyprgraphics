#pragma once

#include "../utils/EncodeSink.hpp"
#include "../utils/Pixels.hpp"

#include <string>
#include <jpeglib.h>
#include <expected>

namespace JPEG {
    std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> decode(const std::string&);
    std::expected<void, std::string>                           encode(const Hyprgraphics::SPixelView&, const Hyprgraphics::SImageEncodeOptions&, const Hyprgraphics::EncodeSink&);
};
