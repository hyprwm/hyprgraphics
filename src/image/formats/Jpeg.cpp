#include "Jpeg.hpp"
#include "../../helpers/Memory.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <vector>
#include <csetjmp>
#include <jerror.h>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprgraphics;
using namespace Hyprutils::Utils;

// TODO: TurboJPEG C API and get rid of this
jmp_buf     bailoutBuf = {};
static void bailout(j_common_ptr _) {
    longjmp(bailoutBuf, 1);
}

std::expected<SP<CPixelBuffer>, std::string> JPEG::decode(const std::string& path) {

    if (!std::filesystem::exists(path))
        return std::unexpected("loading jpeg: file doesn't exist");

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    file.exceptions(std::ifstream::failbit | std::ifstream::badbit | std::ifstream::eofbit);
    std::vector<uint8_t> bytes(file.tellg());
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), bytes.size());

    return decode(bytes);
}

std::expected<SP<CPixelBuffer>, std::string> JPEG::decode(const std::span<const uint8_t> bytes) {

    if (__BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__)
        return std::unexpected("loading jpeg: cannot load on big endian");

    if (bytes.size() < 2 || bytes[0] != 0xFF || bytes[1] != 0xD8)
        return std::unexpected("loading jpeg: invalid magic bytes");

    jpeg_decompress_struct decompressStruct = {};
    jpeg_error_mgr         errorManager     = {};

    decompressStruct.err = jpeg_std_error(&errorManager);

    errorManager.error_exit = bailout;
    if (setjmp(bailoutBuf))
        return std::unexpected("loading jpeg: libjpeg encountered a fatal error");

    jpeg_create_decompress(&decompressStruct);
    jpeg_mem_src(&decompressStruct, bytes.data(), bytes.size());
    jpeg_read_header(&decompressStruct, true);

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    decompressStruct.out_color_space = JCS_EXT_BGRA;
#else
    decompressStruct.out_color_space = JCS_EXT_ARGB;
#endif

    // decompress
    jpeg_start_decompress(&decompressStruct);

    auto pixels = CPixelBuffer::create({sc<double>(decompressStruct.output_width), sc<double>(decompressStruct.output_height)});

    if (!pixels) {
        jpeg_destroy_decompress(&decompressStruct);
        return std::unexpected("loading jpeg: " + pixels.error());
    }

    const auto DATA   = (*pixels)->data().data();
    const auto STRIDE = (*pixels)->stride();
    JSAMPROW   rowRead;

    while (decompressStruct.output_scanline < decompressStruct.output_height) {
        rowRead = DATA + (decompressStruct.output_scanline * STRIDE);
        jpeg_read_scanlines(&decompressStruct, &rowRead, 1);
    }

    jpeg_finish_decompress(&decompressStruct);
    jpeg_destroy_decompress(&decompressStruct);

    return pixels;
}

struct SCompressState {
    jpeg_compress_struct              compressStruct = {};
    jpeg_error_mgr                    errorManager   = {};
    jpeg_destination_mgr              destination    = {};
    jmp_buf                           bailout        = {};
    std::array<char, JMSG_LENGTH_MAX> message        = {};
    std::array<JOCTET, 65536>         buffer;
    const EncodeSink&                 sink;

    SCompressState(const EncodeSink& sink_) : sink(sink_) {}
};

static SCompressState* stateOf(void* clientData) {
    return sc<SCompressState*>(clientData);
}

static void compressBailout(j_common_ptr info) {
    auto state = stateOf(info->client_data);
    info->err->format_message(info, state->message.data());
    longjmp(state->bailout, 1);
}

static void resetDestination(j_compress_ptr info) {
    auto state                          = stateOf(info->client_data);
    state->destination.next_output_byte = state->buffer.data();
    state->destination.free_in_buffer   = state->buffer.size();
}

static void writeDestination(j_compress_ptr info, size_t bytes) {
    auto state = stateOf(info->client_data);

    if (bytes > 0 && !state->sink({state->buffer.data(), bytes}))
        ERREXIT(info, JERR_FILE_WRITE);
}

// free_in_buffer is not valid here, the entire buffer has to be written.
static boolean emptyDestination(j_compress_ptr info) {
    writeDestination(info, stateOf(info->client_data)->buffer.size());
    resetDestination(info);
    return TRUE;
}

static void finishDestination(j_compress_ptr info) {
    auto state = stateOf(info->client_data);
    writeDestination(info, state->buffer.size() - state->destination.free_in_buffer);
}

// libjpeg errors jump back here: don't keep anything with a destructor on the stack.
static bool compressJPEG(SCompressState& state, const SPixelView& view, int quality) {
    auto& cinfo = state.compressStruct;

    if (setjmp(state.bailout))
        return false;

    jpeg_create_compress(&cinfo);

    state.destination.init_destination    = resetDestination;
    state.destination.empty_output_buffer = emptyDestination;
    state.destination.term_destination    = finishDestination;

    cinfo.dest             = &state.destination;
    cinfo.image_width      = view.width;
    cinfo.image_height     = view.height;
    cinfo.input_components = BYTES_PER_PIXEL;

    // where the X byte sits is part of the view's layout
    switch (view.order) {
        case CHANNEL_ORDER_ARGB:
            cinfo.in_color_space = JCS_EXT_XRGB;
            break;
        case CHANNEL_ORDER_ABGR:
            cinfo.in_color_space = JCS_EXT_XBGR;
            break;
        case CHANNEL_ORDER_RGBA:
            cinfo.in_color_space = JCS_EXT_RGBX;
            break;
        case CHANNEL_ORDER_BGRA:
            cinfo.in_color_space = JCS_EXT_BGRX;
            break;
    }

    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    jpeg_start_compress(&cinfo, TRUE);

    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row = cc<JSAMPROW>(view.at(0, cinfo.next_scanline));
        jpeg_write_scanlines(&cinfo, &row, 1);
    }

    jpeg_finish_compress(&cinfo);

    return true;
}

std::expected<void, std::string> JPEG::encode(const SPixelView& view, const SImageEncodeOptions& options, const EncodeSink& sink) {
    SCompressState state(sink);

    state.compressStruct.err         = jpeg_std_error(&state.errorManager);
    state.compressStruct.client_data = &state;
    state.errorManager.error_exit    = compressBailout;

    CScopeGuard x([&state] { jpeg_destroy_compress(&state.compressStruct); });

    if (!compressJPEG(state, view, std::lround(options.quality)))
        return std::unexpected(std::string{"saving jpeg: "} + state.message.data());

    return {};
}
