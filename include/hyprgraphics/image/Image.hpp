#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <span>
#include <vector>
#include <cairo/cairo.h>
#include "../cairo/CairoSurface.hpp"
#include "PixelBuffer.hpp"
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/UniquePtr.hpp>

namespace Hyprgraphics {
    enum eImageFormat : uint8_t {
        IMAGE_FORMAT_PNG,
        IMAGE_FORMAT_AVIF,
        IMAGE_FORMAT_JPEG,
        IMAGE_FORMAT_JXL,
        IMAGE_FORMAT_BMP,
        IMAGE_FORMAT_SVG,
        IMAGE_FORMAT_WEBP,
        IMAGE_FORMAT_GIF,

        IMAGE_FORMAT_ERROR,
        IMAGE_FORMAT_AUTO, // take an educated guess
    };

    struct SImageEncodeOptions {
        float quality  = 90.F;  // 0 - 100, for lossy encoding
        bool  lossless = false; // webp, jxl and avif only
    };

    struct SImageAdditionalData {
        // Extra CSS for svgs. It's a user stylesheet, so it needs !important to override the svg's own styles.
        std::optional<std::string> svgStylesheet;
    };

    struct SImageFrame {
        Hyprutils::Memory::CSharedPointer<CCairoSurface> surface;     // deprecated, use buffer
        std::chrono::milliseconds                        duration{0}; // 0 for static images
        Hyprutils::Memory::CSharedPointer<CPixelBuffer>  buffer{};
    };

    struct SImageAnimation;

    class CImage {
      public:
        CImage(const std::string& path, const Hyprutils::Math::Vector2D& size = {} /* Ignored if not svg */, const SImageAdditionalData& additionalData = {});
        // The data has to stay alive for as long as the CImage if it's animated.
        CImage(std::span<const uint8_t>, eImageFormat format = IMAGE_FORMAT_AUTO, const Hyprutils::Math::Vector2D& size = {} /* Ignored if not svg */,
               const SImageAdditionalData& additionalData = {});
        // The data has to stay alive for as long as the CImage, and anything obtained from it.
        explicit CImage(const SPixelBufferView& buffer);
        CImage(std::vector<uint8_t>&& data, const Hyprutils::Math::Vector2D& size, ePixelFormat format, size_t stride = 0 /* tightly packed */);
        explicit CImage(Hyprutils::Memory::CSharedPointer<CPixelBuffer> buffer);
        ~CImage();

        CImage(const CImage&)            = delete;
        CImage& operator=(const CImage&) = delete;

        //
        bool                                            success();
        bool                                            hasAlpha();
        std::string                                     getError();
        std::string                                     getMime();

        Hyprutils::Memory::CSharedPointer<CPixelBuffer> buffer(); // the first frame for animated images

        // Shares buffer()'s memory for ARGB8888 and XRGB8888, and is a copy otherwise.
        [[deprecated("use buffer()")]] Hyprutils::Memory::CSharedPointer<CCairoSurface> cairoSurface();

        // Animated images (gif, webp) decode their frames lazily, static images have a single frame: buffer().
        // Frames of animated images are newly allocated, and frame() moves nextFrame() to the one after it.
        size_t                                  frameCount();
        size_t                                  loopCount(); // how many times to play the animation, 0 means forever
        std::expected<SImageFrame, std::string> frame(size_t i);
        std::expected<SImageFrame, std::string> nextFrame(); // wraps around after the last frame
        void                                    rewind();

        // JPEG and BMP have no alpha, transparent pixels are blended onto black.
        // Uses cairoSurface() once it exists, as it could've been drawn on, and buffer() otherwise.
        // An existing file is overwritten, and left incomplete if encoding fails midway.
        std::expected<void, std::string>                 save(const std::string& path, eImageFormat format, const SImageEncodeOptions& options = {});
        std::expected<std::vector<uint8_t>, std::string> encode(eImageFormat format, const SImageEncodeOptions& options = {});

        static bool                                      isImageFile(const std::string& path);

      private:
        void loadPixels(const std::expected<Hyprutils::Memory::CSharedPointer<CPixelBuffer>, std::string>& pixels);

        // gif or webp, may turn out static
        std::expected<Hyprutils::Memory::CSharedPointer<CPixelBuffer>, std::string> loadAnimated(std::vector<uint8_t>&& data, eImageFormat format);
        std::expected<Hyprutils::Memory::CSharedPointer<CPixelBuffer>, std::string> loadAnimated(std::span<const uint8_t> data, eImageFormat format);

        std::string                                                                 lastError, filepath, mime;
        Hyprutils::Math::Vector2D                                                   m_svgSize;
        Hyprutils::Memory::CSharedPointer<CCairoSurface>                            pCairoSurface;
        Hyprutils::Memory::CSharedPointer<CPixelBuffer>                             m_pixels;
        bool                                                                        imageHasAlpha = true, loadSuccess = false;

        // nullptr for static images
        Hyprutils::Memory::CUniquePointer<SImageAnimation> m_animation;
    };
};
