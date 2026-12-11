#pragma once

#include "../utils/EncodeSink.hpp"
#include "../utils/Pixels.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <expected>

namespace AVIF {
    std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> decode(const std::string&);
    std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> decode(const std::span<const uint8_t>);
    std::expected<void, std::string>                           encode(const Hyprgraphics::SPixelView&, const Hyprgraphics::SImageEncodeOptions&, const Hyprgraphics::EncodeSink&);
};
