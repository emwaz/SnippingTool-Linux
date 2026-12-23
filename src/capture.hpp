#pragma once

#include <cairo.h>
#include <gtk/gtk.h>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace snip {

struct RGBA {
    double r = 0.0, g = 0.0, b = 0.0, a = 1.0;
};

struct MonitorInfo {
    std::string name;
    int x = 0, y = 0;
    int width = 0, height = 0;
    double scale = 1.0;
    bool focused = false;
    int active_workspace_id = -1;

    double logical_width() const  { return width  / (scale > 0.0 ? scale : 1.0); }
    double logical_height() const { return height / (scale > 0.0 ? scale : 1.0); }
};

struct WindowRect {
    std::string address;
    std::string title;
    std::string app_class;
    double x = 0.0, y = 0.0, width = 0.0, height = 0.0;
    int workspace_id = -1;
    bool floating = false;
};

bool has_command(const std::string& cmd);
std::string detect_session_type(); // "wayland" | "x11" | "unknown"
std::string capture_backend_name();
bool is_tesseract_available();

RGBA parse_hex_color(const std::string& hex, double alpha = 1.0);
std::string gdk_rgba_to_hex(const GdkRGBA& rgba);
GdkRGBA hex_to_gdk_rgba(const std::string& hex, double alpha = 1.0);

std::vector<MonitorInfo> get_monitors();
std::optional<MonitorInfo> get_focused_monitor();
std::vector<WindowRect> get_visible_windows(const std::optional<MonitorInfo>& monitor);

cairo_surface_t* capture_monitor_surface(const std::optional<MonitorInfo>& monitor, std::string& err_out);
cairo_surface_t* capture_with_slurp(std::string& err_out);
cairo_surface_t* load_image_surface_from_file(const std::string& path, std::string& err_out);

cairo_surface_t* crop_rect_surface(
    cairo_surface_t* src, double x1, double y1, double x2, double y2, double sx = 1.0, double sy = 1.0
);
cairo_surface_t* crop_freeform_surface(
    cairo_surface_t* src, const std::vector<std::pair<double, double>>& pts, double sx = 1.0, double sy = 1.0
);

std::vector<uint8_t> surface_to_png_bytes(cairo_surface_t* surf);
bool save_surface_to_file(cairo_surface_t* surf, const std::string& path, std::string& err_out);
GdkTexture* surface_to_gdk_texture(cairo_surface_t* surf);

bool copy_png_to_clipboard(const std::vector<uint8_t>& png_bytes);
bool copy_text_to_clipboard(const std::string& text);
bool run_ocr_on_png_bytes(const std::vector<uint8_t>& png_bytes, const std::string& lang, std::string& text_out, std::string& err_out);
void send_notification(const std::string& title, const std::string& body = "");

} // namespace snip
