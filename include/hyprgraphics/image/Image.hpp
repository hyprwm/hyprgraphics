#pragma once

#include <cstdint>
#include <string>
#include <span>
#include <vector>
#include <cairo/cairo.h>
#include "../cairo/CairoSurface.hpp"
#include <hyprutils/memory/SharedPtr.hpp>

namespace Hyprgraphics {
    enum eImageFormat : uint8_t {
        IMAGE_FORMAT_PNG,
        IMAGE_FORMAT_AVIF,
        IMAGE_FORMAT_JPEG,
        IMAGE_FORMAT_JXL,
        IMAGE_FORMAT_BMP,
        IMAGE_FORMAT_SVG,
        IMAGE_FORMAT_WEBP,

        IMAGE_FORMAT_ERROR,
        IMAGE_FORMAT_AUTO, // take an educated guess
    };

    // DRM fourcc naming, little endian. Alpha is premultiplied.
    enum ePixelFormat : uint8_t {
        PIXEL_FORMAT_ARGB8888, // bytes: B G R A
        PIXEL_FORMAT_XRGB8888, // bytes: B G R X
        PIXEL_FORMAT_ABGR8888, // bytes: R G B A
        PIXEL_FORMAT_XBGR8888, // bytes: R G B X
    };

    struct SPixelBuffer {
        // Not copied: has to stay alive for as long as the CImage, and any cairoSurface() obtained from it.
        std::span<const uint8_t>  data;
        Hyprutils::Math::Vector2D size;
        size_t                    stride = 0; // in bytes, 0 means tightly packed
        ePixelFormat              format = PIXEL_FORMAT_ARGB8888;
    };

    class CImage {
      public:
        CImage(const std::string& path, const Hyprutils::Math::Vector2D& size = {} /* Ignored if not svg */);
        CImage(std::span<const uint8_t>, eImageFormat format = IMAGE_FORMAT_AUTO, const Hyprutils::Math::Vector2D& size = {} /* Ignored if not svg */);
        explicit CImage(const SPixelBuffer& buffer);
        CImage(std::vector<uint8_t>&& data, const Hyprutils::Math::Vector2D& size, ePixelFormat format, size_t stride = 0 /* tightly packed */);
        ~CImage();

        CImage(const CImage&)            = delete;
        CImage& operator=(const CImage&) = delete;

        //
        bool                                             success();
        bool                                             hasAlpha();
        std::string                                      getError();
        std::string                                      getMime();

        Hyprutils::Memory::CSharedPointer<CCairoSurface> cairoSurface();

        static bool                                      isImageFile(const std::string& path);

      private:
        void                                             loadPixels(const SPixelBuffer& buffer);

        std::string                                      lastError, filepath, mime;
        Hyprutils::Math::Vector2D                        m_svgSize;
        Hyprutils::Memory::CSharedPointer<CCairoSurface> pCairoSurface;
        SPixelBuffer                                     m_pixels;
        std::vector<uint8_t>                             m_ownedPixels;
        bool                                             imageHasAlpha = true, loadSuccess = false;
    };
};
