#include "JpegXL.hpp"
#include "../../helpers/Memory.hpp"

#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cstring>
#include <jxl/decode_cxx.h>
#include <jxl/encode_cxx.h>
#include <jxl/resizable_parallel_runner_cxx.h>
#include <vector>

using namespace Hyprgraphics;

std::expected<SP<CPixelBuffer>, std::string> JXL::decode(const std::string& path) {

    if (!std::filesystem::exists(path))
        return std::unexpected("loading jxl: file doesn't exist");

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    file.exceptions(std::ifstream::failbit | std::ifstream::badbit | std::ifstream::eofbit);
    std::vector<uint8_t> bytes(file.tellg());
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), bytes.size());

    return decode(bytes);
}

std::expected<SP<CPixelBuffer>, std::string> JXL::decode(const std::span<const uint8_t> bytes) {

    JxlSignature signature = JxlSignatureCheck(bytes.data(), bytes.size());
    if (signature != JXL_SIG_CODESTREAM && signature != JXL_SIG_CONTAINER)
        return std::unexpected("loading jxl: not jxl");

    auto dec    = JxlDecoderMake(nullptr);
    auto runner = JxlResizableParallelRunnerMake(nullptr);
    if (JXL_DEC_SUCCESS != JxlDecoderSetParallelRunner(dec.get(), JxlResizableParallelRunner, runner.get()))
        return std::unexpected("loading jxl: JxlResizableParallelRunner failed");

    if (JXL_DEC_SUCCESS != JxlDecoderSubscribeEvents(dec.get(), JXL_DEC_BASIC_INFO | JXL_DEC_FULL_IMAGE))
        return std::unexpected("loading jxl: JxlDecoderSubscribeEvents failed");

    JxlDecoderSetInput(dec.get(), bytes.data(), bytes.size());
    JxlDecoderCloseInput(dec.get());
    if (JXL_DEC_BASIC_INFO != JxlDecoderProcessInput(dec.get()))
        return std::unexpected("loading jxl: JxlDecoderProcessInput failed");

    JxlBasicInfo basicInfo;
    if (JXL_DEC_SUCCESS != JxlDecoderGetBasicInfo(dec.get(), &basicInfo))
        return std::unexpected("loading jxl: JxlDecoderGetBasicInfo failed");

    auto pixels = CPixelBuffer::create({sc<double>(basicInfo.xsize), sc<double>(basicInfo.ysize)}, PIXEL_FORMAT_NATIVE);
    if (!pixels)
        return std::unexpected("loading jxl: " + pixels.error());

    const auto     DATA = (*pixels)->data().data();

    JxlPixelFormat format = {
        .num_channels = 4,
        .data_type    = JXL_TYPE_UINT8,
        .endianness   = JXL_NATIVE_ENDIAN,
        .align        = (*pixels)->stride(),
    };

    const auto OUTPUTSIZE = basicInfo.xsize * basicInfo.ysize * format.num_channels;

    for (;;) {
        JxlDecoderStatus status = JxlDecoderProcessInput(dec.get());
        if (status == JXL_DEC_ERROR) {
            return std::unexpected("loading jxl: JxlDecoderProcessInput failed");
        } else if (status == JXL_DEC_NEED_MORE_INPUT) {
            return std::unexpected("loading jxl: JxlDecoderProcessInput expected more input");
        } else if (status == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
            JxlResizableParallelRunnerSetThreads(runner.get(), JxlResizableParallelRunnerSuggestThreads(basicInfo.xsize, basicInfo.ysize));
            size_t bufferSize;
            if (JXL_DEC_SUCCESS != JxlDecoderImageOutBufferSize(dec.get(), &format, &bufferSize)) {
                return std::unexpected("loading jxl: JxlDecoderImageOutBufferSize failed");
            }
            if (bufferSize != OUTPUTSIZE) {
                return std::unexpected("loading jxl: invalid output size");
            }
            if (JXL_DEC_SUCCESS != JxlDecoderSetImageOutBuffer(dec.get(), &format, DATA, bufferSize)) {
                return std::unexpected("loading jxl: JxlDecoderSetImageOutBuffer failed");
            }
        } else if (status == JXL_DEC_FULL_IMAGE) {
            for (size_t i = 0; i < OUTPUTSIZE - 2; i += format.num_channels) {
                // jxl always outputs data in byte order: R G B A
                uint8_t r = DATA[i + 0], g = DATA[i + 1], b = DATA[i + 2], a = DATA[i + 3];

                // convert to PIXEL_FORMAT_NATIVE (0xAARRGGBB)
                if (!basicInfo.alpha_premultiplied) {
                    r = (r * a + 127) / 255;
                    g = (g * a + 127) / 255;
                    b = (b * a + 127) / 255;
                }

                const uint32_t PX = (sc<uint32_t>(a) << 24) | (sc<uint32_t>(r) << 16) | (sc<uint32_t>(g) << 8) | sc<uint32_t>(b);
                std::memcpy(DATA + i, &PX, sizeof(PX));
            }

            return pixels;
        }
    }
}

// hands out the pixels tile by tile, called from multiple threads
class CTileSource {
  public:
    CTileSource(const SPixelView& view) : m_view(view), m_channels(view.hasAlpha ? 4 : 3) {
        ;
    }

    JxlChunkedFrameInputSource source() {
        return {
            .opaque                          = this,
            .get_color_channels_pixel_format = [](void* self, JxlPixelFormat* format) { *format = sc<CTileSource*>(self)->pixelFormat(); },
            .get_color_channel_data_at       = [](void* self, size_t x, size_t y, size_t w, size_t h, size_t* rowOffset) -> const void* {
                return sc<CTileSource*>(self)->tile(x, y, w, h, rowOffset);
            },
            // alpha is interleaved, so these are never used
            .get_extra_channel_pixel_format = [](void* self, size_t, JxlPixelFormat* format) { *format = sc<CTileSource*>(self)->pixelFormat(); },
            .get_extra_channel_data_at      = [](void*, size_t, size_t, size_t, size_t, size_t, size_t*) -> const void* { return nullptr; },
            .release_buffer                 = [](void*, const void* buffer) { delete[] sc<const uint8_t*>(buffer); },
        };
    }

  private:
    JxlPixelFormat pixelFormat() const {
        return {.num_channels = m_channels, .data_type = JXL_TYPE_UINT8, .endianness = JXL_NATIVE_ENDIAN, .align = 0};
    }

    const uint8_t* tile(size_t x, size_t y, size_t w, size_t h, size_t* rowOffset) const {
        *rowOffset = w * m_channels;

        auto data = new uint8_t[*rowOffset * h];

        for (size_t i = 0; i < h; ++i) {
            unpackPixels(m_view, x, y + i, {data + (i * *rowOffset), *rowOffset}, m_channels, CHANNEL_ORDER_RGBA);
        }

        return data;
    }

    const SPixelView& m_view;
    const uint32_t    m_channels = 0;
};

class CSinkOutput {
  public:
    CSinkOutput(const EncodeSink& sink) : m_sink(sink) {
        ;
    }

    JxlEncoderOutputProcessor processor() {
        return {
            .opaque                 = this,
            .get_buffer             = [](void* self, size_t* size) -> void* { return sc<CSinkOutput*>(self)->buffer(size); },
            .release_buffer         = [](void* self, size_t written) { sc<CSinkOutput*>(self)->write(written); },
            .seek                   = nullptr,
            .set_finalized_position = [](void*, uint64_t) {},
        };
    }

    bool failed() const {
        return m_failed;
    }

  private:
    uint8_t* buffer(size_t* size) {
        if (m_failed)
            return nullptr;

        *size = std::clamp<size_t>(*size, 64, 1 << 20);
        m_buffer.resize(std::max(m_buffer.size(), *size));
        return m_buffer.data();
    }

    void write(size_t bytes) {
        if (bytes > 0 && !m_failed)
            m_failed = !m_sink({m_buffer.data(), bytes});
    }

    const EncodeSink&    m_sink;
    std::vector<uint8_t> m_buffer;
    bool                 m_failed = false;
};

std::expected<void, std::string> JXL::encode(const SPixelView& view, const SImageEncodeOptions& options, const EncodeSink& sink) {
    auto enc    = JxlEncoderMake(nullptr);
    auto runner = JxlResizableParallelRunnerMake(nullptr);
    JxlResizableParallelRunnerSetThreads(runner.get(), JxlResizableParallelRunnerSuggestThreads(view.width, view.height));

    if (JXL_ENC_SUCCESS != JxlEncoderSetParallelRunner(enc.get(), JxlResizableParallelRunner, runner.get()))
        return std::unexpected("saving jxl: JxlResizableParallelRunner failed");

    CSinkOutput output(sink);
    if (JXL_ENC_SUCCESS != JxlEncoderSetOutputProcessor(enc.get(), output.processor()))
        return std::unexpected("saving jxl: JxlEncoderSetOutputProcessor failed");

    JxlBasicInfo basicInfo;
    JxlEncoderInitBasicInfo(&basicInfo);
    basicInfo.xsize                 = view.width;
    basicInfo.ysize                 = view.height;
    basicInfo.bits_per_sample       = 8;
    basicInfo.uses_original_profile = options.lossless;
    if (view.hasAlpha) {
        basicInfo.num_extra_channels = 1;
        basicInfo.alpha_bits         = 8;
    }

    if (JXL_ENC_SUCCESS != JxlEncoderSetBasicInfo(enc.get(), &basicInfo))
        return std::unexpected("saving jxl: JxlEncoderSetBasicInfo failed");

    JxlColorEncoding colorEncoding;
    JxlColorEncodingSetToSRGB(&colorEncoding, JXL_FALSE);
    if (JXL_ENC_SUCCESS != JxlEncoderSetColorEncoding(enc.get(), &colorEncoding))
        return std::unexpected("saving jxl: JxlEncoderSetColorEncoding failed");

    // a distance of 0 is only valid for lossless
    constexpr float MIN_DISTANCE = 0.01F;

    auto            settings = JxlEncoderFrameSettingsCreate(enc.get(), nullptr);
    const auto      STATUS   = options.lossless ? JxlEncoderSetFrameLossless(settings, JXL_TRUE) :
                                                  JxlEncoderSetFrameDistance(settings, std::max(JxlEncoderDistanceFromQuality(options.quality), MIN_DISTANCE));

    if (JXL_ENC_SUCCESS != STATUS)
        return std::unexpected("saving jxl: invalid options");

    CTileSource tiles(view);
    if (JXL_ENC_SUCCESS != JxlEncoderAddChunkedFrame(settings, JXL_TRUE, tiles.source()) || output.failed())
        return std::unexpected("saving jxl: failed to encode or write");

    return {};
}
