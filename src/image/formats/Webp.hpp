#pragma once

#include "../../helpers/Memory.hpp"
#include "../utils/AnimationDecoder.hpp"
#include "../utils/EncodeSink.hpp"
#include "../utils/Pixels.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <expected>
#include <vector>

typedef struct WebPAnimDecoder WebPAnimDecoder;

namespace WEBP {
    bool                                                       isAnimated(std::span<const uint8_t>);
    std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> decode(std::span<const uint8_t>);
    std::expected<void, std::string>                           encode(const Hyprgraphics::SPixelView&, const Hyprgraphics::SImageEncodeOptions&, const Hyprgraphics::EncodeSink&);

    // Lazily decodes an animated webp, libwebp composites the frames.
    // The data is not copied, and has to outlive the decoder.
    class CAnimDecoder : public Hyprgraphics::IAnimationDecoder {
      public:
        ~CAnimDecoder() override;

        CAnimDecoder(const CAnimDecoder&)                                                         = delete;
        CAnimDecoder&                                              operator=(const CAnimDecoder&) = delete;

        static std::expected<UP<CAnimDecoder>, std::string>        create(std::span<const uint8_t> data);

        Hyprutils::Math::Vector2D                                  size() const override;
        size_t                                                     frameCount() const override;
        size_t                                                     loopCount() const override;
        std::chrono::milliseconds                                  duration(size_t frame) const override;

        std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> decode(size_t frame) override;

      private:
        CAnimDecoder() = default;

        void                                   reset();

        WebPAnimDecoder*                       m_decoder = nullptr;
        size_t                                 m_width = 0, m_height = 0;
        std::vector<std::chrono::milliseconds> m_durations;
        size_t                                 m_loops  = 0;
        uint8_t*                               m_canvas = nullptr; // owned by libwebp, holds m_next - 1
        size_t                                 m_next   = 0;
    };
};
