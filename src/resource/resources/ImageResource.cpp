#include <hyprgraphics/image/Image.hpp>
#include <hyprgraphics/resource/resources/ImageResource.hpp>
#include <hyprutils/memory/Atomic.hpp>
#include <hyprutils/memory/Casts.hpp>

#include <cairo/cairo.h>
#include <pango/pangocairo.h>

using namespace Hyprgraphics;
using namespace Hyprutils::Memory;

CImageResource::CImageResource(const std::string& path) : m_path(path) {
    ;
}

CImageResource::CImageResource(const std::string& svg, const Hyprutils::Math::Vector2D& size, const SImageAdditionalData& additionalData) :
    m_path(svg), m_svgSize(size), m_additionalData(additionalData) {
    ;
}

CImageResource::CImageResource(const std::span<const uint8_t>& data, const Hyprutils::Math::Vector2D& size, const SImageAdditionalData& additionalData) :
    m_svgSize(size), m_data(data), m_additionalData(additionalData) {
    ;
}

void CImageResource::render() {
    m_image = !m_data.empty() ? makeShared<CImage>(m_data, IMAGE_FORMAT_AUTO, m_svgSize, m_additionalData) : makeShared<CImage>(m_path, m_svgSize, m_additionalData);

    m_asset.buffer    = m_image->buffer();
    m_asset.pixelSize = m_asset.buffer ? m_asset.buffer->size() : Hyprutils::Math::Vector2D{};

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    m_asset.cairoSurface = m_image->cairoSurface();
#pragma GCC diagnostic pop
}

CSharedPointer<CImage> CImageResource::image() {
    return m_image;
}
