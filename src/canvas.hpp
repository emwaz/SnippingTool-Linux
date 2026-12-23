#pragma once

#include <cairo.h>
#include <gtk/gtk.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace snip {

struct Point { double x = 0.0, y = 0.0; };
struct Rect  { double x = 0.0, y = 0.0, w = 1.0, h = 1.0; };

enum class AnnKind {
    Ballpoint,
    Pencil,
    Highlighter,
    Rect,
    Circle,
    Arrow,
    Blur,
    Text,
};

struct Annotation {
    AnnKind kind = AnnKind::Ballpoint;
    std::string color = "#e81123";
    double size = 4.0;          // stroke width, blur strength, or font size
    bool fill = false;          // shapes: filled (translucent); text: bold
    std::string blur_mode;      // "pixelate" | "blur"
    std::string text;           // for AnnKind::Text
    std::vector<Point> points;  // freehand points OR [start, end] for shapes/arrow/blur OR [anchor] for text
    uint32_t seed = 0;

    // Cached processed patch for AnnKind::Blur (rendered in base image space)
    mutable std::shared_ptr<cairo_surface_t> blur_cache;
};

struct HistoryState {
    std::vector<Annotation> items;
    Rect crop_box;
};

struct RulerState {
    bool enabled = false;
    double cx = 0.0, cy = 0.0;
    double angle = 0.0;
    double length = 640.0;
    double thickness = 68.0;
};

struct ProtractorState {
    bool enabled = false;
    double cx = 0.0, cy = 0.0;
    double radius = 150.0;
};

class SnipCanvas {
public:
    static constexpr double kMinCropSize = 16.0;

    SnipCanvas(
        std::function<void()> on_state_change,
        std::function<void(bool)> on_crop_mode_change,
        std::function<void(double)> on_zoom_change,
        std::function<void(double ix, double iy, double wx, double wy)> on_text_request
    );
    ~SnipCanvas();

    GtkWidget* widget() const { return drawing_; }

    // Tool params
    std::string active_tool = "ballpoint"; // ballpoint|pencil|highlighter|eraser|rect|circle|arrow|blur|text
    std::string ballpoint_color = "#e81123";
    double ballpoint_size = 4.0;
    std::string pencil_color = "#222222";
    double pencil_size = 3.0;
    std::string highlighter_color = "#fff100";
    double highlighter_size = 18.0;

    std::string shape_color = "#e81123";
    double shape_size = 3.0;
    bool shape_fill = false;

    std::string text_color = "#e81123";
    double text_size = 24.0;
    bool text_bold = true;

    std::string blur_mode = "pixelate"; // pixelate | blur
    double blur_strength = 14.0;

    bool outline_enabled = false;
    std::string outline_color = "#e81123";
    int outline_thickness = 2;

    RulerState ruler;
    ProtractorState protractor;

    bool has_image() const { return base_surface_ != nullptr; }
    bool is_dirty() const { return dirty_; }
    void mark_dirty() { dirty_ = true; emit_state(); }
    void mark_clean() { dirty_ = false; emit_state(); }
    bool can_undo() const { return !undo_stack_.empty(); }
    bool can_redo() const { return !redo_stack_.empty(); }
    bool crop_mode() const { return crop_mode_; }
    double zoom() const { return get_effective_zoom(); }
    std::pair<int, int> image_dimensions() const;

    void load_surface(cairo_surface_t* surf);
    void set_tool(const std::string& tool);
    void set_outline(bool enabled, const std::string& color, int thickness);
    bool toggle_ruler(std::optional<bool> enabled = std::nullopt);
    bool toggle_protractor(std::optional<bool> enabled = std::nullopt);
    void rotate_ruler(double delta_deg);
    void reset_ruler();
    void add_text_annotation(double ix, double iy, const std::string& text);
    void erase_all_ink();
    void undo();
    void redo();
    void enter_crop_mode();
    void apply_crop();
    void cancel_crop();
    void set_zoom_fit();
    void set_zoom(double value);
    void zoom_by(double factor, std::optional<Point> anchor_widget = std::nullopt);

    cairo_surface_t* render_final_surface() const;
    std::vector<uint8_t> render_png_bytes() const;

private:
    GtkWidget* drawing_ = nullptr;
    std::function<void()> on_state_change_;
    std::function<void(bool)> on_crop_mode_change_;
    std::function<void(double)> on_zoom_change_;
    std::function<void(double, double, double, double)> on_text_request_;

    cairo_surface_t* base_surface_ = nullptr;
    int img_w_ = 0, img_h_ = 0;
    Rect crop_box_{0, 0, 1, 1};
    std::optional<Rect> pending_crop_;
    bool crop_mode_ = false;
    std::string crop_handle_;
    Point crop_drag_start_img_{0, 0};
    Rect crop_drag_orig_box_{0, 0, 1, 1};

    std::vector<Annotation> items_;
    std::optional<Annotation> active_item_;
    std::vector<HistoryState> undo_stack_;
    std::vector<HistoryState> redo_stack_;
    bool dirty_ = false;
    uint32_t seed_counter_ = 1;

    std::string dragging_aid_;
    Point aid_drag_offset_{0, 0};
    std::string snap_kind_;
    double snap_val_ = 0.0;

    double zoom_ = 1.0;
    bool fit_mode_ = true;
    double pan_x_ = 0.0, pan_y_ = 0.0;
    bool panning_ = false;
    Point pan_start_offset_{0, 0};
    bool space_held_ = false;
    Point last_pointer_{0, 0};
    double ruler_scroll_accum_ = 0.0;
    double protractor_scroll_accum_ = 0.0;
    std::optional<double> hover_ruler_side_;

    Rect active_view_box() const;
    double get_effective_zoom() const;
    Point widget_to_img(double wx, double wy) const;
    Point img_to_widget(double ix, double iy) const;

    HistoryState snapshot() const;
    void push_undo();
    void emit_state();
    void notify_zoom();
    bool is_freehand_tool(const std::string& t) const;
    bool is_drag_shape_tool(const std::string& t) const;

    bool point_in_ruler(double ix, double iy) const;
    std::optional<double> ruler_snap_side(double ix, double iy) const;
    bool point_in_protractor(double ix, double iy) const;
    bool protractor_snap(double ix, double iy) const;
    Point apply_snap(double ix, double iy) const;
    std::string hit_test_crop_handle(double wx, double wy) const;
    bool hit_test_item(const Annotation& item, double ix, double iy, double tol) const;
    bool erase_at(double ix, double iy);
    void update_cursor(double wx, double wy);

    std::shared_ptr<cairo_surface_t> make_blur_patch(const Rect& r, const std::string& mode, double strength) const;
    void draw(cairo_t* cr, int width, int height) const;
    void draw_checkerboard(cairo_t* cr, double x, double y, double w, double h, int cell = 12) const;
    void draw_item(cairo_t* cr, const Annotation& item, bool is_preview = false) const;
    static void trace_smooth_path(cairo_t* cr, const std::vector<Point>& pts);
    static void draw_text_item(cairo_t* cr, const Annotation& item);
    void draw_ruler(cairo_t* cr, double zoom) const;
    void draw_protractor(cairo_t* cr, double zoom) const;
    void draw_crop_overlay(cairo_t* cr, double left, double top, double draw_w, double draw_h) const;
};

} // namespace snip
