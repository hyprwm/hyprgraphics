#include "Bmp.hpp"
#include "../../helpers/Memory.hpp"

#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <fstream>
#include <vector>
#include <cstring>
#include <limits>
#include <concepts>
#include <bit>

using namespace Hyprgraphics;

// BMP header fields are little endian
template <std::integral T>
static void readLE(std::istream& file, T& value) {
    file.read(reinterpret_cast<char*>(&value), sizeof(value));

    if constexpr (std::endian::native == std::endian::big)
        value = std::byteswap(value);
}

class BmpHeader {
  public:
    unsigned char              format[2];
    uint32_t                   sizeOfFile;
    uint16_t                   reserved1;
    uint16_t                   reserved2;
    uint32_t                   dataOffset;
    uint32_t                   sizeOfBitmapHeader;
    uint32_t                   width;
    uint32_t                   height;
    uint16_t                   numberOfColors;
    uint16_t                   numberOfBitPerPixel;
    uint32_t                   compressionMethod;
    uint32_t                   imageSize;
    uint32_t                   horizontalResolutionPPM;
    uint32_t                   verticalResolutionPPM;
    uint32_t                   numberOfCollors;
    uint32_t                   numberOfImportantCollors;

    std::optional<std::string> load(std::ifstream& file) {
        file.seekg(0, std::ios::end);
        uint32_t streamLength = file.tellg();
        file.seekg(0, std::ios::beg);

        file.read(reinterpret_cast<char*>(&format), sizeof(format));
        if (format[0] != 66 || format[1] != 77)
            return "Unable to parse bitmap header: wrong bmp file type";

        readLE(file, sizeOfFile);

        if (sizeOfFile != streamLength)
            return "Unable to parse bitmap header: wrong value of file size header";

        readLE(file, reserved1);
        readLE(file, reserved2);
        readLE(file, dataOffset);
        readLE(file, sizeOfBitmapHeader);
        readLE(file, width);
        readLE(file, height);
        readLE(file, numberOfColors);
        readLE(file, numberOfBitPerPixel);
        readLE(file, compressionMethod);
        readLE(file, imageSize);
        readLE(file, horizontalResolutionPPM);
        readLE(file, verticalResolutionPPM);
        readLE(file, numberOfCollors);
        readLE(file, numberOfImportantCollors);

        if (!imageSize)
            imageSize = sizeOfFile - dataOffset;

        if (imageSize != rowSize() * height)
            return "Unable to parse bitmap header: wrong image size";

        file.seekg(dataOffset);

        return std::nullopt;
    };

    // rows are padded to 4 bytes
    size_t rowSize() const {
        return ((sc<size_t>(width) * numberOfBitPerPixel + 31) / 32) * 4;
    }
};

// BMP stores its rows bottom-up, as BGR or BGRX
static bool readPixels(std::ifstream& stream, const BmpHeader& header, uint8_t* data, size_t stride) {
    const size_t         BYTES_PER_PIXEL = header.numberOfBitPerPixel / 8;
    std::vector<uint8_t> row(header.rowSize());

    for (size_t y = 0; y < header.height; ++y) {
        if (!stream.read(rc<char*>(row.data()), row.size()))
            return false;

        uint8_t* dst = data + ((header.height - 1 - y) * stride);

        for (size_t x = 0; x < header.width; ++x) {
            // BMP pixels are B G R (X), convert into 0xAARRGGBB for PIXEL_ORDER_NATIVE
            const uint8_t* px = row.data() + (x * BYTES_PER_PIXEL);
            const uint32_t V  = 0xFF000000U | (sc<uint32_t>(px[2]) << 16) | (sc<uint32_t>(px[1]) << 8) | px[0];
            memcpy(dst + (x * 4), &V, sizeof(V));
        }
    }

    return true;
}

std::expected<SP<CPixelBuffer>, std::string> BMP::decode(const std::string& path) {
    if (!std::filesystem::exists(path))
        return std::unexpected("loading bmp: file doesn't exist");

    std::ifstream bitmapImageStream(path);
    BmpHeader     bitmapHeader;
    if (const auto RET = bitmapHeader.load(bitmapImageStream); RET.has_value())
        return std::unexpected("loading bmp: " + *RET);

    if (bitmapHeader.numberOfBitPerPixel != 24 && bitmapHeader.numberOfBitPerPixel != 32)
        return std::unexpected("loading bmp: unsupported bmp stream");

    auto pixels = CPixelBuffer::create({sc<double>(bitmapHeader.width), sc<double>(bitmapHeader.height)}, PIXEL_FORMAT_NATIVE);

    if (!pixels)
        return std::unexpected("loading bmp: " + pixels.error());

    if (!readPixels(bitmapImageStream, bitmapHeader, (*pixels)->data().data(), (*pixels)->stride()))
        return std::unexpected("loading bmp: unexpected end of file");

    return pixels;
}

static void appendLE(std::vector<uint8_t>& out, std::unsigned_integral auto value) {
    for (size_t i = 0; i < sizeof(value); ++i) {
        out.push_back(sc<uint8_t>(value >> (i * 8)));
    }
}

std::expected<void, std::string> BMP::encode(const SPixelView& view, const SImageEncodeOptions& options, const EncodeSink& sink) {
    constexpr uint32_t FILE_HEADER_SIZE = 14, INFO_HEADER_SIZE = 40, DATA_OFFSET = FILE_HEADER_SIZE + INFO_HEADER_SIZE;

    // rows are padded to 4 bytes
    const size_t ROW_SIZE   = ((view.width * 3) + 3) / 4 * 4;
    const size_t IMAGE_SIZE = ROW_SIZE * view.height;

    if (IMAGE_SIZE > std::numeric_limits<uint32_t>::max() - DATA_OFFSET)
        return std::unexpected("saving bmp: image is too large");

    std::vector<uint8_t> header = {'B', 'M'};
    header.reserve(DATA_OFFSET);

    appendLE(header, sc<uint32_t>(DATA_OFFSET + IMAGE_SIZE));
    appendLE(header, uint32_t{0}); // reserved
    appendLE(header, DATA_OFFSET);

    appendLE(header, INFO_HEADER_SIZE);
    appendLE(header, sc<uint32_t>(view.width));
    appendLE(header, sc<uint32_t>(view.height));
    appendLE(header, uint16_t{1});  // planes
    appendLE(header, uint16_t{24}); // bits per pixel
    appendLE(header, uint32_t{0});  // no compression
    appendLE(header, sc<uint32_t>(IMAGE_SIZE));
    appendLE(header, uint32_t{0}); // horizontal ppm
    appendLE(header, uint32_t{0}); // vertical ppm
    appendLE(header, uint32_t{0}); // palette colors
    appendLE(header, uint32_t{0}); // important colors

    if (!sink(header))
        return std::unexpected("saving bmp: failed to write");

    std::vector<uint8_t> row(ROW_SIZE);

    for (size_t y = view.height; y-- > 0;) {
        unpackPixels(view, 0, y, std::span{row}.first(view.width * 3), 3, CHANNEL_ORDER_BGRA);

        if (!sink(row))
            return std::unexpected("saving bmp: failed to write");
    }

    return {};
}
