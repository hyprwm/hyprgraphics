#include <hyprgraphics/image/Image.hpp>
#include "../helpers/Memory.hpp"
#include "utils/AnimationDecoder.hpp"
#include "utils/EncodeSink.hpp"
#include "utils/Format.hpp"
#include "utils/Pixels.hpp"
#include "formats/Bmp.hpp"
#include "formats/Jpeg.hpp"
#ifdef JXL_FOUND
#include "formats/JpegXL.hpp"
#endif
#ifdef HEIF_FOUND
#include "formats/Avif.hpp"
#endif
#include "formats/Webp.hpp"
#include "formats/Png.hpp"
#include "formats/Svg.hpp"
#include "formats/Gif.hpp"
#include <magic.h>
#include <bit>
#include <climits>
#include <format>
#include <fstream>

using namespace Hyprgraphics;
using namespace Hyprutils::Math;
using namespace std::chrono_literals;

struct Hyprgraphics::SImageAnimation {
    std::vector<uint8_t>  ownedData; // when loaded from a file, the decoder references it
    UP<IAnimationDecoder> decoder;
    size_t                next = 0;
};

static std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream        file(path, std::ios::binary | std::ios::ate);
    std::vector<uint8_t> data(file.good() ? sc<size_t>(file.tellg()) : 0);

    file.seekg(0);
    file.read(rc<char*>(data.data()), data.size());

    return data;
}

static SPixelView viewOf(const SPixelBuffer& buffer) {
    return {
        .data     = buffer.data.data(),
        .width    = sc<size_t>(buffer.size.x),
        .height   = sc<size_t>(buffer.size.y),
        .stride   = buffer.stride,
        .order    = pixelFormatOrder(buffer.format),
        .hasAlpha = pixelFormatHasAlpha(buffer.format),
    };
}

static SPixelView viewOf(CCairoSurface& surface, bool hasAlpha) {
    cairo_surface_flush(surface.cairo());

    const auto SIZE = surface.size();

    return {
        .data     = surface.data(),
        .width    = sc<size_t>(SIZE.x),
        .height   = sc<size_t>(SIZE.y),
        .stride   = sc<size_t>(surface.stride()),
        .order    = CHANNEL_ORDER_BGR,
        .hasAlpha = hasAlpha,
    };
}

using EncodeFn = std::expected<void, std::string> (*)(const SPixelView&, const SImageEncodeOptions&, const EncodeSink&);

static std::expected<EncodeFn, std::string> encoderFor(eImageFormat format) {
    if (std::endian::native != std::endian::little)
        return std::unexpected("saving is only supported on little endian");

    switch (format) {
        case IMAGE_FORMAT_PNG: return PNG::encode;
        case IMAGE_FORMAT_JPEG: return JPEG::encode;
        case IMAGE_FORMAT_BMP: return BMP::encode;
        case IMAGE_FORMAT_WEBP: return WEBP::encode;
#ifdef JXL_FOUND
        case IMAGE_FORMAT_JXL: return JXL::encode;
#else
        case IMAGE_FORMAT_JXL: return std::unexpected("hyprgraphics compiled without JXL support");
#endif
#ifdef HEIF_FOUND
        case IMAGE_FORMAT_AVIF: return AVIF::encode;
#else
        case IMAGE_FORMAT_AVIF: return std::unexpected("hyprgraphics compiled without HEIF support");
#endif
        default: return std::unexpected("saving is not supported for this format");
    }
}

Hyprgraphics::CImage::CImage(std::span<const uint8_t> data, eImageFormat format, const Vector2D& size, const SImageAdditionalData& additionalData) {

    const auto FORMAT = format == IMAGE_FORMAT_AUTO ? formatFromStream(data) : format;

    if (FORMAT == IMAGE_FORMAT_ERROR) {
        lastError = "invalid file";
        return;
    }

    std::expected<cairo_surface_t*, std::string> CAIROSURFACE;

    switch (FORMAT) {
        case IMAGE_FORMAT_PNG: CAIROSURFACE = PNG::createSurfaceFromPNG(data); break;
#ifdef HEIF_FOUND
        case IMAGE_FORMAT_AVIF: CAIROSURFACE = AVIF::createSurfaceFromAvif(data); break;
#else
        case IMAGE_FORMAT_AVIF: lastError = "hyprgraphics compiled without HEIF support"; return;
#endif
        case IMAGE_FORMAT_SVG: CAIROSURFACE = SVG::createSurfaceFromData(data, size, additionalData.svgStylesheet); break;
        case IMAGE_FORMAT_WEBP:
        case IMAGE_FORMAT_GIF: CAIROSURFACE = loadAnimated(data, FORMAT); break;
        default: lastError = "Currently only PNG, AVIF, SVG, WEBP and GIF images are supported for embedding"; return;
    }

    if (!CAIROSURFACE) {
        lastError = CAIROSURFACE.error();
        return;
    }

    if (const auto STATUS = cairo_surface_status(*CAIROSURFACE); STATUS != CAIRO_STATUS_SUCCESS) {
        lastError = std::format("Could not create surface: {}", cairo_status_to_string(STATUS));
        return;
    }

    loadSuccess   = true;
    pCairoSurface = makeShared<CCairoSurface>(CAIROSURFACE.value());
}

Hyprgraphics::CImage::CImage(const std::string& path, const Vector2D& size, const SImageAdditionalData& additionalData) : filepath(path), m_svgSize(size) {

    const auto FORMAT = formatFromFile(path);

    if (FORMAT == IMAGE_FORMAT_ERROR) {
        lastError = "invalid file";
        return;
    }

    std::expected<cairo_surface_t*, std::string> CAIROSURFACE;

    mime = mimeOf(FORMAT);

    switch (FORMAT) {
        case IMAGE_FORMAT_PNG: CAIROSURFACE = PNG::createSurfaceFromPNG(path); break;
        case IMAGE_FORMAT_BMP: CAIROSURFACE = BMP::createSurfaceFromBMP(path); break;
#ifdef HEIF_FOUND
        case IMAGE_FORMAT_AVIF: CAIROSURFACE = AVIF::createSurfaceFromAvif(path); break;
#else
        case IMAGE_FORMAT_AVIF: lastError = "hyprgraphics compiled without HEIF support"; return;
#endif
#ifdef JXL_FOUND
        case IMAGE_FORMAT_JXL: CAIROSURFACE = JXL::createSurfaceFromJXL(path); break;
#else
        case IMAGE_FORMAT_JXL: lastError = "hyprgraphics compiled without JXL support"; return;
#endif
        case IMAGE_FORMAT_JPEG: CAIROSURFACE = JPEG::createSurfaceFromJPEG(path); break;
        case IMAGE_FORMAT_SVG: CAIROSURFACE = SVG::createSurfaceFromSVG(path, size, additionalData.svgStylesheet); break;
        case IMAGE_FORMAT_WEBP:
        case IMAGE_FORMAT_GIF: CAIROSURFACE = loadAnimated(readFile(path), FORMAT); break;
        default: lastError = "internal error"; return;
    }

    if (!CAIROSURFACE) {
        lastError = CAIROSURFACE.error();
        return;
    }

    if (const auto STATUS = cairo_surface_status(*CAIROSURFACE); STATUS != CAIRO_STATUS_SUCCESS) {
        lastError = std::format("Could not create surface: {}", cairo_status_to_string(STATUS));
        return;
    }

    imageHasAlpha = FORMAT != IMAGE_FORMAT_JPEG && FORMAT != IMAGE_FORMAT_BMP;
    loadSuccess   = true;
    pCairoSurface = makeShared<CCairoSurface>(CAIROSURFACE.value());
}

Hyprgraphics::CImage::CImage(const SPixelBuffer& buffer) {
    loadPixels(buffer);
}

Hyprgraphics::CImage::CImage(std::vector<uint8_t>&& data, const Vector2D& size, ePixelFormat format, size_t stride) : m_ownedPixels(std::move(data)) {
    loadPixels({.data = m_ownedPixels, .size = size, .stride = stride, .format = format});

    if (!pCairoSurface)
        return;

    // the surface can outlive us, so it has to own the pixels.
    static cairo_user_data_key_t key;
    auto*                        owned = new std::vector<uint8_t>(std::move(m_ownedPixels));

    cairo_surface_set_user_data(pCairoSurface->cairo(), &key, owned, [](void* data) { delete sc<std::vector<uint8_t>*>(data); });
}

void Hyprgraphics::CImage::loadPixels(const SPixelBuffer& buffer) {
    constexpr double MAX_SIZE = INT_MAX / BYTES_PER_PIXEL;

    if (std::endian::native != std::endian::little) {
        lastError = "raw pixels are only supported on little endian";
        return;
    }

    if (!(buffer.size.x >= 1 && buffer.size.y >= 1 && buffer.size.x <= MAX_SIZE && buffer.size.y <= MAX_SIZE)) {
        lastError = "invalid pixel buffer size";
        return;
    }

    const size_t WIDTH     = buffer.size.x;
    const size_t HEIGHT    = buffer.size.y;
    const size_t ROW_BYTES = WIDTH * BYTES_PER_PIXEL;

    m_pixels        = buffer;
    m_pixels.stride = buffer.stride ? buffer.stride : ROW_BYTES;

    if (m_pixels.stride < ROW_BYTES || m_pixels.stride > INT_MAX || m_pixels.stride % BYTES_PER_PIXEL != 0) {
        lastError = "invalid pixel buffer stride";
        return;
    }

    if (buffer.data.size() < (m_pixels.stride * (HEIGHT - 1)) + ROW_BYTES) {
        lastError = "pixel buffer is too small for its size and stride";
        return;
    }

    if (rc<uintptr_t>(buffer.data.data()) % BYTES_PER_PIXEL != 0) {
        lastError = "pixel buffer is not aligned to 4 bytes";
        return;
    }

    imageHasAlpha = pixelFormatHasAlpha(buffer.format);

    if (auto* surface = wrapPixels(viewOf(m_pixels)); surface) {
        pCairoSurface = makeShared<CCairoSurface>(surface);

        if (const auto STATUS = cairo_surface_status(surface); STATUS != CAIRO_STATUS_SUCCESS) {
            lastError = std::format("Could not create surface: {}", cairo_status_to_string(STATUS));
            pCairoSurface.reset();
            return;
        }
    }

    loadSuccess = true;
}

static std::expected<UP<IAnimationDecoder>, std::string> createDecoder(std::span<const uint8_t> data, eImageFormat format) {
    if (format == IMAGE_FORMAT_WEBP)
        return WEBP::CAnimDecoder::create(data);

    return GIF::CDecoder::create(data);
}

std::expected<cairo_surface_t*, std::string> Hyprgraphics::CImage::loadAnimated(std::vector<uint8_t>&& data, eImageFormat format) {
    m_animation            = makeUnique<SImageAnimation>();
    m_animation->ownedData = std::move(data);

    return loadAnimated(m_animation->ownedData, format);
}

std::expected<cairo_surface_t*, std::string> Hyprgraphics::CImage::loadAnimated(std::span<const uint8_t> data, eImageFormat format) {
    // static webps keep using the regular decoder, which also works on big endian
    if (format == IMAGE_FORMAT_WEBP && !WEBP::isAnimated(data)) {
        auto surface = WEBP::createSurfaceFromWEBP(data);

        // data might be owned by the animation
        m_animation.reset();

        return surface;
    }

    auto decoder = createDecoder(data, format);
    if (!decoder) {
        m_animation.reset();
        return std::unexpected(decoder.error());
    }

    auto first = (*decoder)->decode(0);

    // a single frame is just a static image
    if (!first || (*decoder)->frameCount() == 1) {
        m_animation.reset();
        return first;
    }

    if (!m_animation)
        m_animation = makeUnique<SImageAnimation>();

    m_animation->decoder = std::move(*decoder);

    return first;
}

Hyprgraphics::CImage::~CImage() {
    ;
}

bool Hyprgraphics::CImage::success() {
    return loadSuccess;
}

bool Hyprgraphics::CImage::hasAlpha() {
    return imageHasAlpha;
}

std::string Hyprgraphics::CImage::getError() {
    return lastError;
}

Hyprutils::Memory::CSharedPointer<CCairoSurface> Hyprgraphics::CImage::cairoSurface() {
    // RGB orders have no cairo equivalent, convert on demand
    if (!pCairoSurface && loadSuccess) {
        auto surface = makeShared<CCairoSurface>(copyPixels(viewOf(m_pixels)));

        if (const auto STATUS = surface->status(); STATUS != CAIRO_STATUS_SUCCESS)
            lastError = std::format("Could not create surface: {}", cairo_status_to_string(sc<cairo_status_t>(STATUS)));
        else
            pCairoSurface = surface;
    }

    return pCairoSurface;
}

std::string Hyprgraphics::CImage::getMime() {
    return mime;
}

std::expected<void, std::string> Hyprgraphics::CImage::save(const std::string& path, eImageFormat format, const SImageEncodeOptions& options) {
    // check before truncating the file
    if (!loadSuccess)
        return std::unexpected("image is not loaded");

    const auto ENCODER = encoderFor(format);
    if (!ENCODER)
        return std::unexpected(ENCODER.error());

    // prefer the surface, it could've been drawn on
    const auto    VIEW = pCairoSurface ? viewOf(*pCairoSurface, imageHasAlpha) : viewOf(m_pixels);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.good())
        return std::unexpected("couldn't open file for writing");

    const auto RESULT = (*ENCODER)(VIEW, options, [&file](std::span<const uint8_t> data) {
        file.write(rc<const char*>(data.data()), data.size());
        return file.good();
    });

    if (!RESULT)
        return RESULT;

    file.close();
    if (!file.good())
        return std::unexpected("failed to write file");

    return {};
}

std::expected<std::vector<uint8_t>, std::string> Hyprgraphics::CImage::encode(eImageFormat format, const SImageEncodeOptions& options) {
    if (!loadSuccess)
        return std::unexpected("image is not loaded");

    const auto ENCODER = encoderFor(format);
    if (!ENCODER)
        return std::unexpected(ENCODER.error());

    const auto           VIEW = pCairoSurface ? viewOf(*pCairoSurface, imageHasAlpha) : viewOf(m_pixels);
    std::vector<uint8_t> result;

    const auto           RESULT = (*ENCODER)(VIEW, options, [&result](std::span<const uint8_t> data) {
        result.append_range(data);
        return true;
    });

    if (!RESULT)
        return std::unexpected(RESULT.error());

    return result;
}

size_t Hyprgraphics::CImage::frameCount() {
    return m_animation ? m_animation->decoder->frameCount() : 1;
}

size_t Hyprgraphics::CImage::loopCount() {
    return m_animation ? m_animation->decoder->loopCount() : 1;
}

std::expected<SImageFrame, std::string> Hyprgraphics::CImage::frame(size_t i) {
    if (!loadSuccess)
        return std::unexpected("image is not loaded");

    if (!m_animation) {
        if (i != 0)
            return std::unexpected("frame out of range");

        return SImageFrame{.surface = cairoSurface(), .duration = 0ms};
    }

    const auto SURFACE = m_animation->decoder->decode(i);
    if (!SURFACE)
        return std::unexpected(SURFACE.error());

    m_animation->next = (i + 1) % frameCount();

    return SImageFrame{.surface = makeShared<CCairoSurface>(*SURFACE), .duration = m_animation->decoder->duration(i)};
}

std::expected<SImageFrame, std::string> Hyprgraphics::CImage::nextFrame() {
    return frame(m_animation ? m_animation->next : 0);
}

void Hyprgraphics::CImage::rewind() {
    if (m_animation)
        m_animation->next = 0;
}

bool Hyprgraphics::CImage::isImageFile(const std::string& path) {
    return formatFromFile(path) != IMAGE_FORMAT_ERROR;
}
