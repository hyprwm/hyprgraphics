#include "Webp.hpp"
#include "../../helpers/Memory.hpp"
#include "hyprgraphics/image/PixelBuffer.hpp"

#include <bit>
#include <algorithm>
#include <cstddef>
#include <format>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <vector>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprgraphics;
using namespace Hyprutils::Utils;
using namespace WEBP;
using namespace std::chrono_literals;

bool WEBP::isAnimated(std::span<const uint8_t> data) {
    WebPBitstreamFeatures features;
    return WebPGetFeatures(data.data(), data.size(), &features) == VP8_STATUS_OK && features.has_animation;
}

std::expected<SP<CPixelBuffer>, std::string> WEBP::decode(std::span<const uint8_t> bytes) {

    if (bytes.size() < 4 || bytes[0] != 'R' || bytes[1] != 'I' || bytes[2] != 'F' || bytes[3] != 'F')
        return std::unexpected("loading webp: invalid magic bytes");

    WebPDecoderConfig config;
    if (!WebPInitDecoderConfig(&config))
        return std::unexpected("loading webp: WebPInitDecoderConfig failed");

    if (WebPGetFeatures(bytes.data(), bytes.size(), &config.input) != VP8_STATUS_OK)
        return std::unexpected("loading webp: file is not valid webp");

    const auto HEIGHT = config.input.height;
    const auto WIDTH  = config.input.width;

    auto       pixels = CPixelBuffer::create({sc<double>(WIDTH), sc<double>(HEIGHT)}, PIXEL_FORMAT_NATIVE);
    if (!pixels)
        return std::unexpected("loading webp: " + pixels.error());

    config.output.colorspace = PIXEL_FORMAT_NATIVE == PIXEL_FORMAT_ARGB8888 ? MODE_bgrA : MODE_Argb;

    const auto STRIDE = (*pixels)->stride();

    config.options.no_fancy_upsampling = 1;
    config.output.u.RGBA.rgba          = (*pixels)->data().data();
    config.output.u.RGBA.stride        = sc<int>(STRIDE);
    config.output.u.RGBA.size          = STRIDE * HEIGHT;
    config.output.is_external_memory   = 1;
    config.output.width                = WIDTH;
    config.output.height               = HEIGHT;

    if (WebPDecode(bytes.data(), bytes.size(), &config) != VP8_STATUS_OK)
        return std::unexpected("loading webp: webp decode failed");

    WebPFreeDecBuffer(&config.output);

    return pixels;
}

static int writeWebP(const uint8_t* data, size_t size, const WebPPicture* picture) {
    return (*sc<const EncodeSink*>(picture->custom_ptr))({data, size});
}

// whether the pixels are already laid out as WebP's straight ARGB
static bool isNativeARGB(const SPixelView& view) {
    if (view.order != CHANNEL_ORDER_NATIVE)
        return false;

    const size_t A = (CHANNEL_ORDER_NATIVE == CHANNEL_ORDER_ARGB) ? 0 : 3;

    for (size_t y = 0; y < view.height; ++y) {
        const uint8_t* row = view.at(0, y);

        for (size_t x = 0; x < view.width; ++x) {
            if (row[(x * BYTES_PER_PIXEL) + A] != 0xFF)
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
            unpackPixels(view, 0, y, {rc<uint8_t*>(picture.argb + (y * picture.argb_stride)), view.width * BYTES_PER_PIXEL}, 4, CHANNEL_ORDER_NATIVE);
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

std::expected<SP<CPixelBuffer>, std::string> CAnimDecoder::decode(size_t frame) {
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

    std::expected<CSharedPointer<CPixelBuffer>, std::string> pixels;

    // animation frames are decoded in MODE_bgrA which matches ARGB8888
    if constexpr (PIXEL_FORMAT_NATIVE == PIXEL_FORMAT_ARGB8888) {
        pixels = CPixelBuffer::create({m_canvas, m_canvas + (m_width * m_height * BYTES_PER_PIXEL)}, size(), PIXEL_FORMAT_ARGB8888);
    } else {
        std::vector<uint8_t> data(m_width * m_height * BYTES_PER_PIXEL);
        const SPixelView VIEW {
            .data = m_canvas,
            .width = m_width,
            .height = m_height,
            .stride = m_width * BYTES_PER_PIXEL,
            .order = CHANNEL_ORDER_BGRA,
            .hasAlpha = true,
        };
        unpackPixels(VIEW, 0, 0, data, 4, CHANNEL_ORDER_NATIVE);
        pixels = CPixelBuffer::create(std::move(data), size(), PIXEL_FORMAT_NATIVE);
    }

    if (!pixels)
        return std::unexpected("decoding webp: " + pixels.error());

    return pixels;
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
