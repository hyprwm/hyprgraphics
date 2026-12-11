#include "Svg.hpp"
#include "../../helpers/Memory.hpp"
#include <filesystem>
#include <fstream>
#include <librsvg/rsvg.h>
#include <hyprutils/utils/ScopeGuard.hpp>
#include <hyprutils/string/String.hpp>

using namespace Hyprgraphics;
using namespace Hyprutils::Utils;
using namespace Hyprutils::Math;
using namespace Hyprutils::String;

static std::optional<std::string> readFileAsString(const std::string& path) {
    std::error_code ec;

    if (!std::filesystem::exists(path, ec) || ec)
        return std::nullopt;

    std::ifstream file(path);
    if (!file.good())
        return std::nullopt;

    return trim(std::string((std::istreambuf_iterator<char>(file)), (std::istreambuf_iterator<char>())));
}

static bool applyStylesheet(RsvgHandle* handle, const std::optional<std::string>& stylesheet) {
    if (!stylesheet)
        return true;

    GError*    error = nullptr;
    const bool OK    = rsvg_handle_set_stylesheet(handle, rc<const guint8*>(stylesheet->data()), stylesheet->size(), &error);

    if (error)
        g_error_free(error);

    return OK;
}

std::expected<SP<CPixelBuffer>, std::string> SVG::decode(const std::string& path, const Vector2D& size, const std::optional<std::string>& stylesheet) {
    if (!std::filesystem::exists(path))
        return std::unexpected("loading svg: file doesn't exist");

    const auto FILE = readFileAsString(path);

    if (!FILE)
        return std::unexpected("loading svg: file doesn't exist / inaccessible");

    return decode(std::span{rc<const uint8_t*>(FILE->data()), FILE->size()}, size, stylesheet);
}

std::expected<SP<CPixelBuffer>, std::string> SVG::decode(std::span<const uint8_t> data, const Vector2D& size, const std::optional<std::string>& stylesheet) {
    if (size.x < 1 || size.y < 1)
        return std::unexpected("loading svg: invalid size");

    auto pixels = CPixelBuffer::create(size);
    if (!pixels)
        return std::unexpected("loading svg: " + pixels.error());

    GError*     error  = nullptr;
    RsvgHandle* handle = rsvg_handle_new_from_data(data.data(), data.size(), &error);

    if (!handle) {
        if (error)
            g_error_free(error);

        return std::unexpected("loading svg: rsvg failed to read data");
    }

    CScopeGuard x([handle] { g_object_unref(handle); });

    if (!applyStylesheet(handle, stylesheet))
        return std::unexpected("loading svg: rsvg failed to parse the stylesheet");

    // rsvg can only draw with cairo, have it draw into our pixels
    const auto          SURFACE = surfaceOf(*pixels);
    const auto          CAIRO   = cairo_create(SURFACE);
    const RsvgRectangle RECT    = {0, 0, size.x, size.y};
    const bool          OK      = rsvg_handle_render_document(handle, CAIRO, &RECT, &error);

    cairo_destroy(CAIRO);
    cairo_surface_flush(SURFACE);
    cairo_surface_destroy(SURFACE);

    if (error)
        g_error_free(error);

    if (!OK)
        return std::unexpected("loading svg: rsvg failed to render");

    return pixels;
}
