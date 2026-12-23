#include "overlay.hpp"
#include "icons.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snip {

namespace {

constexpr double kPi = 3.14159265358979323846;

gboolean idle_delete_overlay(gpointer data) {
    delete static_cast<SnipOverlay*>(data);
    return G_SOURCE_REMOVE;
}

gboolean idle_delete_countdown(gpointer data) {
    delete static_cast<DelayCountdownWindow*>(data);
    return G_SOURCE_REMOVE;
}

} // namespace

SnipOverlay::SnipOverlay(
    GtkApplication* app,
    cairo_surface_t* screenshot,
    std::optional<MonitorInfo> monitor,
    const std::string& initial_mode,
    CaptureCb on_captured,
    CancelCb on_cancel
)
    : screenshot_(screenshot),
      monitor_(std::move(monitor)),
      mode_((initial_mode == "freeform" || initial_mode == "window") ? initial_mode : "rect"),
      on_captured_(std::move(on_captured)),
      on_cancel_(std::move(on_cancel)) {
    windows_ = get_visible_windows(monitor_);
    build_ui(app);
}

SnipOverlay::~SnipOverlay() {
    if (screenshot_) {
        cairo_surface_destroy(screenshot_);
        screenshot_ = nullptr;
    }
}

void SnipOverlay::build_ui(GtkApplication* app) {
    window_ = gtk_window_new();
    gtk_window_set_application(GTK_WINDOW(window_), app);
    gtk_window_set_title(GTK_WINDOW(window_), "Snip & Sketch Overlay");
    gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window_), TRUE); // avoids Hyprland 200x200 collapse
    gtk_widget_add_css_class(window_, "snip-overlay-window");

    int init_w = 1920, init_h = 1080;
    if (monitor_ && monitor_->width > 0 && monitor_->height > 0) {
        init_w = std::max(1, static_cast<int>(std::llround(monitor_->logical_width())));
        init_h = std::max(1, static_cast<int>(std::llround(monitor_->logical_height())));
    } else if (screenshot_) {
        init_w = std::max(1, cairo_image_surface_get_width(screenshot_));
        init_h = std::max(1, cairo_image_surface_get_height(screenshot_));
    }
    gtk_window_set_default_size(GTK_WINDOW(window_), init_w, init_h);

    GtkWidget* overlay = gtk_overlay_new();
    gtk_widget_set_hexpand(overlay, TRUE);
    gtk_widget_set_vexpand(overlay, TRUE);
    gtk_window_set_child(GTK_WINDOW(window_), overlay);

    drawing_ = gtk_drawing_area_new();
    gtk_widget_set_hexpand(drawing_, TRUE);
    gtk_widget_set_vexpand(drawing_, TRUE);
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(drawing_), init_w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(drawing_), init_h);
    gtk_widget_set_can_focus(drawing_, TRUE);
    gtk_drawing_area_set_draw_func(
        GTK_DRAWING_AREA(drawing_),
        [](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
            static_cast<SnipOverlay*>(data)->draw(cr, w, h);
        },
        this, nullptr
    );
    gtk_overlay_set_child(GTK_OVERLAY(overlay), drawing_);

    // Top-center floating mode bar
    GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(bar, "snip-mode-bar");
    gtk_widget_set_halign(bar, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(bar, GTK_ALIGN_START);
    gtk_widget_set_margin_top(bar, 18);

    auto make_mode_btn = [&](const char* icon, const char* tip, const char* mode_name) -> GtkToggleButton* {
        GtkWidget* btn = gtk_toggle_button_new();
        gtk_button_set_child(GTK_BUTTON(btn), make_icon_widget(icon, 20, "#f3f4f6"));
        gtk_widget_set_tooltip_text(btn, tip);
        gtk_widget_add_css_class(btn, "snip-mode-btn");
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(btn), mode_ == mode_name);
        g_object_set_data_full(G_OBJECT(btn), "mode-name", g_strdup(mode_name), g_free);
        g_signal_connect(btn, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer data) {
            auto* self = static_cast<SnipOverlay*>(data);
            if (self->setting_mode_) return;
            const char* m = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "mode-name"));
            if (!gtk_toggle_button_get_active(b)) {
                if (self->mode_ == m) gtk_toggle_button_set_active(b, TRUE);
                return;
            }
            self->set_mode(m);
        }), this);
        gtk_box_append(GTK_BOX(bar), btn);
        return GTK_TOGGLE_BUTTON(btn);
    };

    btn_rect_     = make_mode_btn("mode-rect", "Rectangular Snip (R)", "rect");
    btn_freeform_ = make_mode_btn("mode-freeform", "Freeform Snip (F)", "freeform");
    btn_window_   = make_mode_btn("mode-window", "Window Snip (W)", "window");

    GtkWidget* fs_btn = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(fs_btn), make_icon_widget("mode-fullscreen", 20, "#f3f4f6"));
    gtk_widget_set_tooltip_text(fs_btn, "Fullscreen Snip (Enter / S)");
    gtk_widget_add_css_class(fs_btn, "snip-mode-btn");
    g_signal_connect(fs_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipOverlay*>(data)->capture_fullscreen();
    }), this);
    gtk_box_append(GTK_BOX(bar), fs_btn);

    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_add_css_class(sep, "snip-mode-sep");
    gtk_box_append(GTK_BOX(bar), sep);

    GtkWidget* close_btn = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(close_btn), make_icon_widget("close", 18, "#f3f4f6"));
    gtk_widget_set_tooltip_text(close_btn, "Close Snipping Bar (Esc)");
    gtk_widget_add_css_class(close_btn, "snip-mode-btn");
    gtk_widget_add_css_class(close_btn, "snip-mode-close");
    g_signal_connect(close_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipOverlay*>(data)->cancel();
    }), this);
    gtk_box_append(GTK_BOX(bar), close_btn);

    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), bar);

    // Bottom hint pill
    hint_label_ = gtk_label_new("");
    gtk_widget_add_css_class(hint_label_, "snip-hint-pill");
    gtk_widget_set_halign(hint_label_, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(hint_label_, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(hint_label_, 22);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), hint_label_);
    update_hint();

    // Drag gesture
    GtkGesture* drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 1);
    auto on_drag_begin = +[](GtkGestureDrag*, double x, double y, gpointer data) {
        auto* self = static_cast<SnipOverlay*>(data);
        self->dragging_ = true;
        self->start_x_ = self->cur_x_ = x;
        self->start_y_ = self->cur_y_ = y;
        if (self->mode_ == "freeform") {
            self->freeform_pts_ = {{x, y}};
        } else if (self->mode_ == "window") {
            self->hovered_idx_ = self->hit_test_window(x, y);
        }
        gtk_widget_queue_draw(self->drawing_);
    };
    auto on_drag_update = +[](GtkGestureDrag*, double ox, double oy, gpointer data) {
        auto* self = static_cast<SnipOverlay*>(data);
        if (!self->dragging_) return;
        double nx = self->start_x_ + ox;
        double ny = self->start_y_ + oy;
        self->cur_x_ = nx;
        self->cur_y_ = ny;
        if (self->mode_ == "freeform" && !self->freeform_pts_.empty()) {
            auto [lx, ly] = self->freeform_pts_.back();
            if (std::hypot(nx - lx, ny - ly) >= 2.0) {
                self->freeform_pts_.push_back({nx, ny});
            }
        }
        gtk_widget_queue_draw(self->drawing_);
    };
    auto on_drag_end = +[](GtkGestureDrag*, double ox, double oy, gpointer data) {
        auto* self = static_cast<SnipOverlay*>(data);
        if (!self->dragging_) return;
        self->dragging_ = false;
        double nx = self->start_x_ + ox;
        double ny = self->start_y_ + oy;
        self->cur_x_ = nx;
        self->cur_y_ = ny;
        double sx = 1.0, sy = 1.0;
        self->scale_factors(sx, sy);

        if (self->mode_ == "window") {
            int idx = self->hit_test_window(nx, ny);
            if (idx < 0) idx = self->hovered_idx_;
            if (idx >= 0 && idx < static_cast<int>(self->windows_.size())) {
                const auto& win = self->windows_[idx];
                auto* cropped = crop_rect_surface(self->screenshot_, win.x, win.y, win.x + win.width, win.y + win.height, sx, sy);
                self->finish_capture(cropped, "window");
            } else {
                gtk_widget_queue_draw(self->drawing_);
            }
            return;
        }
        if (self->mode_ == "rect") {
            if (std::abs(nx - self->start_x_) < 4.0 || std::abs(ny - self->start_y_) < 4.0) {
                gtk_widget_queue_draw(self->drawing_);
                return;
            }
            auto* cropped = crop_rect_surface(self->screenshot_, self->start_x_, self->start_y_, nx, ny, sx, sy);
            self->finish_capture(cropped, "rect");
            return;
        }
        if (self->mode_ == "freeform") {
            self->freeform_pts_.push_back({nx, ny});
            auto* cropped = crop_freeform_surface(self->screenshot_, self->freeform_pts_, sx, sy);
            if (cropped) {
                self->finish_capture(cropped, "freeform");
            } else {
                self->freeform_pts_.clear();
                gtk_widget_queue_draw(self->drawing_);
            }
        }
    };
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), this);
    g_signal_connect(drag, "drag-update", G_CALLBACK(on_drag_update), this);
    g_signal_connect(drag, "drag-end", G_CALLBACK(on_drag_end), this);
    gtk_widget_add_controller(drawing_, GTK_EVENT_CONTROLLER(drag));

    // Motion
    GtkEventController* motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(+[](GtkEventControllerMotion*, double x, double y, gpointer data) {
        auto* self = static_cast<SnipOverlay*>(data);
        if (self->mode_ == "window" && !self->dragging_) {
            int hit = self->hit_test_window(x, y);
            if (hit != self->hovered_idx_) {
                self->hovered_idx_ = hit;
                gtk_widget_queue_draw(self->drawing_);
            }
        }
    }), this);
    gtk_widget_add_controller(drawing_, motion);

    // Right-click cancel
    GtkGesture* rclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rclick), 3);
    g_signal_connect(rclick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double, double, gpointer data) {
        static_cast<SnipOverlay*>(data)->cancel();
    }), this);
    gtk_widget_add_controller(drawing_, GTK_EVENT_CONTROLLER(rclick));

    // Keyboard shortcuts
    GtkEventController* keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer data) -> gboolean {
        auto* self = static_cast<SnipOverlay*>(data);
        switch (keyval) {
            case GDK_KEY_Escape: self->cancel(); return TRUE;
            case GDK_KEY_r: case GDK_KEY_R: self->set_mode("rect"); return TRUE;
            case GDK_KEY_f: case GDK_KEY_F: self->set_mode("freeform"); return TRUE;
            case GDK_KEY_w: case GDK_KEY_W: self->set_mode("window"); return TRUE;
            case GDK_KEY_s: case GDK_KEY_S:
            case GDK_KEY_Return: case GDK_KEY_KP_Enter:
                self->capture_fullscreen(); return TRUE;
            default: return FALSE;
        }
    }), this);
    gtk_widget_add_controller(window_, keys);

    update_cursor();
    enter_fullscreen();
    gtk_widget_grab_focus(drawing_);
}

void SnipOverlay::enter_fullscreen() {
    GdkDisplay* display = gdk_display_get_default();
    if (display && monitor_ && !monitor_->name.empty()) {
        GListModel* mons = gdk_display_get_monitors(display);
        guint n = g_list_model_get_n_items(mons);
        for (guint i = 0; i < n; ++i) {
            auto* gmon = GDK_MONITOR(g_list_model_get_item(mons, i));
            const char* conn = gmon ? gdk_monitor_get_connector(gmon) : nullptr;
            bool match = conn && (monitor_->name == conn);
            if (match) {
                gtk_window_fullscreen_on_monitor(GTK_WINDOW(window_), gmon);
                g_object_unref(gmon);
                return;
            }
            if (gmon) g_object_unref(gmon);
        }
    }
    gtk_window_fullscreen(GTK_WINDOW(window_));
}

void SnipOverlay::present() {
    if (window_) gtk_window_present(GTK_WINDOW(window_));
}

void SnipOverlay::close() {
    if (window_) {
        gtk_window_close(GTK_WINDOW(window_));
        window_ = nullptr;
    }
}

void SnipOverlay::set_mode(const std::string& mode) {
    mode_ = mode;
    dragging_ = false;
    freeform_pts_.clear();
    hovered_idx_ = -1;
    setting_mode_ = true;
    gtk_toggle_button_set_active(btn_rect_, mode == "rect");
    gtk_toggle_button_set_active(btn_freeform_, mode == "freeform");
    gtk_toggle_button_set_active(btn_window_, mode == "window");
    setting_mode_ = false;
    update_cursor();
    update_hint();
    gtk_widget_queue_draw(drawing_);
}

void SnipOverlay::update_cursor() {
    const char* name = (mode_ == "window") ? "pointer" : "crosshair";
    GdkCursor* c = gdk_cursor_new_from_name(name, nullptr);
    gtk_widget_set_cursor(drawing_, c);
    if (c) g_object_unref(c);
}

void SnipOverlay::update_hint() {
    if (mode_ == "rect") {
        gtk_label_set_text(GTK_LABEL(hint_label_), "Drag to select a rectangular area  •  Esc to cancel");
    } else if (mode_ == "freeform") {
        gtk_label_set_text(GTK_LABEL(hint_label_), "Draw around the area you want to capture  •  Esc to cancel");
    } else {
        gtk_label_set_text(
            GTK_LABEL(hint_label_),
            windows_.empty()
                ? "No Hyprland windows detected — try Rectangular or Fullscreen mode"
                : "Click a window to capture it  •  Esc to cancel"
        );
    }
}

void SnipOverlay::scale_factors(double& sx, double& sy) const {
    int w = std::max(1, gtk_widget_get_width(drawing_));
    int h = std::max(1, gtk_widget_get_height(drawing_));
    sx = static_cast<double>(cairo_image_surface_get_width(screenshot_)) / w;
    sy = static_cast<double>(cairo_image_surface_get_height(screenshot_)) / h;
}

int SnipOverlay::hit_test_window(double x, double y) const {
    for (size_t i = 0; i < windows_.size(); ++i) {
        const auto& w = windows_[i];
        if (x >= w.x && x <= w.x + w.width && y >= w.y && y <= w.y + w.height) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void SnipOverlay::capture_fullscreen() {
    int w = cairo_image_surface_get_width(screenshot_);
    int h = cairo_image_surface_get_height(screenshot_);
    cairo_surface_t* copy = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t* cr = cairo_create(copy);
    cairo_set_source_surface(cr, screenshot_, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    finish_capture(copy, "fullscreen");
}

void SnipOverlay::finish_capture(cairo_surface_t* out, const std::string& mode) {
    if (finished_) {
        if (out) cairo_surface_destroy(out);
        return;
    }
    finished_ = true;
    auto cb = std::move(on_captured_);
    close();
    if (cb) cb(out, mode);
    else if (out) cairo_surface_destroy(out);
    g_idle_add(idle_delete_overlay, this);
}

void SnipOverlay::cancel() {
    if (finished_) return;
    finished_ = true;
    auto cb = std::move(on_cancel_);
    close();
    if (cb) cb();
    g_idle_add(idle_delete_overlay, this);
}

void SnipOverlay::draw(cairo_t* cr, int width, int height) {
    if (!screenshot_ || width <= 0 || height <= 0) return;
    double sx = static_cast<double>(width) / cairo_image_surface_get_width(screenshot_);
    double sy = static_cast<double>(height) / cairo_image_surface_get_height(screenshot_);

    cairo_save(cr);
    cairo_scale(cr, sx, sy);
    cairo_set_source_surface(cr, screenshot_, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);

    // Dim veil
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.48);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_fill(cr);

    if (mode_ == "rect" && dragging_) {
        double x = std::min(start_x_, cur_x_);
        double y = std::min(start_y_, cur_y_);
        double w = std::abs(cur_x_ - start_x_);
        double h = std::abs(cur_y_ - start_y_);
        if (w > 1 && h > 1) {
            cairo_save(cr);
            cairo_rectangle(cr, x, y, w, h);
            cairo_clip(cr);
            cairo_scale(cr, sx, sy);
            cairo_set_source_surface(cr, screenshot_, 0, 0);
            cairo_paint(cr);
            cairo_restore(cr);

            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95);
            cairo_set_line_width(cr, 1.5);
            cairo_rectangle(cr, x + 0.5, y + 0.5, std::max(0.0, w - 1.0), std::max(0.0, h - 1.0));
            cairo_stroke(cr);

            char buf[64];
            std::snprintf(buf, sizeof(buf), "%d × %d", static_cast<int>(std::llround(w / sx)), static_cast<int>(std::llround(h / sy)));
            draw_badge(cr, buf, x, y > 36 ? y - 28 : y + h + 8);
        }
    } else if (mode_ == "freeform" && dragging_ && freeform_pts_.size() >= 2) {
        cairo_save(cr);
        cairo_new_path(cr);
        cairo_move_to(cr, freeform_pts_[0].first, freeform_pts_[0].second);
        for (size_t i = 1; i < freeform_pts_.size(); ++i) {
            cairo_line_to(cr, freeform_pts_[i].first, freeform_pts_[i].second);
        }
        cairo_close_path(cr);
        cairo_clip(cr);
        cairo_scale(cr, sx, sy);
        cairo_set_source_surface(cr, screenshot_, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);

        cairo_save(cr);
        cairo_new_path(cr);
        cairo_move_to(cr, freeform_pts_[0].first, freeform_pts_[0].second);
        for (size_t i = 1; i < freeform_pts_.size(); ++i) {
            cairo_line_to(cr, freeform_pts_[i].first, freeform_pts_[i].second);
        }
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, 0.0, 0.47, 0.84, 0.9);
        cairo_set_line_width(cr, 2.5);
        cairo_stroke_preserve(cr);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95);
        cairo_set_line_width(cr, 1.2);
        double dashes[] = {5.0, 4.0};
        cairo_set_dash(cr, dashes, 2, 0);
        cairo_stroke(cr);
        cairo_restore(cr);
    } else if (mode_ == "window" && hovered_idx_ >= 0 && hovered_idx_ < static_cast<int>(windows_.size())) {
        const auto& win = windows_[hovered_idx_];
        cairo_save(cr);
        cairo_rectangle(cr, win.x, win.y, win.width, win.height);
        cairo_clip(cr);
        cairo_scale(cr, sx, sy);
        cairo_set_source_surface(cr, screenshot_, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);

        cairo_set_source_rgba(cr, 0.0, 0.47, 0.84, 0.95);
        cairo_set_line_width(cr, 3.0);
        cairo_rectangle(cr, win.x + 1.5, win.y + 1.5, std::max(0.0, win.width - 3.0), std::max(0.0, win.height - 3.0));
        cairo_stroke(cr);

        std::string label = !win.title.empty() ? win.title : (!win.app_class.empty() ? win.app_class : "Window");
        if (label.size() > 46) label = label.substr(0, 45) + "…";
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s  (%d × %d)", label.c_str(), static_cast<int>(win.width), static_cast<int>(win.height));
        draw_badge(cr, buf, win.x + 8, win.y < 36 ? win.y + 12 : win.y - 30);
    }
}

void SnipOverlay::draw_badge(cairo_t* cr, const std::string& text, double x, double y) {
    cairo_save(cr);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text.c_str(), &ext);
    double pad_x = 8.0, pad_y = 5.0;
    double bw = ext.width + pad_x * 2.0;
    double bh = ext.height + pad_y * 2.0;
    double r = 6.0;
    double bx = std::max(8.0, x);
    double by = std::max(8.0, y);

    cairo_new_sub_path(cr);
    cairo_arc(cr, bx + bw - r, by + r, r, -kPi / 2.0, 0);
    cairo_arc(cr, bx + bw - r, by + bh - r, r, 0, kPi / 2.0);
    cairo_arc(cr, bx + r, by + bh - r, r, kPi / 2.0, kPi);
    cairo_arc(cr, bx + r, by + r, r, kPi, 3.0 * kPi / 2.0);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 0.11, 0.12, 0.14, 0.9);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.18);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.96);
    cairo_move_to(cr, bx + pad_x - ext.x_bearing, by + pad_y - ext.y_bearing);
    cairo_show_text(cr, text.c_str());
    cairo_restore(cr);
}

// DelayCountdownWindow

DelayCountdownWindow::DelayCountdownWindow(
    GtkApplication* app, int seconds, std::function<void()> on_done, std::function<void()> on_cancel
)
    : remaining_(std::max(1, seconds)), on_done_(std::move(on_done)), on_cancel_(std::move(on_cancel)) {
    window_ = gtk_window_new();
    gtk_window_set_application(GTK_WINDOW(window_), app);
    gtk_window_set_title(GTK_WINDOW(window_), "Snipping Delay");
    gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window_), FALSE);
    gtk_widget_add_css_class(window_, "countdown-window");

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 14);

    label_ = gtk_label_new("");
    gtk_widget_add_css_class(label_, "countdown-label");
    update_label();
    gtk_box_append(GTK_BOX(box), label_);

    GtkWidget* cancel_btn = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(cancel_btn, "flat");
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* self = static_cast<DelayCountdownWindow*>(data);
        self->cancelled_ = true;
        if (self->timer_id_) { g_source_remove(self->timer_id_); self->timer_id_ = 0; }
        auto cb = std::move(self->on_cancel_);
        self->close();
        if (cb) cb();
        g_idle_add(idle_delete_countdown, self);
    }), this);
    gtk_box_append(GTK_BOX(box), cancel_btn);

    gtk_window_set_child(GTK_WINDOW(window_), box);
    timer_id_ = g_timeout_add_seconds(1, on_tick, this);
}

DelayCountdownWindow::~DelayCountdownWindow() {
    if (timer_id_) {
        g_source_remove(timer_id_);
        timer_id_ = 0;
    }
}

void DelayCountdownWindow::present() {
    if (window_) gtk_window_present(GTK_WINDOW(window_));
}

void DelayCountdownWindow::close() {
    if (window_) {
        gtk_window_close(GTK_WINDOW(window_));
        window_ = nullptr;
    }
}

void DelayCountdownWindow::update_label() {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Snipping in %d %s…", remaining_, remaining_ == 1 ? "second" : "seconds");
    gtk_label_set_text(GTK_LABEL(label_), buf);
}

gboolean DelayCountdownWindow::on_tick(gpointer user_data) {
    auto* self = static_cast<DelayCountdownWindow*>(user_data);
    if (self->cancelled_) return G_SOURCE_REMOVE;
    --self->remaining_;
    if (self->remaining_ <= 0) {
        self->timer_id_ = 0;
        auto cb = std::move(self->on_done_);
        self->close();
        g_timeout_add(160, +[](gpointer fn_ptr) -> gboolean {
            auto* fn = static_cast<std::function<void()>*>(fn_ptr);
            if (*fn) (*fn)();
            delete fn;
            return G_SOURCE_REMOVE;
        }, new std::function<void()>(std::move(cb)));
        g_idle_add(idle_delete_countdown, self);
        return G_SOURCE_REMOVE;
    }
    self->update_label();
    return G_SOURCE_CONTINUE;
}

} // namespace snip
