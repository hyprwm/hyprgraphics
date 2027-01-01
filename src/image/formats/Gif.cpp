#include "Gif.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <gif_lib.h>

using namespace GIF;
using namespace std::chrono_literals;

constexpr int MAX_DIMENSION = 32767; // cairo's limit

struct SRect {
    size_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

static std::string gifError(int code) {
    const char* str = GifErrorString(code);
    return str ? str : "unknown error";
}

// the part of the frame that's on the canvas
static SRect visibleRect(const SFrameInfo& frame, size_t width, size_t height) {
    return {
        .x0 = std::min<size_t>(frame.x, width),
        .y0 = std::min<size_t>(frame.y, height),
        .x1 = std::min<size_t>(frame.x + frame.w, width),
        .y1 = std::min<size_t>(frame.y + frame.h, height),
    };
}

static bool skipImageData(GifFileType* gif) {
    GifByteType* block = nullptr;

    do {
        if (DGifGetCodeNext(gif, &block) != GIF_OK)
            return false;
    } while (block);

    return true;
}

// reads the extension, updating gcb and loops if it's one of theirs
static bool readExtension(GifFileType* gif, GraphicsControlBlock& gcb, size_t& loops) {
    int          code = 0;
    GifByteType* ext  = nullptr;

    if (DGifGetExtension(gif, &code, &ext) != GIF_OK)
        return false;

    if (code == GRAPHICS_EXT_FUNC_CODE && ext)
        DGifExtensionToGCB(ext[0], ext + 1, &gcb);

    const bool NETSCAPE = code == APPLICATION_EXT_FUNC_CODE && ext && ext[0] == 11 && std::memcmp(ext + 1, "NETSCAPE2.0", 11) == 0;

    while (ext) {
        if (DGifGetExtensionNext(gif, &ext) != GIF_OK)
            return false;

        // the gif plays once, and then repeats this many times
        if (NETSCAPE && ext && ext[0] >= 3 && ext[1] == 1) {
            const size_t REPEATS = ext[2] | (ext[3] << 8);
            loops                = REPEATS == 0 ? 0 : REPEATS + 1;
        }
    }

    return true;
}

namespace GIF {
    int readGif(GifFileType* gif, uint8_t* dst, int len) {
        auto*      self = sc<CDecoder*>(gif->UserData);
        const auto N    = std::min<size_t>(std::max(len, 0), self->m_data.size() - self->m_pos);

        std::memcpy(dst, self->m_data.data() + self->m_pos, N);
        self->m_pos += N;

        return N;
    }
}

CDecoder::CDecoder(std::span<const uint8_t> data) : m_data(data) {
    ;
}

CDecoder::~CDecoder() {
    if (m_gif)
        DGifCloseFile(m_gif, nullptr);
}

std::expected<UP<CDecoder>, std::string> CDecoder::create(std::span<const uint8_t> data) {
    auto decoder = UP<CDecoder>(new CDecoder(data));
    int  error   = 0;

    decoder->m_gif = DGifOpen(decoder.get(), readGif, &error);
    if (!decoder->m_gif)
        return std::unexpected(std::format("loading gif: {}", gifError(error)));

    if (decoder->m_gif->SWidth <= 0 || decoder->m_gif->SHeight <= 0 || decoder->m_gif->SWidth > MAX_DIMENSION || decoder->m_gif->SHeight > MAX_DIMENSION)
        return std::unexpected("loading gif: invalid canvas size");

    decoder->m_width  = decoder->m_gif->SWidth;
    decoder->m_height = decoder->m_gif->SHeight;

    decoder->index();

    if (decoder->m_frames.empty())
        return std::unexpected(std::format("loading gif: no frames ({})", gifError(decoder->m_gif->Error)));

    decoder->m_canvas.resize(decoder->m_width * decoder->m_height);

    return decoder;
}

void CDecoder::index() {
    const GraphicsControlBlock DEFAULT_GCB = {
        .DisposalMode     = DISPOSAL_UNSPECIFIED,
        .UserInputFlag    = false,
        .DelayTime        = 0,
        .TransparentColor = NO_TRANSPARENT_COLOR,
    };

    GraphicsControlBlock gcb  = DEFAULT_GCB;
    GifRecordType        type = UNDEFINED_RECORD_TYPE;

    // stop at the first error, truncated gifs are common and should still show what they have
    while (DGifGetRecordType(m_gif, &type) == GIF_OK && type != TERMINATE_RECORD_TYPE) {
        if (type == EXTENSION_RECORD_TYPE) {
            if (!readExtension(m_gif, gcb, m_loops))
                return;

            continue;
        }

        const size_t OFFSET = m_pos;

        if (DGifGetImageHeader(m_gif) != GIF_OK || !skipImageData(m_gif))
            return;

        if (!m_gif->Image.ColorMap && !m_gif->SColorMap)
            return;

        m_frames.emplace_back(SFrameInfo{
            .offset = OFFSET,
            .x      = m_gif->Image.Left,
            .y      = m_gif->Image.Top,
            .w      = m_gif->Image.Width,
            .h      = m_gif->Image.Height,
            // browsers bump tiny delays to 100ms, and many gifs rely on that
            .duration    = gcb.DelayTime <= 1 ? 100ms : std::chrono::milliseconds{gcb.DelayTime * 10},
            .disposal    = gcb.DisposalMode,
            .transparent = gcb.TransparentColor,
        });

        // a gcb only applies to the image right after it
        gcb = DEFAULT_GCB;
    }
}

std::expected<void, std::string> CDecoder::draw(size_t frame) {
    const auto& FRAME = m_frames[frame];

    m_pos = FRAME.offset;
    if (DGifGetImageHeader(m_gif) != GIF_OK)
        return std::unexpected(std::format("decoding gif: {}", gifError(m_gif->Error)));

    const auto* MAP  = m_gif->Image.ColorMap ? m_gif->Image.ColorMap : m_gif->SColorMap;
    const auto  RECT = visibleRect(FRAME, m_width, m_height);

    if (FRAME.disposal == DISPOSE_PREVIOUS) {
        m_backup.resize(m_canvas.size());
        std::copy(m_canvas.begin() + (RECT.y0 * m_width), m_canvas.begin() + (RECT.y1 * m_width), m_backup.begin() + (RECT.y0 * m_width));
    }

    constexpr int             INTERLACED_START[] = {0, 4, 2, 1};
    constexpr int             INTERLACED_STEP[]  = {8, 8, 4, 2};
    const int                 PASSES             = m_gif->Image.Interlace ? 4 : 1;

    std::vector<GifPixelType> line(FRAME.w);

    for (int pass = 0; pass < PASSES; ++pass) {
        const int START = m_gif->Image.Interlace ? INTERLACED_START[pass] : 0;
        const int STEP  = m_gif->Image.Interlace ? INTERLACED_STEP[pass] : 1;

        for (int row = START; row < FRAME.h; row += STEP) {
            if (DGifGetLine(m_gif, line.data(), FRAME.w) != GIF_OK)
                return std::unexpected(std::format("decoding gif: {}", gifError(m_gif->Error)));

            const size_t Y = FRAME.y + row;
            if (Y >= RECT.y1)
                continue;

            for (size_t x = RECT.x0; x < RECT.x1; ++x) {
                const int INDEX = line[x - FRAME.x];

                if (INDEX == FRAME.transparent || INDEX >= MAP->ColorCount)
                    continue;

                const auto& COLOR = MAP->Colors[INDEX];

                // 0xAARRGGBB
                uint32_t px = 0xFF000000 | (sc<uint32_t>(COLOR.Red) << 16) | (sc<uint32_t>(COLOR.Green) << 8) | sc<uint32_t>(COLOR.Blue);
                m_canvas[(Y * m_width) + x] = px;
            }
        }
    }

    return {};
}

void CDecoder::dispose(size_t frame) {
    const auto& FRAME = m_frames[frame];

    if (FRAME.disposal != DISPOSE_BACKGROUND && FRAME.disposal != DISPOSE_PREVIOUS)
        return;

    const auto RECT = visibleRect(FRAME, m_width, m_height);

    for (size_t y = RECT.y0; y < RECT.y1; ++y) {
        const auto ROW = (y * m_width);

        // like browsers, dispose to transparent rather than the background color
        if (FRAME.disposal == DISPOSE_BACKGROUND)
            std::fill(m_canvas.begin() + ROW + RECT.x0, m_canvas.begin() + ROW + RECT.x1, 0);
        else
            std::copy(m_backup.begin() + ROW + RECT.x0, m_backup.begin() + ROW + RECT.x1, m_canvas.begin() + ROW + RECT.x0);
    }
}

void CDecoder::reset() {
    std::ranges::fill(m_canvas, 0);
    m_next = 0;
}

std::expected<SP<Hyprgraphics::CPixelBuffer>, std::string> CDecoder::decode(size_t frame) {
    if (frame >= m_frames.size())
        return std::unexpected("decoding gif: frame out of range");

    if (frame + 1 < m_next)
        reset();

    while (m_next <= frame) {
        if (m_next > 0)
            dispose(m_next - 1);

        if (const auto RET = draw(m_next); !RET) {
            reset();
            return std::unexpected(RET.error());
        }

        ++m_next;
    }

    std::vector<uint8_t> bytes(m_canvas.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), m_canvas.data(), bytes.size());

    auto pixels = Hyprgraphics::CPixelBuffer::create(std::move(bytes), size(), Hyprgraphics::PIXEL_FORMAT_NATIVE);

    if (!pixels)
        return std::unexpected("decoding gif: " + pixels.error());

    return pixels;
}

Hyprutils::Math::Vector2D CDecoder::size() const {
    return {sc<double>(m_width), sc<double>(m_height)};
}

size_t CDecoder::frameCount() const {
    return m_frames.size();
}

size_t CDecoder::loopCount() const {
    return m_loops;
}

std::chrono::milliseconds CDecoder::duration(size_t frame) const {
    return frame < m_frames.size() ? m_frames[frame].duration : 0ms;
}
