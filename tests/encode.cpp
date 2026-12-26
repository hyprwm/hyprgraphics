#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <print>
#include <string>
#include <vector>
#include <hyprgraphics/image/Image.hpp>
#include <hyprutils/memory/Casts.hpp>
#include "shared.hpp"

// still covers the deprecated cairo surfaces
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

using namespace Hyprgraphics;
using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;

struct SPixel {
    uint8_t r = 0, g = 0, b = 0, a = 0;
};

struct SChannelIndex {
    size_t r = 0, g = 0, b = 0, a = 0;

    static constexpr SChannelIndex forFormat(ePixelFormat format) {
        switch (format) {
            case PIXEL_FORMAT_ARGB8888:
            case PIXEL_FORMAT_XRGB8888:
                // B G R A
                return {
                    .r = 2,
                    .g = 1,
                    .b = 0,
                    .a = 3,
                };

            case PIXEL_FORMAT_ABGR8888:
            case PIXEL_FORMAT_XBGR8888:
                // R G B A
                return {
                    .r = 0,
                    .g = 1,
                    .b = 2,
                    .a = 3,
                };

            case PIXEL_FORMAT_RGBA8888:
            case PIXEL_FORMAT_RGBX8888:
                // A B G R
                return {
                    .r = 3,
                    .g = 2,
                    .b = 1,
                    .a = 0,
                };

            case PIXEL_FORMAT_BGRA8888:
            case PIXEL_FORMAT_BGRX8888:
                // A R G B
                return {
                    .r = 1,
                    .g = 2,
                    .b = 3,
                    .a = 0,
                };
        }
        std::unreachable();
    }
};

struct SFormat {
    eImageFormat format;
    std::string  name;
    bool         alpha = true, lossless = true;
};

static const std::vector<SFormat> FORMATS = {
    {IMAGE_FORMAT_PNG, "png"},   {IMAGE_FORMAT_JPEG, "jpg", false, false}, {IMAGE_FORMAT_BMP, "bmp", false}, {IMAGE_FORMAT_WEBP, "webp"},
#ifdef JXL_FOUND
    {IMAGE_FORMAT_JXL, "jxl"},
#endif
#ifdef HEIF_FOUND
    {IMAGE_FORMAT_AVIF, "avif"},
#endif
};

static bool formatHasAlpha(ePixelFormat format) {
    return format == PIXEL_FORMAT_ARGB8888 || format == PIXEL_FORMAT_ABGR8888;
}

// a smooth premultiplied gradient, so that lossy formats stay close
static SPixel pixelAt(size_t x, size_t y, const Vector2D& size, bool alpha) {
    const double X = x / size.x, Y = y / size.y;
    const double A = alpha ? std::round(Y * 255.0) : 255.0;

    return {sc<uint8_t>(X * A), sc<uint8_t>(Y * A), sc<uint8_t>((1.0 - X) * A), sc<uint8_t>(A)};
}

// cairo ARGB32 is a native endian uint32
static SPixel surfacePixelAt(const CSharedPointer<CCairoSurface> &surface, size_t x, size_t y) {
    uint8_t* px = surface->data() + (y * surface->stride()) + (x * 4);
    uint32_t v = 0;
    std::memcpy(&v, px, sizeof(v));
    return {sc<uint8_t>(v >> 16), sc<uint8_t>(v >> 8), sc<uint8_t>(v), sc<uint8_t>(v >> 24)};
}

static SPixel bufferPixelAt(const CSharedPointer<CPixelBuffer>& buffer, size_t x, size_t y) {
    const uint8_t *px = buffer->data().data() + (y * buffer->stride()) + (x * 4);

    const auto IDX = SChannelIndex::forFormat(buffer->format());
    return {
        .r = px[IDX.r],
        .g = px[IDX.g],
        .b = px[IDX.b],
        .a = px[IDX.a],
    };
}

static std::vector<uint8_t> makePixels(const Vector2D& size, size_t stride, ePixelFormat format) {
    const bool           ALPHA = formatHasAlpha(format);
    const SChannelIndex  IDX   = SChannelIndex::forFormat(format);
    std::vector<uint8_t> data(stride * sc<size_t>(size.y), 0xAB);

    for (size_t y = 0; y < size.y; ++y) {
        for (size_t x = 0; x < size.x; ++x) {
            const auto PIXEL = pixelAt(x, y, size, ALPHA);
            uint8_t*   dst   = data.data() + (y * stride) + (x * 4);

            dst[IDX.r] = PIXEL.r;
            dst[IDX.g] = PIXEL.g;
            dst[IDX.b] = PIXEL.b;
            dst[IDX.a] = ALPHA ? PIXEL.a : sc<uint8_t>(x * 7); // junk
        }
    }

    return data;
}

struct SError {
    int    max  = 0;
    double mean = 0;
};

static std::optional<SError> errorOf(CImage& image, const Vector2D& size, bool sourceAlpha, bool keepsAlpha) {
    if (!image.success() || image.buffer()->size() != size) {
        std::println("couldn't load: {}", image.getError());
        return std::nullopt;
    }

    auto   buffer = image.buffer();

    SError error;

    for (size_t y = 0; y < size.y; ++y) {
        for (size_t x = 0; x < size.x; ++x) {
            const auto     EXPECTED = pixelAt(x, y, size, sourceAlpha);
            const auto     PX       = bufferPixelAt(buffer, x, y);

            for (const int diff : {PX.r - EXPECTED.r, PX.g - EXPECTED.g, PX.b - EXPECTED.b, PX.a - (keepsAlpha ? EXPECTED.a : 0xFF)}) {
                error.max = std::max(error.max, std::abs(diff));
                error.mean += std::abs(diff) / (size.x * size.y * 4);
            }
        }
    }

    return error;
}

static bool roundTrip(const SFormat& format, ePixelFormat pixelFormat, const Vector2D& size, bool lossless) {
    const std::string PATH   = "./test_output/encode." + format.name;
    const size_t      STRIDE = (size.x * 4) + 12;
    const bool        ALPHA  = formatHasAlpha(pixelFormat);
    const auto        DATA   = makePixels(size, STRIDE, pixelFormat);

    CImage            image({.data = DATA, .size = size, .stride = STRIDE, .format = pixelFormat});

    const auto        SAVED   = image.save(PATH, format.format, {.lossless = lossless});
    const auto        ENCODED = image.encode(format.format, {.lossless = lossless});

    if (!SAVED || !ENCODED) {
        std::println("{}: {}", format.name, !SAVED ? SAVED.error() : ENCODED.error());
        return false;
    }

    if (std::filesystem::file_size(PATH) != ENCODED->size())
        return false;

    CImage     loaded(PATH);
    const auto ERROR = errorOf(loaded, size, ALPHA, format.alpha);

    if (!ERROR)
        return false;

    std::println("max error {}, mean {:.2f}", ERROR->max, ERROR->mean);

    if (!lossless || !format.lossless)
        return ERROR->mean < 3;

    // premultiplying isn't exactly reversible
    return ERROR->max <= (ALPHA ? 2 : 0);
}

static bool encodesAtQuality(eImageFormat format, float quality) {
    const auto PIXELS = makePixels({67, 45}, 268, PIXEL_FORMAT_ARGB8888);

    return CImage({.data = PIXELS, .size = {67, 45}}).encode(format, {.quality = quality}).has_value();
}

static bool loadsRaw(const SPixelBufferView& buffer) {
    return CImage(buffer).success();
}

static bool ownedSurfaceOutlivesImage(ePixelFormat format) {
    const Vector2D SIZE = {16, 16};

    auto           surface = CImage(makePixels(SIZE, 64, format), SIZE, format).cairoSurface();
    if (!surface)
        return false;

    const auto EXPECTED = pixelAt(15, 15, SIZE, true);
    const auto PX       = surfacePixelAt(surface, 15, 15);
    return PX.r == EXPECTED.r && PX.g == EXPECTED.g && PX.b == EXPECTED.b && PX.a == EXPECTED.a;
}

// borrowed pixels are shared with the caller and cairo, both ways
static bool borrowedPixelsAreShared() {
    std::vector<uint8_t> data(8 * 8 * 4);
    CImage               image({.data = data, .size = {8, 8}});

    if (!image.success() || image.buffer()->data().data() != data.data())
        return false;

    image.buffer()->data()[0] = 0xFF;
    if (data[0] != 0xFF)
        return false;

    auto surface = image.cairoSurface();
    if (surface->data() != data.data())
        return false;

    const auto CAIRO = cairo_create(surface->cairo());
    cairo_set_source_rgba(CAIRO, 1, 0, 0, 1);
    cairo_paint(CAIRO);
    cairo_destroy(CAIRO);
    cairo_surface_flush(surface->cairo());

    return *reinterpret_cast<const uint32_t*>(&data[(8 * 4 * 7) + (7 * 4)]) == 0xFFFF0000;
}

static bool loadsPixelBuffer() {
    auto buffer = CPixelBuffer::create({16, 8}, PIXEL_FORMAT_ABGR8888);
    if (!buffer)
        return false;

    CImage image(*buffer);

    return image.success() && image.buffer() == *buffer && image.encode(IMAGE_FORMAT_PNG).has_value();
}

int main(int argc, char** argv, char** envp) {
    int ret = 0;

    std::filesystem::create_directories("./test_output");

    for (const auto& format : FORMATS) {
        for (const auto& pixelFormat : {PIXEL_FORMAT_ARGB8888, PIXEL_FORMAT_XRGB8888, PIXEL_FORMAT_ABGR8888, PIXEL_FORMAT_XBGR8888}) {
            std::println("{}, pixel format {}", format.name, sc<int>(pixelFormat));
            EXPECT(roundTrip(format, pixelFormat, Vector2D(67, 45), true), true);
            EXPECT(roundTrip(format, pixelFormat, Vector2D(67, 45), false), true);
        }

        // larger than a single jxl tile
        EXPECT(roundTrip(format, PIXEL_FORMAT_XRGB8888, Vector2D(2500, 300), false), true);

        EXPECT(encodesAtQuality(format.format, 0.F), true);
        EXPECT(encodesAtQuality(format.format, 100.F), true);

        // write errors have to be reported
        const auto PIXELS = makePixels({67, 45}, 268, PIXEL_FORMAT_ARGB8888);
        CImage     image({.data = PIXELS, .size = {67, 45}});
        EXPECT(image.save("/dev/full", format.format).has_value(), false);
        EXPECT(image.save("/nonexistent/image", format.format).has_value(), false);
    }

    const std::vector<uint8_t> DATA(256);
    CImage                     image({.data = DATA, .size = {8, 8}});
    EXPECT(image.encode(IMAGE_FORMAT_SVG).has_value(), false);
    EXPECT(image.encode(IMAGE_FORMAT_AUTO).has_value(), false);

    EXPECT(loadsRaw({.data = DATA, .size = {8, 8}}), true);
    EXPECT(loadsRaw({.data = DATA, .size = {8, 9}}), false);
    EXPECT(loadsRaw({.data = DATA, .size = {0, 8}}), false);
    EXPECT(loadsRaw({.data = DATA, .size = {8, 8}, .stride = 16}), false);
    EXPECT(loadsRaw({.data = DATA, .size = {2, 2}, .stride = 9}), false);
    EXPECT(loadsRaw({.data = std::span{DATA}.first(16 + 8), .size = {2, 2}, .stride = 16}), true); // no padding after the last row
    EXPECT(loadsRaw({.data = std::span{DATA}.subspan(1), .size = {2, 2}}), false);

    EXPECT(ownedSurfaceOutlivesImage(PIXEL_FORMAT_ARGB8888), true);
    EXPECT(ownedSurfaceOutlivesImage(PIXEL_FORMAT_ABGR8888), true);

    EXPECT(borrowedPixelsAreShared(), true);
    EXPECT(loadsPixelBuffer(), true);
    EXPECT(CImage(CSharedPointer<CPixelBuffer>{}).success(), false);

    return ret;
}
