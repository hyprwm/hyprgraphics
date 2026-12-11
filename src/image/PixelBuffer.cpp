#include <hyprgraphics/image/PixelBuffer.hpp>
#include "../helpers/Memory.hpp"
#include "utils/Pixels.hpp"

#include <bit>
#include <climits>

using namespace Hyprgraphics;
using namespace Hyprutils::Math;

// keeps them usable as cairo surfaces, and stops bogus image headers from allocating huge buffers
constexpr size_t                             MAX_ALLOCATED_DIMENSION = 32767;

std::expected<SP<CPixelBuffer>, std::string> Hyprgraphics::CPixelBuffer::create(const Vector2D& size, ePixelFormat format) {
    if (!(size.x >= 1 && size.y >= 1 && size.x <= MAX_ALLOCATED_DIMENSION && size.y <= MAX_ALLOCATED_DIMENSION))
        return std::unexpected("invalid pixel buffer size");

    const size_t WIDTH  = size.x;
    const size_t HEIGHT = size.y;

    return create(std::vector<uint8_t>(WIDTH * HEIGHT * BYTES_PER_PIXEL), size, format);
}

std::expected<SP<CPixelBuffer>, std::string> Hyprgraphics::CPixelBuffer::create(std::vector<uint8_t>&& data, const Vector2D& size, ePixelFormat format, size_t stride) {
    auto buffer = fromView({.data = data, .size = size, .stride = stride, .format = format});
    if (!buffer)
        return buffer;

    // moving keeps the allocation, so the view stays valid
    (*buffer)->m_owned = std::move(data);

    return buffer;
}

std::expected<SP<CPixelBuffer>, std::string> Hyprgraphics::CPixelBuffer::borrow(const SPixelBufferView& view) {
    return fromView(view);
}

std::expected<SP<CPixelBuffer>, std::string> Hyprgraphics::CPixelBuffer::fromView(const SPixelBufferView& view) {
    constexpr double MAX_SIZE = INT_MAX / BYTES_PER_PIXEL;

    if (std::endian::native != std::endian::little)
        return std::unexpected("pixel buffers are only supported on little endian");

    if (!(view.size.x >= 1 && view.size.y >= 1 && view.size.x <= MAX_SIZE && view.size.y <= MAX_SIZE))
        return std::unexpected("invalid pixel buffer size");

    const size_t WIDTH     = view.size.x;
    const size_t HEIGHT    = view.size.y;
    const size_t ROW_BYTES = WIDTH * BYTES_PER_PIXEL;
    const size_t STRIDE    = view.stride ? view.stride : ROW_BYTES;

    if (STRIDE < ROW_BYTES || STRIDE > INT_MAX || STRIDE % BYTES_PER_PIXEL != 0)
        return std::unexpected("invalid pixel buffer stride");

    if (view.data.size() < (STRIDE * (HEIGHT - 1)) + ROW_BYTES)
        return std::unexpected("pixel buffer is too small for its size and stride");

    if (rc<uintptr_t>(view.data.data()) % BYTES_PER_PIXEL != 0)
        return std::unexpected("pixel buffer is not aligned to 4 bytes");

    auto buffer      = SP<CPixelBuffer>(new CPixelBuffer());
    buffer->m_data   = {cc<uint8_t*>(view.data.data()), view.data.size()};
    buffer->m_size   = {sc<double>(WIDTH), sc<double>(HEIGHT)};
    buffer->m_stride = STRIDE;
    buffer->m_format = view.format;

    return buffer;
}

std::span<uint8_t> Hyprgraphics::CPixelBuffer::data() {
    return m_data;
}

Vector2D Hyprgraphics::CPixelBuffer::size() const {
    return m_size;
}

size_t Hyprgraphics::CPixelBuffer::stride() const {
    return m_stride;
}

ePixelFormat Hyprgraphics::CPixelBuffer::format() const {
    return m_format;
}

bool Hyprgraphics::CPixelBuffer::hasAlpha() const {
    return pixelFormatHasAlpha(m_format);
}

bool Hyprgraphics::CPixelBuffer::borrowed() const {
    return m_owned.empty();
}

SPixelBufferView Hyprgraphics::CPixelBuffer::view() const {
    return {.data = m_data, .size = m_size, .stride = m_stride, .format = m_format};
}
