#include "icons.hpp"

#include <adwaita.h>
#include <librsvg/rsvg.h>
#include <unordered_map>
#include <vector>

namespace snip {

namespace {

const std::unordered_map<std::string, std::string>& svg_map() {
    static const std::unordered_map<std::string, std::string> kMap = {
        {"new-snip", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M7 3H5a2 2 0 0 0-2 2v2m14-4h2a2 2 0 0 1 2 2v2M3 17v2a2 2 0 0 0 2 2h2m10 0h2a2 2 0 0 0 2-2v-2"/><path d="M12 8v8M8 12h8"/></svg>)"},
        {"mode-rect", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><rect x="4" y="4" width="16" height="16" rx="1.5" stroke-dasharray="3.2 2.4"/><path d="M18 15v6M15 18h6" stroke-dasharray="none"/></svg>)"},
        {"mode-freeform", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M8 19c-3.5-1-5-4.2-4-8s3.8-7 8-7 7.5 2.5 7 6.5c-.4 3-3.5 4.2-5 5.8-.9.9-1.2 2.8-2.6 3.2-1 .3-2.2-.1-3.4-.5z" stroke-dasharray="3.2 2.4"/></svg>)"},
        {"mode-window", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="4" width="18" height="16" rx="2"/><line x1="3" y1="9" x2="21" y2="9"/><circle cx="6.5" cy="6.5" r="0.7" fill="currentColor"/><circle cx="9.2" cy="6.5" r="0.7" fill="currentColor"/></svg>)"},
        {"mode-fullscreen", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="4" width="18" height="16" rx="2"/><path d="M7 11V8h3M17 13v3h-3"/></svg>)"},
        {"open-file", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/></svg>)"},
        {"touch-writing", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M8.5 13V5.5a1.5 1.5 0 0 1 3 0V11"/><path d="M11.5 11V9.5a1.5 1.5 0 0 1 3 0V12"/><path d="M14.5 12v-1a1.5 1.5 0 0 1 3 0v4.5a5.5 5.5 0 0 1-5.5 5.5h-.8a5.5 5.5 0 0 1-4.5-2.3l-2.3-3.2a1.5 1.5 0 0 1 2.2-2l1.9 1.6"/></svg>)"},
        {"ballpoint", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M17.5 3.5a2.1 2.1 0 0 1 3 3L8 19l-4.5 1.5L5 16z"/><path d="M14.5 6.5l3 3"/></svg>)"},
        {"pencil", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M16.5 3.5l4 4L8 20l-4.5 1L4.5 16.5z"/><path d="M13.5 6.5l4 4"/><path d="M4.5 16.5l3 3"/></svg>)"},
        {"highlighter", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M9 11l-5 5 4 4 5-5"/><path d="M21 5l-7.5 7.5-2-2L19 3z"/><path d="M3 20h6"/></svg>)"},
        {"eraser", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M20 20H8l-4.3-4.3a2 2 0 0 1 0-2.8l9.2-9.2a2 2 0 0 1 2.8 0l4.6 4.6a2 2 0 0 1 0 2.8L11.4 20"/><path d="M7.5 9.1l7.4 7.4"/></svg>)"},
        {"ruler", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M16 3l5 5L8 21l-5-5z"/><path d="M13.5 5.5l2 2M10.5 8.5l2.5 2.5M7.5 11.5l2 2"/></svg>)"},
        {"protractor", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M3 17a9 9 0 0 1 18 0z"/><path d="M8 17a4 4 0 0 1 8 0"/><path d="M12 8v2.5M7.5 10.2l1.4 1.8M16.5 10.2l-1.4 1.8"/></svg>)"},
        {"crop", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M6 2v14a2 2 0 0 0 2 2h14"/><path d="M18 22V8a2 2 0 0 0-2-2H2"/></svg>)"},
        {"undo", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M9 14L4 9l5-5"/><path d="M4 9h10a6 6 0 0 1 0 12h-3"/></svg>)"},
        {"redo", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M15 14l5-5-5-5"/><path d="M20 9H10a6 6 0 0 0 0 12h3"/></svg>)"},
        {"zoom", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="11" cy="11" r="7"/><path d="M21 21l-4.3-4.3"/><path d="M11 8v6M8 11h6"/></svg>)"},
        {"save", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M5 3h11l4 4v12a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2z"/><path d="M7 3v5h8V3"/><rect x="7" y="13" width="10" height="6" rx="1"/></svg>)"},
        {"copy", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><rect x="9" y="9" width="11" height="11" rx="2"/><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"/></svg>)"},
        {"share", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="18" cy="5" r="3"/><circle cx="6" cy="12" r="3"/><circle cx="18" cy="19" r="3"/><path d="M8.6 13.5l6.8 4M15.4 6.5l-6.8 4"/></svg>)"},
        {"more", R"(<svg viewBox="0 0 24 24" fill="currentColor"><circle cx="5" cy="12" r="1.8"/><circle cx="12" cy="12" r="1.8"/><circle cx="19" cy="12" r="1.8"/></svg>)"},
        {"close", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M18 6L6 18M6 6l12 12"/></svg>)"},
        {"check", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M20 6L9 17l-5-5"/></svg>)"},
        {"trash", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M3 6h18M8 6V4h8v2M6 6l1 14h10l1-14"/></svg>)"},
        {"back", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M19 12H5M12 19l-7-7 7-7"/></svg>)"},
        {"text-box", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M5 7V5h14v2"/><path d="M12 5v14"/><path d="M9 19h6"/></svg>)"},
        {"shape-rect", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><rect x="4" y="5" width="16" height="14" rx="1.5"/></svg>)"},
        {"shape-circle", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9"><circle cx="12" cy="12" r="8"/></svg>)"},
        {"shape-arrow", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"><path d="M5 19L19 5"/><path d="M11 5h8v8"/></svg>)"},
        {"blur", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><rect x="4" y="4" width="16" height="16" rx="2"/><path d="M4 9.3h16M4 14.7h16M9.3 4v16M14.7 4v16" opacity="0.55"/><rect x="9.3" y="9.3" width="5.4" height="5.4" fill="currentColor" stroke="none" opacity="0.38"/><rect x="4" y="4" width="5.3" height="5.3" fill="currentColor" stroke="none" opacity="0.22"/><rect x="14.7" y="14.7" width="5.3" height="5.3" fill="currentColor" stroke="none" opacity="0.62"/></svg>)"},
        {"ocr", R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M4 8V6a2 2 0 0 1 2-2h2M16 4h2a2 2 0 0 1 2 2v2M20 16v2a2 2 0 0 1-2 2h-2M8 20H6a2 2 0 0 1-2-2v-2"/><path d="M8 9h8M8 12h8M8 15h5"/></svg>)"},
    };
    return kMap;
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

std::string effective_color(const std::string& color) {
    if (!color.empty()) return color;
    AdwStyleManager* sm = adw_style_manager_get_default();
    return adw_style_manager_get_dark(sm) ? "#f3f4f6" : "#1f2937";
}

} // namespace

GdkTexture* render_svg_icon(const std::string& name, const std::string& color, int size) {
    const auto& map = svg_map();
    auto it = map.find(name);
    if (it == map.end()) return nullptr;
    std::string svg = replace_all(it->second, "currentColor", effective_color(color));

    GError* err = nullptr;
    RsvgHandle* handle = rsvg_handle_new_from_data(
        reinterpret_cast<const guint8*>(svg.data()), svg.size(), &err
    );
    if (!handle) {
        if (err) g_error_free(err);
        return nullptr;
    }

    int px = size * 2; // HiDPI crispness
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
    cairo_t* cr = cairo_create(surf);
    RsvgRectangle viewport{0.0, 0.0, static_cast<double>(px), static_cast<double>(px)};
    rsvg_handle_render_document(handle, cr, &viewport, &err);
    if (err) g_error_free(err);
    cairo_destroy(cr);
    g_object_unref(handle);

    // Cairo ARGB32 on little-endian is premultiplied BGRA
    int stride = cairo_image_surface_get_stride(surf);
    const unsigned char* data = cairo_image_surface_get_data(surf);
    GBytes* bytes = g_bytes_new(data, static_cast<gsize>(stride) * px);
    GdkMemoryTextureBuilder* builder = gdk_memory_texture_builder_new();
    gdk_memory_texture_builder_set_bytes(builder, bytes);
    gdk_memory_texture_builder_set_stride(builder, stride);
    gdk_memory_texture_builder_set_width(builder, px);
    gdk_memory_texture_builder_set_height(builder, px);
    gdk_memory_texture_builder_set_format(builder, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED);
    GdkTexture* tex = gdk_memory_texture_builder_build(builder);
    g_object_unref(builder);
    g_bytes_unref(bytes);
    cairo_surface_destroy(surf);
    return tex;
}

GtkWidget* make_icon_widget(const std::string& name, int size, const std::string& color) {
    GdkTexture* tex = render_svg_icon(name, color, size);
    GtkWidget* img = gtk_image_new_from_paintable(GDK_PAINTABLE(tex));
    if (tex) g_object_unref(tex);
    gtk_image_set_pixel_size(GTK_IMAGE(img), size);
    return img;
}

void update_icon_theme_color(GtkImage* img, const std::string& name, int size, const std::string& color) {
    GdkTexture* tex = render_svg_icon(name, color, size);
    gtk_image_set_from_paintable(img, GDK_PAINTABLE(tex));
    if (tex) g_object_unref(tex);
}

} // namespace snip
