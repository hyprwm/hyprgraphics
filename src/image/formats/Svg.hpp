#pragma once

#include "../utils/Pixels.hpp"

#include <cstdint>
#include <string>
#include <expected>
#include <optional>
#include <span>
#include <png.h>
#include <hyprutils/math/Vector2D.hpp>

namespace SVG {
    std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> decode(const std::string&, const Hyprutils::Math::Vector2D& size, const std::optional<std::string>& stylesheet);
    std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> decode(std::span<const uint8_t>, const Hyprutils::Math::Vector2D& size,
                                                                      const std::optional<std::string>& stylesheet);
};
