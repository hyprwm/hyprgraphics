#include <hyprgraphics/resource/resources/StaticImageResource.hpp>
#include <hyprutils/memory/Atomic.hpp>
#include <hyprutils/memory/Casts.hpp>

#include <cairo/cairo.h>
#include <pango/pangocairo.h>

using namespace Hyprgraphics;
using namespace Hyprutils::Memory;

CStaticImageResource::CStaticImageResource(const std::span<const uint8_t> data, eImageFormat format) : m_data(data), m_format(format) {
    ;
}

void CStaticImageResource::render() {
    m_image = makeShared<CImage>(m_data, m_format);

    m_asset.buffer    = m_image->buffer();
    m_asset.pixelSize = m_asset.buffer ? m_asset.buffer->size() : Hyprutils::Math::Vector2D{};

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    m_asset.cairoSurface = m_image->cairoSurface();
#pragma GCC diagnostic pop
}

CSharedPointer<CImage> CStaticImageResource::image() {
    return m_image;
}
