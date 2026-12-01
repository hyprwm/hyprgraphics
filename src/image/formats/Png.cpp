#include "Png.hpp"
#include "../../helpers/Memory.hpp"
#include <cstddef>
#include <vector>
#include <filesystem>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <png.h>
#include <hyprutils/utils/ScopeGuard.hpp>
using namespace Hyprutils::Utils;
using namespace Hyprgraphics;

static std::expected<cairo_surface_t*, std::string> loadPNG(png_structp, png_infop);

std::expected<cairo_surface_t*, std::string>        PNG::createSurfaceFromPNG(const std::string& path) {
    if (!std::filesystem::exists(path))
        return std::unexpected("loading png: file doesn't exist");

    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp)
        return std::unexpected("loading png: couldn't open file");

    png_structp png  = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop   info = png_create_info_struct(png);
    if (!png || !info)
        return std::unexpected("loading png: couldn't init libpng");

    CScopeGuard x([&png, &info, fp] {
        png_destroy_read_struct(&png, &info, nullptr);
        fclose(fp);
    });

    if (setjmp(png_jmpbuf(png)))
        return std::unexpected("loading png: couldn't setjmp");

    png_init_io(png, fp);

    return loadPNG(png, info);
}

struct SReadState {
    const std::span<const uint8_t> data;
    size_t                         offset;
};

static void customReadFunction(png_structp png, png_bytep data, png_size_t length) {
    SReadState* state = static_cast<SReadState*>(png_get_io_ptr(png));
    if (state->offset + length > state->data.size()) {
        png_error(png, "read error");
        return;
    }

    memcpy(data, state->data.data() + state->offset, length);
    state->offset += length;
}

std::expected<cairo_surface_t*, std::string> PNG::createSurfaceFromPNG(const std::span<const uint8_t> data) {
    png_structp png  = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop   info = png_create_info_struct(png);
    if (!png || !info)
        return std::unexpected("loading png: couldn't init libpng");

    CScopeGuard x([&png, &info] { png_destroy_read_struct(&png, &info, nullptr); });

    if (setjmp(png_jmpbuf(png)))
        return std::unexpected("loading png: couldn't setjmp");

    SReadState readState = {.data = data, .offset = 0};

    png_set_read_fn(png, &readState, customReadFunction);
    png_set_sig_bytes(png, 0);

    return loadPNG(png, info);
}

static std::expected<cairo_surface_t*, std::string> loadPNG(png_structp png, png_infop info) {
    png_read_info(png, info);

    const size_t W          = png_get_image_width(png, info);
    const size_t H          = png_get_image_height(png, info);
    const auto   COLOR_TYPE = png_get_color_type(png, info);
    const auto   BPP        = png_get_bit_depth(png, info);

    if (BPP == 16)
        png_set_strip_16(png);
    if (COLOR_TYPE == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    if (COLOR_TYPE == PNG_COLOR_TYPE_GRAY && BPP < 8)
        png_set_expand_gray_1_2_4_to_8(png);
    if (COLOR_TYPE == PNG_COLOR_TYPE_GRAY || COLOR_TYPE == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(png);

    if (COLOR_TYPE == PNG_COLOR_TYPE_RGB || COLOR_TYPE == PNG_COLOR_TYPE_GRAY || COLOR_TYPE == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);

    png_read_update_info(png, info);

    std::vector<uint8_t*> rowPointers;
    rowPointers.resize(H);
    std::vector<uint8_t> rawData;
    rawData.resize(W * H * 4);
    for (size_t y = 0; y < H; y++) {
        rowPointers[y] = rawData.data() + (y * W * 4);
    }

    png_read_image(png, rowPointers.data());

    for (size_t i = 0; i < W * H * 4; i += 4) {
        uint8_t r = rawData[i + 0];
        uint8_t g = rawData[i + 1];
        uint8_t b = rawData[i + 2];
        uint8_t a = rawData[i + 3];

        r *= ((float)a) / 255.F;
        g *= ((float)a) / 255.F;
        b *= ((float)a) / 255.F;
        *(uint32_t*)&rawData[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }

    auto CAIROSURFACE = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);

    if (!CAIROSURFACE)
        return std::unexpected("loading png: cairo failed");

    memcpy(cairo_image_surface_get_data(CAIROSURFACE), rawData.data(), rawData.size());
    cairo_surface_mark_dirty(CAIROSURFACE);

    return CAIROSURFACE;
}

struct SWriteState {
    const SPixelView&    view;
    const EncodeSink&    sink;
    std::vector<uint8_t> row;
    png_structp          png  = nullptr;
    png_infop            info = nullptr;
};

static void customWriteFunction(png_structp png, png_bytep data, png_size_t length) {
    const auto STATE = sc<SWriteState*>(png_get_io_ptr(png));

    if (!STATE->sink({data, length}))
        png_error(png, "write error");
}

static void customFlushFunction(png_structp png) {
    ;
}

// png_error() jumps back here: don't keep anything with a destructor on the stack.
static bool writePNG(SWriteState& state) {
    const auto& VIEW = state.view;

    if (setjmp(png_jmpbuf(state.png)))
        return false;

    png_set_write_fn(state.png, &state, customWriteFunction, customFlushFunction);
    png_set_IHDR(state.png, state.info, VIEW.width, VIEW.height, 8, VIEW.hasAlpha ? PNG_COLOR_TYPE_RGB_ALPHA : PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
                 PNG_FILTER_TYPE_DEFAULT);
    png_write_info(state.png, state.info);

    if (!VIEW.hasAlpha) {
        png_set_filler(state.png, 0, PNG_FILLER_AFTER);

        if (VIEW.order == CHANNEL_ORDER_BGR)
            png_set_bgr(state.png);
    }

    for (size_t y = 0; y < VIEW.height; ++y) {
        if (VIEW.hasAlpha) {
            unpackPixels(VIEW, 0, y, state.row, 4, CHANNEL_ORDER_RGB);
            png_write_row(state.png, state.row.data());
        } else
            png_write_row(state.png, VIEW.at(0, y));
    }

    png_write_end(state.png, state.info);

    return true;
}

std::expected<void, std::string> PNG::encode(const SPixelView& view, const SImageEncodeOptions& options, const EncodeSink& sink) {
    SWriteState state = {.view = view, .sink = sink};

    state.png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!state.png)
        return std::unexpected("saving png: couldn't init libpng");

    CScopeGuard x([&state] { png_destroy_write_struct(&state.png, &state.info); });

    state.info = png_create_info_struct(state.png);
    if (!state.info)
        return std::unexpected("saving png: couldn't init libpng");

    if (view.hasAlpha)
        state.row.resize(view.width * 4);

    if (!writePNG(state))
        return std::unexpected("saving png: failed to encode or write");

    return {};
}
