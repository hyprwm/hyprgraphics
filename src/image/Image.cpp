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

// prefer the surface, it could've been drawn on
static SPixelView encodableView(const SP<CCairoSurface>& surface, CPixelBuffer& pixels, bool hasAlpha) {
    if (surface)
        return viewOf(*surface, hasAlpha);

    auto view     = viewOf(pixels);
    view.hasAlpha = hasAlpha;

    return view;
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

    std::expected<SP<CPixelBuffer>, std::string> PIXELS;

    mime = mimeOf(FORMAT);

    switch (FORMAT) {
        case IMAGE_FORMAT_PNG: PIXELS = PNG::decode(data); break;
        case IMAGE_FORMAT_JPEG: PIXELS = JPEG::decode(data); break;
#ifdef JXL_FOUND
        case IMAGE_FORMAT_JXL: PIXELS = JXL::decode(data); break;
#else
        case IMAGE_FORMAT_JXL: lastError = "hyprgraphics compiled without JXL support"; return;
#endif
#ifdef HEIF_FOUND
        case IMAGE_FORMAT_AVIF: PIXELS = AVIF::decode(data); break;
#else
        case IMAGE_FORMAT_AVIF: lastError = "hyprgraphics compiled without HEIF support"; return;
#endif
        case IMAGE_FORMAT_SVG: PIXELS = SVG::decode(data, size, additionalData.svgStylesheet); break;
        case IMAGE_FORMAT_WEBP:
        case IMAGE_FORMAT_GIF: PIXELS = loadAnimated(data, FORMAT); break;
        default: lastError = "Currently only PNG, JPEG, JXL, AVIF, SVG, WEBP and GIF images are supported for embedding"; return;
    }

    loadPixels(PIXELS);

    // decoded as opaque ARGB8888
    if (FORMAT == IMAGE_FORMAT_JPEG)
        imageHasAlpha = false;
}

Hyprgraphics::CImage::CImage(const std::string& path, const Vector2D& size, const SImageAdditionalData& additionalData) : filepath(path), m_svgSize(size) {

    const auto FORMAT = formatFromFile(path);

    if (FORMAT == IMAGE_FORMAT_ERROR) {
        lastError = "invalid file";
        return;
    }

    std::expected<SP<CPixelBuffer>, std::string> PIXELS;

    mime = mimeOf(FORMAT);

    switch (FORMAT) {
        case IMAGE_FORMAT_PNG: PIXELS = PNG::decode(path); break;
        case IMAGE_FORMAT_BMP: PIXELS = BMP::decode(path); break;
#ifdef HEIF_FOUND
        case IMAGE_FORMAT_AVIF: PIXELS = AVIF::decode(path); break;
#else
        case IMAGE_FORMAT_AVIF: lastError = "hyprgraphics compiled without HEIF support"; return;
#endif
#ifdef JXL_FOUND
        case IMAGE_FORMAT_JXL: PIXELS = JXL::decode(path); break;
#else
        case IMAGE_FORMAT_JXL: lastError = "hyprgraphics compiled without JXL support"; return;
#endif
        case IMAGE_FORMAT_JPEG: PIXELS = JPEG::decode(path); break;
        case IMAGE_FORMAT_SVG: PIXELS = SVG::decode(path, size, additionalData.svgStylesheet); break;
        case IMAGE_FORMAT_WEBP:
        case IMAGE_FORMAT_GIF: PIXELS = loadAnimated(readFile(path), FORMAT); break;
        default: lastError = "internal error"; return;
    }

    loadPixels(PIXELS);

    // decoded as opaque ARGB8888
    if (FORMAT == IMAGE_FORMAT_JPEG || FORMAT == IMAGE_FORMAT_BMP)
        imageHasAlpha = false;
}

Hyprgraphics::CImage::CImage(const SPixelBufferView& buffer) {
    loadPixels(CPixelBuffer::borrow(buffer));
}

Hyprgraphics::CImage::CImage(std::vector<uint8_t>&& data, const Vector2D& size, ePixelFormat format, size_t stride) {
    loadPixels(CPixelBuffer::create(std::move(data), size, format, stride));
}

Hyprgraphics::CImage::CImage(SP<CPixelBuffer> buffer) {
    if (!buffer) {
        lastError = "pixel buffer is null";
        return;
    }

    loadPixels(buffer);
}

void Hyprgraphics::CImage::loadPixels(const std::expected<SP<CPixelBuffer>, std::string>& pixels) {
    if (!pixels) {
        lastError = pixels.error();
        return;
    }

    m_pixels      = *pixels;
    imageHasAlpha = m_pixels->hasAlpha();
    loadSuccess   = true;
}

static std::expected<UP<IAnimationDecoder>, std::string> createDecoder(std::span<const uint8_t> data, eImageFormat format) {
    if (format == IMAGE_FORMAT_WEBP)
        return WEBP::CAnimDecoder::create(data);

    return GIF::CDecoder::create(data);
}

std::expected<SP<CPixelBuffer>, std::string> Hyprgraphics::CImage::loadAnimated(std::vector<uint8_t>&& data, eImageFormat format) {
    m_animation            = makeUnique<SImageAnimation>();
    m_animation->ownedData = std::move(data);

    return loadAnimated(m_animation->ownedData, format);
}

std::expected<SP<CPixelBuffer>, std::string> Hyprgraphics::CImage::loadAnimated(std::span<const uint8_t> data, eImageFormat format) {
    // static webps don't need the animation decoder
    if (format == IMAGE_FORMAT_WEBP && !WEBP::isAnimated(data)) {
        auto pixels = WEBP::decode(data);

        // data might be owned by the animation
        m_animation.reset();

        return pixels;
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

SP<CPixelBuffer> Hyprgraphics::CImage::buffer() {
    return m_pixels;
}

Hyprutils::Memory::CSharedPointer<CCairoSurface> Hyprgraphics::CImage::cairoSurface() {
    if (!pCairoSurface && loadSuccess) {
        auto surface = makeShared<CCairoSurface>(surfaceOf(m_pixels));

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

    const auto    VIEW = encodableView(pCairoSurface, *m_pixels, imageHasAlpha);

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

    const auto           VIEW = encodableView(pCairoSurface, *m_pixels, imageHasAlpha);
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

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        return SImageFrame{.surface = cairoSurface(), .duration = 0ms, .buffer = m_pixels};
#pragma GCC diagnostic pop
    }

    const auto PIXELS = m_animation->decoder->decode(i);
    if (!PIXELS)
        return std::unexpected(PIXELS.error());

    m_animation->next = (i + 1) % frameCount();

    return SImageFrame{.surface = makeShared<CCairoSurface>(surfaceOf(*PIXELS)), .duration = m_animation->decoder->duration(i), .buffer = *PIXELS};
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
