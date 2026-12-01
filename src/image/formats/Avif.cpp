#include "Avif.hpp"
#include "../../helpers/Memory.hpp"
#include <cairo.h>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <hyprutils/utils/ScopeGuard.hpp>
#include <libheif/heif.h>
#include <vector>
using namespace Hyprgraphics;
using namespace Hyprutils::Utils;

static std::expected<cairo_surface_t*, std::string> loadFromContext(heif_context* ctx) {
    heif_image_handle* handle;
    heif_context_get_primary_image_handle(ctx, &handle);

    heif_image*       img;
    struct heif_error err = heif_decode_image(handle, &img, heif_colorspace_RGB, heif_chroma_interleaved_RGBA, nullptr);

    if (err.code != heif_error_Ok)
        return std::unexpected("loading avif: failed to decode image");

    size_t width  = heif_image_get_width(img, heif_channel_interleaved);
    size_t height = heif_image_get_height(img, heif_channel_interleaved);

    if (width == static_cast<size_t>(-1) || height == static_cast<size_t>(-1))
        return std::unexpected("loading avif: failed to get width or height");

    int            stride;
    const uint8_t* data = heif_image_get_plane_readonly(img, heif_channel_interleaved, &stride);

    if (!data)
        return std::unexpected("loading avif: get_plane_readonly failed");

    std::vector<uint8_t> rawData;
    rawData.resize(width * height * 4);

    for (size_t y = 0; y < height; y++) {
        const uint8_t* src = data + (y * stride);
        uint32_t*      dst = (uint32_t*)(rawData.data() + (y * width * 4));
        for (size_t x = 0; x < width; x++) {
            uint8_t r = src[(4 * x) + 0];
            uint8_t g = src[(4 * x) + 1];
            uint8_t b = src[(4 * x) + 2];
            uint8_t a = src[(4 * x) + 3];

            r = (r * a) / 255.F;
            g = (g * a) / 255.F;
            b = (b * a) / 255.F;

            dst[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }

    auto CAIROSURFACE = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    if (!CAIROSURFACE)
        return std::unexpected("loading avif: cairo failed");

    memcpy(cairo_image_surface_get_data(CAIROSURFACE), rawData.data(), rawData.size());
    cairo_surface_mark_dirty(CAIROSURFACE);

    heif_image_release(img);
    heif_image_handle_release(handle);
    return CAIROSURFACE;
}

std::expected<cairo_surface_t*, std::string> AVIF::createSurfaceFromAvif(const std::string& path) {
    if (!std::filesystem::exists(path))
        return std::unexpected("loading avif: file doesn't exist");

    heif_context*     ctx = heif_context_alloc();
    struct heif_error err = heif_context_read_from_file(ctx, path.c_str(), nullptr);

    if (err.code != heif_error_Ok)
        return std::unexpected("loading avif: failed to load from file");

    auto result = loadFromContext(ctx);
    heif_context_free(ctx);

    return result;
}
std::expected<cairo_surface_t*, std::string> AVIF::createSurfaceFromAvif(const std::span<const uint8_t> buf) {
    heif_context*     ctx = heif_context_alloc();
    struct heif_error err = heif_context_read_from_memory(ctx, buf.data(), buf.size(), nullptr);

    if (err.code != heif_error_Ok)
        return std::unexpected("loading avif: failed to load from memory");

    auto result = loadFromContext(ctx);
    heif_context_free(ctx);

    return result;
}

static heif_error writeAvif(heif_context* ctx, const void* data, size_t size, void* sink) {
    if (!(*sc<const EncodeSink*>(sink))({sc<const uint8_t*>(data), size}))
        return {.code = heif_error_Encoding_error, .subcode = heif_suberror_Cannot_write_output_data, .message = "write error"};

    return {.code = heif_error_Ok, .subcode = heif_suberror_Unspecified, .message = ""};
}

// libheif can only encode from its own planes
static heif_error createHeifImage(const SPixelView& view, heif_image** image) {
    const size_t CHANNELS = view.hasAlpha ? 4 : 3;

    if (const auto ERR = heif_image_create(view.width, view.height, heif_colorspace_RGB, view.hasAlpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB, image);
        ERR.code != heif_error_Ok)
        return ERR;

    const auto ERR = heif_image_add_plane(*image, heif_channel_interleaved, view.width, view.height, 8);
    if (ERR.code != heif_error_Ok)
        return ERR;

    int      stride = 0;
    uint8_t* data   = heif_image_get_plane(*image, heif_channel_interleaved, &stride);

    for (size_t y = 0; y < view.height; ++y) {
        unpackPixels(view, 0, y, {data + (y * stride), view.width * CHANNELS}, CHANNELS, CHANNEL_ORDER_RGB);
    }

    return ERR;
}

static heif_error setupEncoder(heif_encoder* encoder, heif_encoding_options* encodingOptions, heif_color_profile_nclx* nclx, const SImageEncodeOptions& options) {
    if (!options.lossless)
        return heif_encoder_set_lossy_quality(encoder, std::lround(options.quality));

    // RGB -> YUV is not lossless, so it has to be skipped
    nclx->matrix_coefficients            = heif_matrix_coefficients_RGB_GBR;
    encodingOptions->output_nclx_profile = nclx;

    if (const auto ERR = heif_encoder_set_lossless(encoder, 1); ERR.code != heif_error_Ok)
        return ERR;

    return heif_encoder_set_parameter_string(encoder, "chroma", "444");
}

std::expected<void, std::string> AVIF::encode(const SPixelView& view, const SImageEncodeOptions& options, const EncodeSink& sink) {
    heif_context*            ctx             = heif_context_alloc();
    heif_encoder*            encoder         = nullptr;
    heif_image*              image           = nullptr;
    heif_encoding_options*   encodingOptions = heif_encoding_options_alloc();
    heif_color_profile_nclx* nclx            = heif_nclx_color_profile_alloc();

    CScopeGuard              x([&] {
        heif_nclx_color_profile_free(nclx);
        heif_encoding_options_free(encodingOptions);
        heif_image_release(image);
        heif_encoder_release(encoder);
        heif_context_free(ctx);
    });

    const auto               fail = [](const heif_error& err) { return std::unexpected(std::format("saving avif: {}", err.message)); };

    if (const auto ERR = heif_context_get_encoder_for_format(ctx, heif_compression_AV1, &encoder); ERR.code != heif_error_Ok)
        return std::unexpected("saving avif: libheif has no AV1 encoder");

    if (const auto ERR = setupEncoder(encoder, encodingOptions, nclx, options); ERR.code != heif_error_Ok)
        return fail(ERR);

    if (const auto ERR = createHeifImage(view, &image); ERR.code != heif_error_Ok)
        return fail(ERR);

    if (const auto ERR = heif_context_encode_image(ctx, image, encoder, encodingOptions, nullptr); ERR.code != heif_error_Ok)
        return fail(ERR);

    heif_writer writer = {.writer_api_version = 1, .write = writeAvif};
    if (const auto ERR = heif_context_write(ctx, &writer, cc<EncodeSink*>(&sink)); ERR.code != heif_error_Ok)
        return fail(ERR);

    return {};
}
