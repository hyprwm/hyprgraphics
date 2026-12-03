#pragma once

#include "../../helpers/Memory.hpp"

#include <hyprutils/math/Vector2D.hpp>

#include <cairo/cairo.h>
#include <chrono>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

typedef struct GifFileType GifFileType;

namespace GIF {
    struct SFrameInfo {
        size_t                    offset = 0; // of the image descriptor, past the separator
        int                       x = 0, y = 0, w = 0, h = 0;
        std::chrono::milliseconds duration{0};
        int                       disposal    = 0;
        int                       transparent = -1;
    };

    // Lazily decodes a gif, holding only the compressed data and the composited canvas.
    // The data is not copied, and has to outlive the decoder.
    class CDecoder {
      public:
        ~CDecoder();

        CDecoder(const CDecoder&)                                                  = delete;
        CDecoder&                                       operator=(const CDecoder&) = delete;

        static std::expected<UP<CDecoder>, std::string> create(std::span<const uint8_t> data);

        Hyprutils::Math::Vector2D                       size() const;
        size_t                                          frameCount() const;
        size_t                                          loopCount() const;
        std::chrono::milliseconds                       duration(size_t frame) const;

        // newly allocated surface with the frame composited. Cheap for the next frame, replays from the start when going back.
        std::expected<cairo_surface_t*, std::string> decode(size_t frame);

      private:
        explicit CDecoder(std::span<const uint8_t> data);

        void                             index();
        std::expected<void, std::string> draw(size_t frame);
        void                             dispose(size_t frame);
        void                             reset();

        std::span<const uint8_t>         m_data;
        size_t                           m_pos = 0;

        GifFileType*                     m_gif   = nullptr;
        size_t                           m_width = 0, m_height = 0;
        std::vector<uint32_t>            m_canvas, m_backup; // backup is for DISPOSE_PREVIOUS
        std::vector<SFrameInfo>          m_frames;
        size_t                           m_loops = 1;
        size_t                           m_next  = 0; // frame drawn next, the canvas holds m_next - 1

        friend int                       readGif(GifFileType*, uint8_t*, int);
    };
};
