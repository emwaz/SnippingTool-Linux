#pragma once

#include "capture.hpp"

#include <cairo.h>
#include <gtk/gtk.h>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace snip {

class SnipOverlay {
public:
    using CaptureCb = std::function<void(cairo_surface_t* surf, const std::string& mode)>;
    using CancelCb  = std::function<void()>;

    // Takes ownership of screenshot (ref destroyed on close)
    SnipOverlay(
        GtkApplication* app,
        cairo_surface_t* screenshot,
        std::optional<MonitorInfo> monitor,
        const std::string& initial_mode,
        CaptureCb on_captured,
        CancelCb on_cancel
    );
    ~SnipOverlay();

    void present();
    void close();

private:
    GtkWidget* window_ = nullptr;
    GtkWidget* drawing_ = nullptr;
    GtkWidget* hint_label_ = nullptr;
    GtkToggleButton* btn_rect_ = nullptr;
    GtkToggleButton* btn_freeform_ = nullptr;
    GtkToggleButton* btn_window_ = nullptr;

    cairo_surface_t* screenshot_ = nullptr;
    std::optional<MonitorInfo> monitor_;
    std::string mode_ = "rect";
    CaptureCb on_captured_;
    CancelCb on_cancel_;
    bool finished_ = false;
    bool setting_mode_ = false;

    std::vector<WindowRect> windows_;
    int hovered_idx_ = -1;

    bool dragging_ = false;
    double start_x_ = 0.0, start_y_ = 0.0;
    double cur_x_ = 0.0, cur_y_ = 0.0;
    std::vector<std::pair<double, double>> freeform_pts_;

    void build_ui(GtkApplication* app);
    void enter_fullscreen();
    void set_mode(const std::string& mode);
    void update_cursor();
    void update_hint();
    void scale_factors(double& sx, double& sy) const;
    int hit_test_window(double x, double y) const;
    void capture_fullscreen();
    void finish_capture(cairo_surface_t* out, const std::string& mode);
    void cancel();
    void draw(cairo_t* cr, int width, int height);
    void draw_badge(cairo_t* cr, const std::string& text, double x, double y);
};

class DelayCountdownWindow {
public:
    DelayCountdownWindow(
        GtkApplication* app,
        int seconds,
        std::function<void()> on_done,
        std::function<void()> on_cancel
    );
    ~DelayCountdownWindow();

    void present();
    void close();

private:
    GtkWidget* window_ = nullptr;
    GtkWidget* label_ = nullptr;
    int remaining_ = 3;
    guint timer_id_ = 0;
    bool cancelled_ = false;
    std::function<void()> on_done_;
    std::function<void()> on_cancel_;

    void update_label();
    static gboolean on_tick(gpointer user_data);
};

} // namespace snip
