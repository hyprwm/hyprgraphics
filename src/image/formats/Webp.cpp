#include "Webp.hpp"
#include "../../helpers/Memory.hpp"

#include <bit>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <vector>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprgraphics;
using namespace Hyprutils::Utils;
using namespace WEBP;
using namespace std::chrono_literals;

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

CAnimDecoder::~CAnimDecoder() {
    if (m_decoder)
        WebPAnimDecoderDelete(m_decoder);
}

std::expected<UP<CAnimDecoder>, std::string> CAnimDecoder::create(std::span<const uint8_t> data) {
    // libwebp has no ARGB output for animations, which is what cairo wants on big endian
    if (std::endian::native != std::endian::little)
        return std::unexpected("loading webp: animations are only supported on little endian");

    WebPAnimDecoderOptions options;
    if (!WebPAnimDecoderOptionsInit(&options))
        return std::unexpected("loading webp: WebPAnimDecoderOptionsInit failed");

    options.color_mode = MODE_bgrA;

    const WebPData WEBPDATA = {.bytes = data.data(), .size = data.size()};
    auto           decoder  = UP<CAnimDecoder>(new CAnimDecoder());

    decoder->m_decoder = WebPAnimDecoderNew(&WEBPDATA, &options);
    if (!decoder->m_decoder)
        return std::unexpected("loading webp: invalid animation");

    WebPAnimInfo info;
    if (!WebPAnimDecoderGetInfo(decoder->m_decoder, &info))
        return std::unexpected("loading webp: WebPAnimDecoderGetInfo failed");

    decoder->m_width  = info.canvas_width;
    decoder->m_height = info.canvas_height;
    decoder->m_loops  = info.loop_count;

    // the decoder only reports when frames start, the durations are in the demuxer
    WebPIterator iter;
    if (WebPDemuxGetFrame(WebPAnimDecoderGetDemuxer(decoder->m_decoder), 1, &iter)) {
        do {
            // like browsers, bump tiny delays to 100ms
            decoder->m_durations.emplace_back(iter.duration <= 10 ? 100ms : std::chrono::milliseconds{iter.duration});
        } while (WebPDemuxNextFrame(&iter));

        WebPDemuxReleaseIterator(&iter);
    }

    if (decoder->m_durations.empty())
        return std::unexpected("loading webp: no frames");

    return decoder;
}

void CAnimDecoder::reset() {
    WebPAnimDecoderReset(m_decoder);
    m_canvas = nullptr;
    m_next   = 0;
}

std::expected<cairo_surface_t*, std::string> CAnimDecoder::decode(size_t frame) {
    if (frame >= m_durations.size())
        return std::unexpected("decoding webp: frame out of range");

    if (frame + 1 < m_next)
        reset();

    while (m_next <= frame) {
        int timestamp = 0;

        if (!WebPAnimDecoderGetNext(m_decoder, &m_canvas, &timestamp)) {
            reset();
            return std::unexpected("decoding webp: failed to decode frame");
        }

        ++m_next;
    }

    auto* surface = copyPixels({
        .data     = m_canvas,
        .width    = m_width,
        .height   = m_height,
        .stride   = m_width * BYTES_PER_PIXEL,
        .order    = CHANNEL_ORDER_BGR,
        .hasAlpha = true,
    });

    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return std::unexpected("decoding webp: cairo failed");
    }

    return surface;
}

Hyprutils::Math::Vector2D CAnimDecoder::size() const {
    return {sc<double>(m_width), sc<double>(m_height)};
}

size_t CAnimDecoder::frameCount() const {
    return m_durations.size();
}

size_t CAnimDecoder::loopCount() const {
    return m_loops;
}

std::chrono::milliseconds CAnimDecoder::duration(size_t frame) const {
    return frame < m_durations.size() ? m_durations[frame] : 0ms;
}
