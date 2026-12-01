#include "Webp.hpp"
#include "../../helpers/Memory.hpp"

#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <webp/decode.h>
#include <webp/encode.h>
#include <vector>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprgraphics;
using namespace Hyprutils::Utils;

std::expected<cairo_surface_t*, std::string> WEBP::createSurfaceFromWEBP(const std::string& path) {

    if (!std::filesystem::exists(path))
        return std::unexpected("loading webp: file doesn't exist");

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    file.exceptions(std::ifstream::failbit | std::ifstream::badbit | std::ifstream::eofbit);
    std::vector<uint8_t> bytes(file.tellg());
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), bytes.size());

    if (bytes[0] != 'R' || bytes[1] != 'I' || bytes[2] != 'F' || bytes[3] != 'F')
        return std::unexpected("loading webp: invalid magic bytes");

    // now the WebP is in the memory

    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config))
        return std::unexpected("loading webp: WebPInitDecoderConfig failed");

    if (WebPGetFeatures(bytes.data(), bytes.size(), &config.input) != VP8_STATUS_OK)
        return std::unexpected("loading webp: file is not valid webp");

    const auto HEIGHT = config.input.height;
    const auto WIDTH  = config.input.width;

    auto       cairoSurface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, WIDTH, HEIGHT);
    if (cairo_surface_status(cairoSurface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(cairoSurface);
        return std::unexpected("loading webp: cairo failed");
    }

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    config.output.colorspace = MODE_bgrA;
#else
    config.output.colorspace = MODE_Argb;
#endif

    const auto CAIRODATA   = cairo_image_surface_get_data(cairoSurface);
    const auto CAIROSTRIDE = cairo_image_surface_get_stride(cairoSurface);

    config.options.no_fancy_upsampling = 1;
    config.output.u.RGBA.rgba          = CAIRODATA;
    config.output.u.RGBA.stride        = CAIROSTRIDE;
    config.output.u.RGBA.size          = static_cast<size_t>(CAIROSTRIDE * HEIGHT);
    config.output.is_external_memory   = 1;
    config.output.width                = WIDTH;
    config.output.height               = HEIGHT;

    if (WebPDecode(bytes.data(), bytes.size(), &config) != VP8_STATUS_OK)
        return std::unexpected("loading webp: webp decode failed");

    cairo_surface_mark_dirty(cairoSurface);

    WebPFreeDecBuffer(&config.output);

    return cairoSurface;
}

static int writeWebP(const uint8_t* data, size_t size, const WebPPicture* picture) {
    return (*sc<const EncodeSink*>(picture->custom_ptr))({data, size});
}

// whether the pixels are already laid out as WebP's straight ARGB
static bool isNativeARGB(const SPixelView& view) {
    if (view.order != CHANNEL_ORDER_BGR)
        return false;

    for (size_t y = 0; y < view.height; ++y) {
        const uint8_t* row = view.at(0, y);

        for (size_t x = 0; x < view.width; ++x) {
            if (row[(x * BYTES_PER_PIXEL) + 3] != 0xFF)
                return false;
        }
    }

    return true;
}

std::expected<void, std::string> WEBP::encode(const SPixelView& view, const SImageEncodeOptions& options, const EncodeSink& sink) {
    if (view.width > WEBP_MAX_DIMENSION || view.height > WEBP_MAX_DIMENSION)
        return std::unexpected("saving webp: image is too large");

    WebPConfig  config;
    WebPPicture picture;

    if (!WebPConfigInit(&config) || !WebPPictureInit(&picture))
        return std::unexpected("saving webp: couldn't init libwebp");

    if (options.lossless) {
        if (!WebPConfigLosslessPreset(&config, 6))
            return std::unexpected("saving webp: couldn't init libwebp");
    } else
        config.quality = options.quality;

    config.thread_level = 1;
    config.exact        = 1; // otherwise libwebp may modify our pixels

    if (!WebPValidateConfig(&config))
        return std::unexpected("saving webp: invalid options");

    CScopeGuard x([&picture] { WebPPictureFree(&picture); });

    picture.use_argb   = 1;
    picture.width      = view.width;
    picture.height     = view.height;
    picture.writer     = writeWebP;
    picture.custom_ptr = cc<EncodeSink*>(&sink);

    if (isNativeARGB(view)) {
        picture.argb        = rc<uint32_t*>(cc<uint8_t*>(view.data));
        picture.argb_stride = view.stride / BYTES_PER_PIXEL;
    } else {
        if (!WebPPictureAlloc(&picture))
            return std::unexpected("saving webp: out of memory");

        for (size_t y = 0; y < view.height; ++y) {
            unpackPixels(view, 0, y, {rc<uint8_t*>(picture.argb + (y * picture.argb_stride)), view.width * BYTES_PER_PIXEL}, 4, CHANNEL_ORDER_BGR);
        }
    }

    if (!WebPEncode(&config, &picture))
        return std::unexpected(std::format("saving webp: failed to encode (error {})", sc<int>(picture.error_code)));

    return {};
}
