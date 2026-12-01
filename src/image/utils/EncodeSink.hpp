#pragma once

#include <cstdint>
#include <functional>
#include <span>

namespace Hyprgraphics {
    // receives encoded bytes in order, returns false to abort encoding
    using EncodeSink = std::function<bool(std::span<const uint8_t>)>;
};
