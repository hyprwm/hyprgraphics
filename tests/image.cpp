#include <algorithm>
#include <print>
#include <format>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string_view>
#include <vector>
#include <hyprgraphics/image/Image.hpp>
#include <hyprgraphics/resource/AsyncResourceGatherer.hpp>
#include <hyprgraphics/resource/resources/ImageResource.hpp>
#include <hyprutils/memory/Atomic.hpp>
#include "hyprgraphics/image/PixelBuffer.hpp"
#include "shared.hpp"

// still covers the deprecated cairo surfaces
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

using namespace Hyprgraphics;
using namespace Hyprutils::Memory;
using namespace std::chrono_literals;

static bool tryLoadImageFromFile(const std::string& path) {
    auto image = path.ends_with("svg") ? CImage(path, {512, 512}) : CImage(path);

    if (!image.success()) {
        std::println("Failed to load {}: {}", path, image.getError());
        return false;
    }

    std::println("Loaded {} successfully: Image is {}x{} of type {}", path, image.buffer()->size().x, image.buffer()->size().y, image.getMime());

    const auto TEST_DIR = std::filesystem::current_path().string() + "/test_output";

    // try to write it for inspection
    if (!std::filesystem::exists(TEST_DIR))
        std::filesystem::create_directory(TEST_DIR);

    std::string name = image.getMime();
    std::ranges::replace(name, '/', '_');

    //NOLINTNEXTLINE
    return cairo_surface_write_to_png(image.cairoSurface()->cairo(), (TEST_DIR + "/" + name + ".png").c_str()) == CAIRO_STATUS_SUCCESS;
}

static bool tryLoadImageFromBuffer(const std::span<uint8_t>& data, eImageFormat format) {
    auto image = CImage(data, format);

    if (!image.success()) {
        std::println("Failed to load embedded image: {}", image.getError());
        return false;
    }

    std::println("Loaded embedded Image successfully: Image is {}x{} of type {}", image.buffer()->size().x, image.buffer()->size().y, image.getMime());

    const auto TEST_DIR = std::filesystem::current_path().string() + "/test_output";

    // try to write it for inspection
    if (!std::filesystem::exists(TEST_DIR))
        std::filesystem::create_directory(TEST_DIR);

    std::string name = image.getMime() + "_embedded";
    std::ranges::replace(name, '/', '_');

    //NOLINTNEXTLINE
    return cairo_surface_write_to_png(image.cairoSurface()->cairo(), (TEST_DIR + "/" + name + ".png").c_str()) == CAIRO_STATUS_SUCCESS;
}

static std::vector<uint8_t> getImageBuffer(const std::string& path) {
    std::vector<uint8_t> buffer;

    std::ifstream        file(path, std::ios::binary | std::ios::ate);
    std::streamsize      size = file.tellg();
    file.seekg(0, std::ios::beg);

    buffer.resize(size);

    file.read(reinterpret_cast<char*>(buffer.data()), size);

    return buffer;
}

namespace {
    struct SPixel {
        uint8_t r;
        uint8_t g;
        uint8_t b;
        uint8_t a;

        bool operator==(const SPixel&) const = default;
    };

    std::ostream &operator<<(std::ostream& out, const SPixel& px) {
        return out << std::format("{{.r = 0x{:02X}, .g = 0x{:02X}, .b = 0x{:02X}, .a = 0x{:02X}}}", px.r, px.g, px.b, px.a);
    }
};

static SPixel pixelAt(const CSharedPointer<CPixelBuffer>& buffer, size_t x, size_t y) {
    const uint8_t *px = buffer->data().data() + (y * buffer->stride()) + (x * 4);

    switch (buffer->format()) {
        case PIXEL_FORMAT_ARGB8888:
        case PIXEL_FORMAT_XRGB8888:
            // B G R A
            return {
                .r = px[2],
                .g = px[1],
                .b = px[0],
                .a = px[3],
            };

        case PIXEL_FORMAT_ABGR8888:
        case PIXEL_FORMAT_XBGR8888:
            // R G B A
            return {
                .r = px[0],
                .g = px[1],
                .b = px[2],
                .a = px[3],
            };

        case PIXEL_FORMAT_RGBA8888:
        case PIXEL_FORMAT_RGBX8888:
            // A B G R
            return {
                .r = px[3],
                .g = px[2],
                .b = px[1],
                .a = px[0],
            };

        case PIXEL_FORMAT_BGRA8888:
        case PIXEL_FORMAT_BGRX8888:
            // A R G B
            return {
                .r = px[1],
                .g = px[2],
                .b = px[3],
                .a = px[0],
            };
    }

    std::unreachable();
}

// the color of the top left pixel, ARGB
static SPixel svgColor(const std::optional<std::string>& stylesheet) {
    constexpr std::string_view SVG = R"(<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4">
    <style id="current-color-scheme">.ColorScheme-Text { color: #000000; }</style>
    <rect class="ColorScheme-Text" width="4" height="4" style="fill:currentColor"/>
</svg>)";

    auto                       image = CImage(std::span{reinterpret_cast<const uint8_t*>(SVG.data()), SVG.size()}, IMAGE_FORMAT_SVG, {4, 4}, {.svgStylesheet = stylesheet});

    if (!image.success()) {
        std::println("Failed to load the svg: {}", image.getError());
        return { .r = 0, .g = 0, .b = 0, .a = 0 };
    }

    return pixelAt(image.buffer(), 0, 0);
}



// hyprland.gif is 16x16, with 4 frames and 3 repeats:
// 0: red, 50ms
// 1: green top left quarter, disposed to background, 200ms
// 2: bottom right quarter, top half blue and bottom half yellow, interlaced, disposed to previous, 300ms
// 3: transparent except for a white top right pixel from a local color map, 0ms which plays as 100ms
// hyprland-animated.webp is the same, converted with gif2webp
static int testAnimation(const std::string& path) {
    int              ret = 0;

    constexpr SPixel RED    = {.r = 0xFF, .g = 0x00, .b = 0x00, .a = 0xFF};
    constexpr SPixel GREEN  = {.r = 0x00, .g = 0xFF, .b = 0x00, .a = 0xFF};
    constexpr SPixel BLUE   = {.r = 0x00, .g = 0x00, .b = 0xFF, .a = 0xFF};
    constexpr SPixel YELLOW = {.r = 0xFF, .g = 0xFF, .b = 0x00, .a = 0xFF};
    constexpr SPixel WHITE  = {.r = 0xFF, .g = 0xFF, .b = 0xFF, .a = 0xFF};
    constexpr SPixel CLEAR  = {.r = 0x00, .g = 0x00, .b = 0x00, .a = 0x00};

    struct SExpectedFrame {
        std::chrono::milliseconds duration;
        SPixel                    topLeft, bottomRightTop, bottomRightBottom, topRight;
    };

    const SExpectedFrame EXPECTED[] = {
        {50ms, RED, RED, RED, RED},
        {200ms, GREEN, RED, RED, RED},
        {300ms, CLEAR, BLUE, YELLOW, RED},
        {100ms, CLEAR, RED, RED, WHITE},
    };

    const auto CHECK_FRAME = [&](size_t i, const std::expected<SImageFrame, std::string>& frame) {
        EXPECT(frame.has_value(), true);
        if (!frame)
            return;

        EXPECT(frame->duration.count(), EXPECTED[i].duration.count());
        EXPECT(pixelAt(frame->buffer, 0, 0), EXPECTED[i].topLeft);
        EXPECT(pixelAt(frame->buffer, 12, 9), EXPECTED[i].bottomRightTop);
        EXPECT(pixelAt(frame->buffer, 12, 12), EXPECTED[i].bottomRightBottom);
        EXPECT(pixelAt(frame->buffer, 15, 0), EXPECTED[i].topRight);

        // the surface wraps the frame's pixels
        EXPECT(frame->surface->data() == frame->buffer->data().data(), true);
    };

    CImage image(path);

    EXPECT(image.success(), true);
    EXPECT(image.frameCount(), 4);
    EXPECT(image.loopCount(), 4);
    EXPECT(pixelAt(image.buffer(), 0, 0), RED);

    for (size_t i = 0; i < 4; ++i) {
        CHECK_FRAME(i, image.nextFrame());
    }

    // wraps around
    CHECK_FRAME(0, image.nextFrame());

    // going back replays from the start
    CHECK_FRAME(3, image.frame(3));
    CHECK_FRAME(1, image.frame(1));
    CHECK_FRAME(2, image.nextFrame());

    EXPECT(image.frame(4).has_value(), false);

    auto   buffer = getImageBuffer(path);
    CImage fromBuffer(buffer);

    EXPECT(fromBuffer.frameCount(), 4);
    CHECK_FRAME(2, fromBuffer.frame(2));

    // resources keep the image around for playback
    CAsyncResourceGatherer               gatherer;
    auto                                 imageResource = makeAtomicShared<CImageResource>(path);
    CAtomicSharedPointer<IAsyncResource> resource(imageResource);

    gatherer.enqueue(resource);
    gatherer.await(resource);

    EXPECT(imageResource->image() && imageResource->image()->frameCount() == 4, true);

    return ret;
}

// static images are a single frame
static int testStaticFrames() {
    int    ret = 0;

    CImage png("./resource/images/hyprland.png");

    EXPECT(png.frameCount(), 1);
    EXPECT(png.frame(0)->buffer == png.buffer(), true);
    EXPECT(png.frame(0)->surface == png.cairoSurface(), true);
    EXPECT(png.frame(1).has_value(), false);

    auto   buffer = getImageBuffer("./resource/images/hyprland.webp");
    CImage webp(buffer);

    EXPECT(webp.success(), true);
    EXPECT(webp.frameCount(), 1);

    return ret;
}

int main(int argc, char** argv, char** envp) {
    int ret = 0;

    for (auto& file : std::filesystem::directory_iterator("./resource/images/")) {
        if (!file.is_regular_file())
            continue;
        auto expectation = true;
#ifndef JXL_FOUND
        if (file.path().filename() == "hyprland.jxl")
            expectation = false;
#endif
#ifndef HEIF_FOUND
        if (file.path().filename() == "hyprland.avif")
            expectation = false;
#endif
        EXPECT(tryLoadImageFromFile(file.path()), expectation);
    }

    auto pngBuffer = getImageBuffer("./resource/images/hyprland.png");
    EXPECT(tryLoadImageFromBuffer(pngBuffer, Hyprgraphics::IMAGE_FORMAT_AUTO), true);

    auto jpegBuffer = getImageBuffer("./resource/images/hyprland.jpg");
    EXPECT(tryLoadImageFromBuffer(jpegBuffer, Hyprgraphics::IMAGE_FORMAT_AUTO), true);
    EXPECT(CImage(std::span{jpegBuffer}.first(1), IMAGE_FORMAT_JPEG).success(), false);

#ifdef JXL_FOUND
    auto jxlBuffer = getImageBuffer("./resource/images/hyprland.jxl");
    EXPECT(tryLoadImageFromBuffer(jxlBuffer, Hyprgraphics::IMAGE_FORMAT_AUTO), true);
#endif

#ifdef HEIF_FOUND
    auto avifBuffer = getImageBuffer("./resource/images/hyprland.avif");
    EXPECT(tryLoadImageFromBuffer(avifBuffer, Hyprgraphics::IMAGE_FORMAT_AVIF), true);
#endif

    auto svgBuffer = getImageBuffer("./resource/images/hyprland.svg");
    EXPECT(tryLoadImageFromBuffer(pngBuffer, Hyprgraphics::IMAGE_FORMAT_AUTO), true);

    EXPECT(svgColor(std::nullopt), SPixel({ .r = 0x00, .g = 0x00, .b = 0x00, .a = 0xFF }));
    EXPECT(svgColor(".ColorScheme-Text { color: #ff0000 !important; }"), SPixel({ .r = 0xFF, .g = 0x00, .b = 0x00, .a = 0xFF }));

    EXPECT(testAnimation("./resource/images/hyprland.gif"), 0);
    EXPECT(testAnimation("./resource/images/hyprland-animated.webp"), 0);
    EXPECT(testStaticFrames(), 0);

    return ret;
}
