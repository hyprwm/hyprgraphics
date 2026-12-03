#pragma once

#include <string>
#include <span>
#include <hyprutils/math/Vector2D.hpp>
#include "./AsyncResource.hpp"
#include "../../color/Color.hpp"
#include "../../image/Image.hpp"

#include <optional>
#include <span>

namespace Hyprgraphics {
    class CImageResource : public IAsyncResource {
      public:
        enum eTextAlignmentMode : uint8_t {
            TEXT_ALIGN_LEFT = 0,
            TEXT_ALIGN_CENTER,
            TEXT_ALIGN_RIGHT,
        };

        CImageResource(const std::string& path);
        CImageResource(const std::string& svg, const Hyprutils::Math::Vector2D& size, const SImageAdditionalData& additionalData = {});
        CImageResource(const std::span<const uint8_t>& data, const Hyprutils::Math::Vector2D& size = {} /* unused if not svg */, const SImageAdditionalData& additionalData = {});
        virtual ~CImageResource() = default;

        virtual void render();

        // Available after finished, e.g. to play animated images. Not thread safe, use it from one thread at a time.
        // When loaded from data, the data has to outlive the image.
        Hyprutils::Memory::CSharedPointer<CImage> image();

      private:
        Hyprutils::Memory::CSharedPointer<CImage> m_image;
        std::string                               m_path;
        Hyprutils::Math::Vector2D                 m_svgSize;
        std::span<const uint8_t>                  m_data;
        SImageAdditionalData                      m_additionalData;
    };
};
