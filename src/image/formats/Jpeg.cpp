#include "Jpeg.hpp"
#include "../../helpers/Memory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>
#include <csetjmp>
#include <jerror.h>
#include <lcms2.h>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprgraphics;
using namespace Hyprutils::Utils;

static std::vector<uint8_t> readICCProfile(jpeg_decompress_struct& cinfo) {
    constexpr std::array<uint8_t, 12> ICC_SIGNATURE = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', '\0'};
    std::array<const jpeg_marker_struct*, 256> chunks{};
    uint8_t totalChunks = 0;

    for (auto marker = cinfo.marker_list; marker; marker = marker->next) {
        if (marker->marker != JPEG_APP0 + 2 || marker->data_length < ICC_SIGNATURE.size() + 2 ||
            !std::equal(ICC_SIGNATURE.begin(), ICC_SIGNATURE.end(), marker->data))
            continue;

        const auto sequence = marker->data[ICC_SIGNATURE.size()];
        const auto total = marker->data[ICC_SIGNATURE.size() + 1];
        if (sequence == 0 || total == 0 || sequence > total || (totalChunks && totalChunks != total))
            return {};

        totalChunks = total;
        if (chunks[sequence - 1])
            return {};
        chunks[sequence - 1] = marker;
    }

    if (!totalChunks)
        return {};

    size_t profileSize = 0;
    for (size_t i = 0; i < totalChunks; ++i) {
        if (!chunks[i])
            return {};
        profileSize += chunks[i]->data_length - ICC_SIGNATURE.size() - 2;
    }

    std::vector<uint8_t> profile;
    profile.reserve(profileSize);
    for (size_t i = 0; i < totalChunks; ++i) {
        const auto* marker = chunks[i];
        const auto  dataOffset = ICC_SIGNATURE.size() + 2;
        profile.insert(profile.end(), marker->data + dataOffset, marker->data + marker->data_length);
    }

    return profile;
}

static void convertToSRGB(jpeg_decompress_struct& cinfo, cairo_surface_t* surface) {
    const auto ICC = readICCProfile(cinfo);
    if (ICC.empty() || ICC.size() > std::numeric_limits<cmsUInt32Number>::max())
        return;

    cmsHPROFILE sourceProfile = cmsOpenProfileFromMem(ICC.data(), static_cast<cmsUInt32Number>(ICC.size()));
    if (!sourceProfile)
        return;

    cmsHPROFILE destinationProfile = cmsCreate_sRGBProfile();
    if (!destinationProfile) {
        cmsCloseProfile(sourceProfile);
        return;
    }

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    constexpr cmsUInt32Number PIXEL_FORMAT = TYPE_BGRA_8;
#else
    constexpr cmsUInt32Number PIXEL_FORMAT = TYPE_ARGB_8;
#endif
    // LCMS's optimized pipeline inaccurately maps XYB ICC LUT profiles, so retain the full transform.
    cmsHTRANSFORM transform = cmsCreateTransform(sourceProfile, PIXEL_FORMAT, destinationProfile, PIXEL_FORMAT, INTENT_PERCEPTUAL, cmsFLAGS_COPY_ALPHA | cmsFLAGS_NOOPTIMIZE);
    if (transform) {
        auto* data = cairo_image_surface_get_data(surface);
        const auto stride = cairo_image_surface_get_stride(surface);
        const auto width = cairo_image_surface_get_width(surface);
        const auto height = cairo_image_surface_get_height(surface);
        for (int y = 0; y < height; ++y)
            cmsDoTransform(transform, data + static_cast<size_t>(y) * stride, data + static_cast<size_t>(y) * stride, static_cast<cmsUInt32Number>(width));
        cmsDeleteTransform(transform);
    }

    cmsCloseProfile(destinationProfile);
    cmsCloseProfile(sourceProfile);
}

// TODO: TurboJPEG C API and get rid of this
jmp_buf     bailoutBuf = {};
static void bailout(j_common_ptr _) {
    longjmp(bailoutBuf, 1);
}

std::expected<cairo_surface_t*, std::string> JPEG::createSurfaceFromJPEG(const std::string& path) {

    if (!std::filesystem::exists(path))
        return std::unexpected("loading jpeg: file doesn't exist");

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    file.exceptions(std::ifstream::failbit | std::ifstream::badbit | std::ifstream::eofbit);
    std::vector<uint8_t> bytes(file.tellg());
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), bytes.size());

    if (bytes[0] != 0xFF || bytes[1] != 0xD8)
        return std::unexpected("loading jpeg: invalid magic bytes");

    // now the JPEG is in the memory

    jpeg_decompress_struct decompressStruct = {};
    jpeg_error_mgr         errorManager     = {};

    decompressStruct.err = jpeg_std_error(&errorManager);

    errorManager.error_exit = bailout;
    if (setjmp(bailoutBuf))
        return std::unexpected("loading jpeg: libjpeg encountered a fatal error");

    jpeg_create_decompress(&decompressStruct);
    jpeg_mem_src(&decompressStruct, bytes.data(), bytes.size());
    jpeg_save_markers(&decompressStruct, JPEG_APP0 + 2, 0xFFFF);
    jpeg_read_header(&decompressStruct, true);

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    decompressStruct.out_color_space = JCS_EXT_BGRA;
#else
    decompressStruct.out_color_space = JCS_EXT_ARGB;
#endif

    // decompress
    jpeg_start_decompress(&decompressStruct);

    auto cairoSurface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, decompressStruct.output_width, decompressStruct.output_height);

    if (cairo_surface_status(cairoSurface) != CAIRO_STATUS_SUCCESS)
        return std::unexpected("loading jpeg: cairo failed to create an image surface");

    const auto CAIRODATA   = cairo_image_surface_get_data(cairoSurface);
    const auto CAIROSTRIDE = cairo_image_surface_get_stride(cairoSurface);
    JSAMPROW   rowRead;

    while (decompressStruct.output_scanline < decompressStruct.output_height) {
        const auto PROW = CAIRODATA + (static_cast<size_t>(decompressStruct.output_scanline * CAIROSTRIDE));
        rowRead         = PROW;
        jpeg_read_scanlines(&decompressStruct, &rowRead, 1);
    }

    convertToSRGB(decompressStruct, cairoSurface);
    cairo_surface_mark_dirty(cairoSurface);
    jpeg_finish_decompress(&decompressStruct);
    jpeg_destroy_decompress(&decompressStruct);

    return cairoSurface;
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
    cinfo.in_color_space   = view.order == CHANNEL_ORDER_BGR ? JCS_EXT_BGRX : JCS_EXT_RGBX;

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
