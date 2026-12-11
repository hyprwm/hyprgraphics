#pragma once

#include "../../helpers/Memory.hpp"

#include <hyprgraphics/image/PixelBuffer.hpp>
#include <hyprutils/math/Vector2D.hpp>

#include <chrono>
#include <expected>
#include <string>

namespace Hyprgraphics {
    // Lazily decodes the frames of an animated image.
    class IAnimationDecoder {
      public:
        virtual ~IAnimationDecoder() = default;

        virtual Hyprutils::Math::Vector2D size() const                 = 0;
        virtual size_t                    frameCount() const           = 0;
        virtual size_t                    loopCount() const            = 0; // 0 means forever
        virtual std::chrono::milliseconds duration(size_t frame) const = 0;

        // newly allocated buffer with the frame composited. Cheap for the next frame, replays from the start when going back.
        virtual std::expected<SP<CPixelBuffer>, std::string> decode(size_t frame) = 0;
    };
};
