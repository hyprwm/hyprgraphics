#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>
#include <hyprutils/math/Vector2D.hpp>
#include <hyprutils/memory/SharedPtr.hpp>

namespace Hyprgraphics {
    // DRM fourcc naming, little endian. Alpha is premultiplied.
    enum ePixelFormat : uint8_t {
        PIXEL_FORMAT_ARGB8888, // bytes: B G R A
        PIXEL_FORMAT_XRGB8888, // bytes: B G R X
        PIXEL_FORMAT_ABGR8888, // bytes: R G B A
        PIXEL_FORMAT_XBGR8888, // bytes: R G B X
    };

    struct SPixelBufferView {
        // Not copied: has to stay alive for as long as anything made from the view.
        std::span<const uint8_t>  data;
        Hyprutils::Math::Vector2D size;
        size_t                    stride = 0; // in bytes, 0 means tightly packed
        ePixelFormat              format = PIXEL_FORMAT_ARGB8888;
    };

    using SPixelBuffer [[deprecated("use SPixelBufferView")]] = SPixelBufferView;

    class CPixelBuffer {
      public:
        // Owned, cleared to transparent black.
        static std::expected<Hyprutils::Memory::CSharedPointer<CPixelBuffer>, std::string> create(const Hyprutils::Math::Vector2D& size,
                                                                                                  ePixelFormat                     format = PIXEL_FORMAT_ARGB8888);
        // Owned, takes the data.
        static std::expected<Hyprutils::Memory::CSharedPointer<CPixelBuffer>, std::string> create(std::vector<uint8_t>&& data, const Hyprutils::Math::Vector2D& size,
                                                                                                  ePixelFormat format, size_t stride = 0 /* tightly packed */);
        // Borrowed, zero-copy: the data has to outlive the buffer, and is written to through data().
        static std::expected<Hyprutils::Memory::CSharedPointer<CPixelBuffer>, std::string> borrow(const SPixelBufferView& view);

        CPixelBuffer(const CPixelBuffer&)                        = delete;
        CPixelBuffer(CPixelBuffer&&)                             = delete;
        CPixelBuffer&             operator=(const CPixelBuffer&) = delete;
        CPixelBuffer&             operator=(CPixelBuffer&&)      = delete;

        std::span<uint8_t>        data();
        Hyprutils::Math::Vector2D size() const;
        size_t                    stride() const; // in bytes, never 0
        ePixelFormat              format() const;
        bool                      hasAlpha() const;
        bool                      borrowed() const;
        SPixelBufferView          view() const;

      private:
        CPixelBuffer() = default;

        static std::expected<Hyprutils::Memory::CSharedPointer<CPixelBuffer>, std::string> fromView(const SPixelBufferView& view);

        std::span<uint8_t>                                                                 m_data;
        Hyprutils::Math::Vector2D                                                          m_size;
        size_t                                                                             m_stride = 0;
        ePixelFormat                                                                       m_format = PIXEL_FORMAT_ARGB8888;
        std::vector<uint8_t>                                                               m_owned;
    };
};
