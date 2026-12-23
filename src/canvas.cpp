#include "canvas.hpp"
#include "capture.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <pango/pangocairo.h>
#include <random>

namespace snip {

namespace {

constexpr double kPi = 3.14159265358979323846;

double point_to_segment_dist(Point p, Point a, Point b) {
    double abx = b.x - a.x;
    double aby = b.y - a.y;
    double denom = abx * abx + aby * aby;
    if (denom <= 1e-6) return std::hypot(p.x - a.x, p.y - a.y);
    double t = std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / denom, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * abx), p.y - (a.y + t * aby));
}

bool rect_eq(const Rect& a, const Rect& b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

Rect norm_rect(Point a, Point b) {
    double x = std::min(a.x, b.x);
    double y = std::min(a.y, b.y);
    return {x, y, std::abs(b.x - a.x), std::abs(b.y - a.y)};
}

Point constrain_square(Point start, Point end) {
    double dx = end.x - start.x;
    double dy = end.y - start.y;
    double side = std::max(std::abs(dx), std::abs(dy));
    return {start.x + (dx >= 0 ? side : -side), start.y + (dy >= 0 ? side : -side)};
}

Point constrain_angle_45(Point start, Point end) {
    double dx = end.x - start.x;
    double dy = end.y - start.y;
    double len = std::hypot(dx, dy);
    double ang = std::atan2(dy, dx);
    double snapped = std::round(ang / (kPi / 4.0)) * (kPi / 4.0);
    return {start.x + std::cos(snapped) * len, start.y + std::sin(snapped) * len};
}

void measure_text_box(const Annotation& item, double& out_w, double& out_h) {
    cairo_surface_t* dummy = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t* cr = cairo_create(dummy);
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, "Sans");
    pango_font_description_set_weight(desc, item.fill ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(desc, std::max(8.0, item.size) * PANGO_SCALE);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, item.text.c_str(), -1);
    int w = 0, h = 0;
    pango_layout_get_pixel_size(layout, &w, &h);
    out_w = static_cast<double>(w);
    out_h = static_cast<double>(h);
    pango_font_description_free(desc);
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_destroy(dummy);
}

void box_blur_h(const std::vector<uint32_t>& src, std::vector<uint32_t>& dst, int w, int h, int rad) {
    if (rad <= 0) { dst = src; return; }
    int diam = rad * 2 + 1;
    for (int y = 0; y < h; ++y) {
        uint32_t sr = 0, sg = 0, sb = 0, sa = 0;
        const uint32_t* row = &src[y * w];
        uint32_t* out = &dst[y * w];
        for (int i = -rad; i <= rad; ++i) {
            uint32_t px = row[std::clamp(i, 0, w - 1)];
            sa += (px >> 24) & 0xFF; sr += (px >> 16) & 0xFF; sg += (px >> 8) & 0xFF; sb += px & 0xFF;
        }
        for (int x = 0; x < w; ++x) {
            out[x] = ((sa / diam) << 24) | ((sr / diam) << 16) | ((sg / diam) << 8) | (sb / diam);
            uint32_t pout = row[std::clamp(x - rad, 0, w - 1)];
            uint32_t pin  = row[std::clamp(x + rad + 1, 0, w - 1)];
            sa += ((pin >> 24) & 0xFF) - ((pout >> 24) & 0xFF);
            sr += ((pin >> 16) & 0xFF) - ((pout >> 16) & 0xFF);
            sg += ((pin >> 8)  & 0xFF) - ((pout >> 8)  & 0xFF);
            sb += (pin & 0xFF)         - (pout & 0xFF);
        }
    }
}

void box_blur_v(const std::vector<uint32_t>& src, std::vector<uint32_t>& dst, int w, int h, int rad) {
    if (rad <= 0) { dst = src; return; }
    int diam = rad * 2 + 1;
    for (int x = 0; x < w; ++x) {
        uint32_t sr = 0, sg = 0, sb = 0, sa = 0;
        for (int i = -rad; i <= rad; ++i) {
            uint32_t px = src[std::clamp(i, 0, h - 1) * w + x];
            sa += (px >> 24) & 0xFF; sr += (px >> 16) & 0xFF; sg += (px >> 8) & 0xFF; sb += px & 0xFF;
        }
        for (int y = 0; y < h; ++y) {
            dst[y * w + x] = ((sa / diam) << 24) | ((sr / diam) << 16) | ((sg / diam) << 8) | (sb / diam);
            uint32_t pout = src[std::clamp(y - rad, 0, h - 1) * w + x];
            uint32_t pin  = src[std::clamp(y + rad + 1, 0, h - 1) * w + x];
            sa += ((pin >> 24) & 0xFF) - ((pout >> 24) & 0xFF);
            sr += ((pin >> 16) & 0xFF) - ((pout >> 16) & 0xFF);
            sg += ((pin >> 8)  & 0xFF) - ((pout >> 8)  & 0xFF);
            sb += (pin & 0xFF)         - (pout & 0xFF);
        }
    }
}

} // namespace

SnipCanvas::SnipCanvas(
    std::function<void()> on_state_change,
    std::function<void(bool)> on_crop_mode_change,
    std::function<void(double)> on_zoom_change,
    std::function<void(double, double, double, double)> on_text_request
)
    : on_state_change_(std::move(on_state_change)),
      on_crop_mode_change_(std::move(on_crop_mode_change)),
      on_zoom_change_(std::move(on_zoom_change)),
      on_text_request_(std::move(on_text_request)) {
    drawing_ = gtk_drawing_area_new();
    gtk_widget_set_hexpand(drawing_, TRUE);
    gtk_widget_set_vexpand(drawing_, TRUE);
    gtk_widget_set_can_focus(drawing_, TRUE);
    gtk_widget_set_focusable(drawing_, TRUE);
    gtk_drawing_area_set_draw_func(
        GTK_DRAWING_AREA(drawing_),
        [](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
            static_cast<SnipCanvas*>(data)->draw(cr, w, h);
        },
        this, nullptr
    );
    g_signal_connect(drawing_, "resize", G_CALLBACK(+[](GtkDrawingArea*, int, int, gpointer data) {
        static_cast<SnipCanvas*>(data)->notify_zoom();
    }), this);

    // Primary drag gesture
    GtkGesture* drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 1);

    auto on_drag_begin = +[](GtkGestureDrag* g, double x, double y, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        gtk_widget_grab_focus(self->drawing_);
        if (!self->base_surface_) return;
        if (self->space_held_) {
            self->panning_ = true;
            self->pan_start_offset_ = {self->pan_x_, self->pan_y_};
            self->update_cursor(x, y);
            return;
        }
        if (self->crop_mode_) {
            self->crop_handle_ = self->hit_test_crop_handle(x, y);
            if (!self->crop_handle_.empty()) {
                self->crop_drag_start_img_ = self->widget_to_img(x, y);
                self->crop_drag_orig_box_ = self->pending_crop_.value_or(self->crop_box_);
            }
            return;
        }
        Point ip = self->widget_to_img(x, y);

        if (self->active_tool == "text") {
            if (self->on_text_request_) self->on_text_request_(ip.x, ip.y, x, y);
            return;
        }

        self->snap_kind_.clear();
        bool freehand = self->is_freehand_tool(self->active_tool);
        if (freehand) {
            if (auto side = self->ruler_snap_side(ip.x, ip.y)) {
                self->snap_kind_ = "ruler";
                self->snap_val_ = *side;
            } else if (self->protractor_snap(ip.x, ip.y)) {
                self->snap_kind_ = "protractor";
                self->snap_val_ = self->protractor.radius;
            } else if (self->point_in_ruler(ip.x, ip.y)) {
                self->dragging_aid_ = "ruler";
                self->aid_drag_offset_ = {ip.x - self->ruler.cx, ip.y - self->ruler.cy};
                return;
            } else if (self->point_in_protractor(ip.x, ip.y)) {
                self->dragging_aid_ = "protractor";
                self->aid_drag_offset_ = {ip.x - self->protractor.cx, ip.y - self->protractor.cy};
                return;
            }
        } else if (self->point_in_ruler(ip.x, ip.y)) {
            self->dragging_aid_ = "ruler";
            self->aid_drag_offset_ = {ip.x - self->ruler.cx, ip.y - self->ruler.cy};
            return;
        } else if (self->point_in_protractor(ip.x, ip.y)) {
            self->dragging_aid_ = "protractor";
            self->aid_drag_offset_ = {ip.x - self->protractor.cx, ip.y - self->protractor.cy};
            return;
        }

        if (self->active_tool == "eraser") {
            self->erase_at(ip.x, ip.y);
            gtk_widget_queue_draw(self->drawing_);
            return;
        }
        if (freehand) {
            Point sp = self->apply_snap(ip.x, ip.y);
            Annotation a;
            if (self->active_tool == "pencil") {
                a.kind = AnnKind::Pencil; a.color = self->pencil_color; a.size = self->pencil_size;
            } else if (self->active_tool == "highlighter") {
                a.kind = AnnKind::Highlighter; a.color = self->highlighter_color; a.size = self->highlighter_size;
            } else {
                a.kind = AnnKind::Ballpoint; a.color = self->ballpoint_color; a.size = self->ballpoint_size;
            }
            a.points.push_back(sp);
            a.seed = ++self->seed_counter_;
            self->active_item_ = std::move(a);
            gtk_widget_queue_draw(self->drawing_);
            return;
        }
        if (self->is_drag_shape_tool(self->active_tool)) {
            Annotation a;
            if (self->active_tool == "rect") {
                a.kind = AnnKind::Rect; a.color = self->shape_color; a.size = self->shape_size; a.fill = self->shape_fill;
            } else if (self->active_tool == "circle") {
                a.kind = AnnKind::Circle; a.color = self->shape_color; a.size = self->shape_size; a.fill = self->shape_fill;
            } else if (self->active_tool == "arrow") {
                a.kind = AnnKind::Arrow; a.color = self->shape_color; a.size = self->shape_size;
            } else {
                a.kind = AnnKind::Blur; a.blur_mode = self->blur_mode; a.size = self->blur_strength;
            }
            a.points = {ip, ip};
            self->active_item_ = std::move(a);
            gtk_widget_queue_draw(self->drawing_);
        }
    };

    auto on_drag_update = +[](GtkGestureDrag* g, double ox, double oy, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        if (!self->base_surface_) return;
        double sx = 0, sy = 0;
        if (!gtk_gesture_drag_get_start_point(g, &sx, &sy)) return;
        double wx = sx + ox, wy = sy + oy;
        if (self->panning_) {
            self->pan_x_ = self->pan_start_offset_.x + ox;
            self->pan_y_ = self->pan_start_offset_.y + oy;
            gtk_widget_queue_draw(self->drawing_);
            return;
        }
        if (self->crop_mode_ && !self->crop_handle_.empty() && self->pending_crop_) {
            Point ip = self->widget_to_img(wx, wy);
            double dx = ip.x - self->crop_drag_start_img_.x;
            double dy = ip.y - self->crop_drag_start_img_.y;
            Rect orig = self->crop_drag_orig_box_;
            double x1 = orig.x, y1 = orig.y, x2 = orig.x + orig.w, y2 = orig.y + orig.h;
            if (self->crop_handle_ == "move") {
                double nx = std::clamp(orig.x + dx, 0.0, self->img_w_ - orig.w);
                double ny = std::clamp(orig.y + dy, 0.0, self->img_h_ - orig.h);
                self->pending_crop_ = Rect{nx, ny, orig.w, orig.h};
            } else {
                if (self->crop_handle_.find('l') != std::string::npos)
                    x1 = std::clamp(orig.x + dx, 0.0, x2 - kMinCropSize);
                if (self->crop_handle_.find('r') != std::string::npos)
                    x2 = std::clamp(orig.x + orig.w + dx, x1 + kMinCropSize, static_cast<double>(self->img_w_));
                if (self->crop_handle_.find('t') != std::string::npos)
                    y1 = std::clamp(orig.y + dy, 0.0, y2 - kMinCropSize);
                if (self->crop_handle_.find('b') != std::string::npos)
                    y2 = std::clamp(orig.y + orig.h + dy, y1 + kMinCropSize, static_cast<double>(self->img_h_));
                self->pending_crop_ = Rect{x1, y1, x2 - x1, y2 - y1};
            }
            gtk_widget_queue_draw(self->drawing_);
            return;
        }
        Point ip = self->widget_to_img(wx, wy);
        if (self->dragging_aid_ == "ruler") {
            self->ruler.cx = ip.x - self->aid_drag_offset_.x;
            self->ruler.cy = ip.y - self->aid_drag_offset_.y;
            gtk_widget_queue_draw(self->drawing_);
            return;
        }
        if (self->dragging_aid_ == "protractor") {
            self->protractor.cx = ip.x - self->aid_drag_offset_.x;
            self->protractor.cy = ip.y - self->aid_drag_offset_.y;
            gtk_widget_queue_draw(self->drawing_);
            return;
        }
        if (self->active_tool == "eraser") {
            if (self->erase_at(ip.x, ip.y)) gtk_widget_queue_draw(self->drawing_);
            return;
        }
        if (self->active_item_) {
            auto& item = *self->active_item_;
            if (item.kind == AnnKind::Ballpoint || item.kind == AnnKind::Pencil || item.kind == AnnKind::Highlighter) {
                Point sp = self->apply_snap(ip.x, ip.y);
                Point last = item.points.back();
                if (std::hypot(sp.x - last.x, sp.y - last.y) >= 1.2) {
                    item.points.push_back(sp);
                    gtk_widget_queue_draw(self->drawing_);
                }
            } else if (item.points.size() >= 2) {
                GdkModifierType st = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g));
                bool shift = (st & GDK_SHIFT_MASK) != 0;
                if (shift && (item.kind == AnnKind::Rect || item.kind == AnnKind::Circle)) {
                    item.points[1] = constrain_square(item.points[0], ip);
                } else if (shift && item.kind == AnnKind::Arrow) {
                    item.points[1] = constrain_angle_45(item.points[0], ip);
                } else {
                    item.points[1] = ip;
                }
                item.blur_cache.reset();
                gtk_widget_queue_draw(self->drawing_);
            }
        }
    };

    auto on_drag_end = +[](GtkGestureDrag*, double, double, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        if (self->panning_) {
            self->panning_ = false;
            self->update_cursor(self->last_pointer_.x, self->last_pointer_.y);
            return;
        }
        self->crop_handle_.clear();
        self->dragging_aid_.clear();
        self->snap_kind_.clear();
        if (self->active_item_) {
            auto item = std::move(*self->active_item_);
            self->active_item_.reset();
            bool valid = true;
            if (item.kind == AnnKind::Rect || item.kind == AnnKind::Circle || item.kind == AnnKind::Blur) {
                Rect r = norm_rect(item.points[0], item.points[1]);
                valid = (r.w >= 4.0 && r.h >= 4.0);
                if (valid && item.kind == AnnKind::Blur) {
                    item.blur_cache = self->make_blur_patch(r, item.blur_mode, item.size);
                }
            } else if (item.kind == AnnKind::Arrow) {
                valid = std::hypot(item.points[1].x - item.points[0].x, item.points[1].y - item.points[0].y) >= 6.0;
            }
            if (valid) {
                self->push_undo();
                self->items_.push_back(std::move(item));
                self->dirty_ = true;
                self->emit_state();
            }
            gtk_widget_queue_draw(self->drawing_);
        }
    };

    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), this);
    g_signal_connect(drag, "drag-update", G_CALLBACK(on_drag_update), this);
    g_signal_connect(drag, "drag-end", G_CALLBACK(on_drag_end), this);
    gtk_widget_add_controller(drawing_, GTK_EVENT_CONTROLLER(drag));

    // Middle-button pan
    GtkGesture* pan = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pan), 2);
    auto on_pan_begin = +[](GtkGestureDrag*, double x, double y, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        self->panning_ = true;
        self->pan_start_offset_ = {self->pan_x_, self->pan_y_};
        self->update_cursor(x, y);
    };
    g_signal_connect(pan, "drag-begin", G_CALLBACK(on_pan_begin), this);
    g_signal_connect(pan, "drag-update", G_CALLBACK(+[](GtkGestureDrag*, double ox, double oy, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        if (!self->panning_) return;
        self->pan_x_ = self->pan_start_offset_.x + ox;
        self->pan_y_ = self->pan_start_offset_.y + oy;
        gtk_widget_queue_draw(self->drawing_);
    }), this);
    g_signal_connect(pan, "drag-end", G_CALLBACK(+[](GtkGestureDrag*, double, double, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        self->panning_ = false;
        self->update_cursor(self->last_pointer_.x, self->last_pointer_.y);
    }), this);
    gtk_widget_add_controller(drawing_, GTK_EVENT_CONTROLLER(pan));

    // Scroll
    GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(+[](GtkEventControllerScroll* c, double, double dy, gpointer data) -> gboolean {
        auto* self = static_cast<SnipCanvas*>(data);
        if (!self->base_surface_) return FALSE;
        GdkModifierType st = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c));
        Point ip = self->widget_to_img(self->last_pointer_.x, self->last_pointer_.y);
        if (st & GDK_CONTROL_MASK) {
            self->zoom_by(dy < 0 ? 1.12 : 1.0 / 1.12, self->last_pointer_);
            return TRUE;
        }
        if (self->point_in_ruler(ip.x, ip.y)) {
            if (std::abs(dy) < 0.01) return TRUE;
            self->ruler_scroll_accum_ += dy;
            double steps = std::trunc(self->ruler_scroll_accum_);
            if (steps != 0.0) {
                self->ruler_scroll_accum_ -= steps;
                double deg_step = (st & GDK_SHIFT_MASK) ? 1.0 : 5.0;
                self->ruler.angle += steps * deg_step * (kPi / 180.0);
                gtk_widget_queue_draw(self->drawing_);
            }
            return TRUE;
        }
        if (self->point_in_protractor(ip.x, ip.y)) {
            if (std::abs(dy) < 0.01) return TRUE;
            self->protractor_scroll_accum_ += dy;
            double steps = std::trunc(self->protractor_scroll_accum_);
            if (steps != 0.0) {
                self->protractor_scroll_accum_ -= steps;
                self->protractor.radius = std::clamp(self->protractor.radius - steps * 10.0, 60.0, 420.0);
                gtk_widget_queue_draw(self->drawing_);
            }
            return TRUE;
        }
        if (!self->fit_mode_) {
            self->pan_y_ -= dy * 36.0;
            gtk_widget_queue_draw(self->drawing_);
            return TRUE;
        }
        return FALSE;
    }), this);
    gtk_widget_add_controller(drawing_, scroll);

    // Motion
    GtkEventController* motion = gtk_event_controller_motion_new();
    auto on_motion = +[](GtkEventControllerMotion*, double x, double y, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        self->last_pointer_ = {x, y};
        self->update_cursor(x, y);
    };
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion), this);
    gtk_widget_add_controller(drawing_, motion);

    // Keys
    GtkEventController* keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint kv, guint, GdkModifierType, gpointer data) -> gboolean {
        auto* self = static_cast<SnipCanvas*>(data);
        if (kv == GDK_KEY_space) {
            self->space_held_ = true;
            self->update_cursor(self->last_pointer_.x, self->last_pointer_.y);
            return FALSE;
        }
        if (self->crop_mode_) {
            if (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) { self->apply_crop(); return TRUE; }
            if (kv == GDK_KEY_Escape) { self->cancel_crop(); return TRUE; }
        }
        return FALSE;
    }), this);
    g_signal_connect(keys, "key-released", G_CALLBACK(+[](GtkEventControllerKey*, guint kv, guint, GdkModifierType, gpointer data) {
        auto* self = static_cast<SnipCanvas*>(data);
        if (kv == GDK_KEY_space) {
            self->space_held_ = false;
            self->update_cursor(self->last_pointer_.x, self->last_pointer_.y);
        }
    }), this);
    gtk_widget_add_controller(drawing_, keys);
}

SnipCanvas::~SnipCanvas() {
    if (base_surface_) {
        cairo_surface_destroy(base_surface_);
        base_surface_ = nullptr;
    }
}

bool SnipCanvas::is_freehand_tool(const std::string& t) const {
    return t == "ballpoint" || t == "pencil" || t == "highlighter";
}

bool SnipCanvas::is_drag_shape_tool(const std::string& t) const {
    return t == "rect" || t == "circle" || t == "arrow" || t == "blur";
}

std::pair<int, int> SnipCanvas::image_dimensions() const {
    if (!base_surface_) return {0, 0};
    return {static_cast<int>(std::llround(crop_box_.w)), static_cast<int>(std::llround(crop_box_.h))};
}

void SnipCanvas::load_surface(cairo_surface_t* surf) {
    if (base_surface_) cairo_surface_destroy(base_surface_);
    base_surface_ = surf;
    if (!surf) { img_w_ = img_h_ = 0; emit_state(); return; }
    img_w_ = cairo_image_surface_get_width(surf);
    img_h_ = cairo_image_surface_get_height(surf);
    crop_box_ = {0.0, 0.0, static_cast<double>(img_w_), static_cast<double>(img_h_)};
    pending_crop_.reset();
    crop_mode_ = false;
    items_.clear();
    active_item_.reset();
    undo_stack_.clear();
    redo_stack_.clear();
    dirty_ = false;
    fit_mode_ = true;
    pan_x_ = pan_y_ = 0.0;

    ruler.cx = img_w_ / 2.0; ruler.cy = img_h_ / 2.0;
    ruler.length = std::clamp(img_w_ * 0.72, 240.0, 900.0);
    ruler.angle = 0.0;
    protractor.cx = img_w_ / 2.0; protractor.cy = img_h_ / 2.0;
    protractor.radius = std::clamp(std::min(img_w_, img_h_) * 0.3, 80.0, 260.0);

    update_cursor(last_pointer_.x, last_pointer_.y);
    emit_state();
    if (on_crop_mode_change_) on_crop_mode_change_(false);
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::set_tool(const std::string& tool) {
    if (crop_mode_ && tool != "crop") cancel_crop();
    active_tool = tool;
    update_cursor(last_pointer_.x, last_pointer_.y);
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::set_outline(bool enabled, const std::string& color, int thickness) {
    outline_enabled = enabled;
    outline_color = color;
    outline_thickness = std::clamp(thickness, 1, 20);
    gtk_widget_queue_draw(drawing_);
}

bool SnipCanvas::toggle_ruler(std::optional<bool> enabled) {
    bool target = enabled.value_or(!ruler.enabled);
    ruler.enabled = target;
    hover_ruler_side_.reset();
    if (target && base_surface_) {
        protractor.enabled = false;
        ruler.cx = crop_box_.x + crop_box_.w / 2.0;
        ruler.cy = crop_box_.y + crop_box_.h / 2.0;
        // Scale ruler cleanly to current view box so it's never huge or tiny
        double z = std::max(0.25, get_effective_zoom());
        ruler.thickness = std::clamp(58.0 / z, 40.0, std::max(44.0, crop_box_.h * 0.35));
        ruler.length = std::clamp(crop_box_.w * 0.72, 180.0, 1200.0);
    }
    gtk_widget_queue_draw(drawing_);
    return ruler.enabled;
}

void SnipCanvas::rotate_ruler(double delta_deg) {
    if (!ruler.enabled) return;
    ruler.angle += delta_deg * (kPi / 180.0);
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::reset_ruler() {
    if (!base_surface_) return;
    ruler.angle = 0.0;
    ruler.cx = crop_box_.x + crop_box_.w / 2.0;
    ruler.cy = crop_box_.y + crop_box_.h / 2.0;
    double z = std::max(0.25, get_effective_zoom());
    ruler.thickness = std::clamp(58.0 / z, 40.0, std::max(44.0, crop_box_.h * 0.35));
    ruler.length = std::clamp(crop_box_.w * 0.72, 180.0, 1200.0);
    gtk_widget_queue_draw(drawing_);
}

bool SnipCanvas::toggle_protractor(std::optional<bool> enabled) {
    bool target = enabled.value_or(!protractor.enabled);
    protractor.enabled = target;
    if (target && base_surface_) {
        ruler.enabled = false;
        protractor.cx = crop_box_.x + crop_box_.w / 2.0;
        protractor.cy = crop_box_.y + crop_box_.h / 2.0;
    }
    gtk_widget_queue_draw(drawing_);
    return protractor.enabled;
}

void SnipCanvas::add_text_annotation(double ix, double iy, const std::string& text) {
    if (!base_surface_) return;
    std::string trimmed = text;
    while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r')) trimmed.pop_back();
    if (trimmed.empty()) return;
    Annotation a;
    a.kind = AnnKind::Text;
    a.color = text_color;
    a.size = text_size;
    a.fill = text_bold;
    a.text = std::move(trimmed);
    a.points = {{ix, iy}};
    push_undo();
    items_.push_back(std::move(a));
    dirty_ = true;
    emit_state();
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::erase_all_ink() {
    if (items_.empty()) return;
    push_undo();
    items_.clear();
    dirty_ = true;
    emit_state();
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::undo() {
    if (undo_stack_.empty()) return;
    redo_stack_.push_back(snapshot());
    auto st = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    items_ = std::move(st.items);
    crop_box_ = st.crop_box;
    dirty_ = true;
    emit_state();
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::redo() {
    if (redo_stack_.empty()) return;
    undo_stack_.push_back(snapshot());
    auto st = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    items_ = std::move(st.items);
    crop_box_ = st.crop_box;
    dirty_ = true;
    emit_state();
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::enter_crop_mode() {
    if (!base_surface_ || crop_mode_) return;
    crop_mode_ = true;
    pending_crop_ = crop_box_;
    fit_mode_ = true;
    pan_x_ = pan_y_ = 0.0;
    if (on_crop_mode_change_) on_crop_mode_change_(true);
    update_cursor(last_pointer_.x, last_pointer_.y);
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::apply_crop() {
    if (!crop_mode_ || !pending_crop_) return;
    if (!rect_eq(*pending_crop_, crop_box_)) {
        push_undo();
        crop_box_ = *pending_crop_;
        dirty_ = true;
    }
    pending_crop_.reset();
    crop_mode_ = false;
    fit_mode_ = true;
    pan_x_ = pan_y_ = 0.0;
    emit_state();
    if (on_crop_mode_change_) on_crop_mode_change_(false);
    update_cursor(last_pointer_.x, last_pointer_.y);
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::cancel_crop() {
    if (!crop_mode_) return;
    pending_crop_.reset();
    crop_mode_ = false;
    if (on_crop_mode_change_) on_crop_mode_change_(false);
    update_cursor(last_pointer_.x, last_pointer_.y);
    gtk_widget_queue_draw(drawing_);
}

void SnipCanvas::set_zoom_fit() { fit_mode_ = true; pan_x_ = pan_y_ = 0.0; notify_zoom(); gtk_widget_queue_draw(drawing_); }
void SnipCanvas::set_zoom(double value) { fit_mode_ = false; zoom_ = std::clamp(value, 0.25, 4.0); notify_zoom(); gtk_widget_queue_draw(drawing_); }

void SnipCanvas::zoom_by(double factor, std::optional<Point> anchor_widget) {
    double old_z = get_effective_zoom();
    double new_z = std::clamp(old_z * factor, 0.25, 4.0);
    if (anchor_widget && base_surface_) {
        double w = gtk_widget_get_width(drawing_);
        double h = gtk_widget_get_height(drawing_);
        double dx = anchor_widget->x - (w / 2.0 + pan_x_);
        double dy = anchor_widget->y - (h / 2.0 + pan_y_);
        double ratio = new_z / old_z;
        pan_x_ -= dx * (ratio - 1.0);
        pan_y_ -= dy * (ratio - 1.0);
    }
    fit_mode_ = false;
    zoom_ = new_z;
    notify_zoom();
    gtk_widget_queue_draw(drawing_);
}

cairo_surface_t* SnipCanvas::render_final_surface() const {
    if (!base_surface_) return nullptr;
    int pad = outline_enabled ? outline_thickness : 0;
    int out_w = std::max(1, static_cast<int>(std::llround(crop_box_.w)) + pad * 2);
    int out_h = std::max(1, static_cast<int>(std::llround(crop_box_.h)) + pad * 2);

    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, out_w, out_h);
    cairo_t* cr = cairo_create(surf);

    cairo_save(cr);
    cairo_translate(cr, pad, pad);
    cairo_rectangle(cr, 0, 0, crop_box_.w, crop_box_.h);
    cairo_clip(cr);
    cairo_set_source_surface(cr, base_surface_, -crop_box_.x, -crop_box_.y);
    cairo_paint(cr);
    cairo_translate(cr, -crop_box_.x, -crop_box_.y);
    for (const auto& item : items_) draw_item(cr, item, false);
    cairo_restore(cr);

    if (outline_enabled && pad > 0) {
        RGBA c = parse_hex_color(outline_color, 1.0);
        cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
        cairo_set_line_width(cr, static_cast<double>(pad));
        double half = pad / 2.0;
        cairo_rectangle(cr, half, half, out_w - pad, out_h - pad);
        cairo_stroke(cr);
    }
    cairo_destroy(cr);
    return surf;
}

std::vector<uint8_t> SnipCanvas::render_png_bytes() const {
    cairo_surface_t* surf = render_final_surface();
    if (!surf) return {};
    auto bytes = surface_to_png_bytes(surf);
    cairo_surface_destroy(surf);
    return bytes;
}

Rect SnipCanvas::active_view_box() const {
    if (!base_surface_) return {0, 0, 1, 1};
    if (crop_mode_) return {0, 0, static_cast<double>(img_w_), static_cast<double>(img_h_)};
    return crop_box_;
}

double SnipCanvas::get_effective_zoom() const {
    if (!base_surface_) return 1.0;
    if (!fit_mode_) return zoom_;
    int raw_w = gtk_widget_get_width(drawing_);
    int raw_h = gtk_widget_get_height(drawing_);
    if (raw_w <= 10 || raw_h <= 10) return 1.0;
    double w = std::max(1, raw_w - 48);
    double h = std::max(1, raw_h - 48);
    Rect vb = active_view_box();
    if (vb.w <= 0 || vb.h <= 0) return 1.0;
    double cap = (vb.w > 200 && vb.h > 200) ? 1.0 : 2.0;
    return std::max(0.05, std::min({w / vb.w, h / vb.h, cap}));
}

Point SnipCanvas::widget_to_img(double wx, double wy) const {
    double z = get_effective_zoom();
    Rect vb = active_view_box();
    double cx = gtk_widget_get_width(drawing_) / 2.0 + pan_x_;
    double cy = gtk_widget_get_height(drawing_) / 2.0 + pan_y_;
    return {vb.x + vb.w / 2.0 + (wx - cx) / z, vb.y + vb.h / 2.0 + (wy - cy) / z};
}

Point SnipCanvas::img_to_widget(double ix, double iy) const {
    double z = get_effective_zoom();
    Rect vb = active_view_box();
    double cx = gtk_widget_get_width(drawing_) / 2.0 + pan_x_;
    double cy = gtk_widget_get_height(drawing_) / 2.0 + pan_y_;
    return {cx + (ix - (vb.x + vb.w / 2.0)) * z, cy + (iy - (vb.y + vb.h / 2.0)) * z};
}

HistoryState SnipCanvas::snapshot() const { return {items_, crop_box_}; }
void SnipCanvas::push_undo() { undo_stack_.push_back(snapshot()); if (undo_stack_.size() > 60) undo_stack_.erase(undo_stack_.begin()); redo_stack_.clear(); }
void SnipCanvas::emit_state() { if (on_state_change_) on_state_change_(); }
void SnipCanvas::notify_zoom() { if (on_zoom_change_) on_zoom_change_(get_effective_zoom()); }

bool SnipCanvas::point_in_ruler(double ix, double iy) const {
    if (!ruler.enabled) return false;
    double dx = ix - ruler.cx, dy = iy - ruler.cy;
    double ca = std::cos(-ruler.angle), sa = std::sin(-ruler.angle);
    return std::abs(dx * ca - dy * sa) <= ruler.length / 2.0 && std::abs(dx * sa + dy * ca) <= ruler.thickness / 2.0;
}

std::optional<double> SnipCanvas::ruler_snap_side(double ix, double iy) const {
    if (!ruler.enabled) return std::nullopt;
    double dx = ix - ruler.cx, dy = iy - ruler.cy;
    double ca = std::cos(-ruler.angle), sa = std::sin(-ruler.angle);
    double lx = dx * ca - dy * sa, ly = dx * sa + dy * ca;
    double half_t = ruler.thickness / 2.0;
    // Clamp snap tolerance so the middle ~65% of the ruler always stays draggable to move!
    double z = std::max(0.25, get_effective_zoom());
    double tol = std::min(half_t * 0.35, 10.0 / z);
    if (std::abs(lx) <= ruler.length / 2.0 + 14.0 && std::abs(std::abs(ly) - half_t) <= tol) {
        return ly >= 0 ? half_t : -half_t;
    }
    return std::nullopt;
}

bool SnipCanvas::point_in_protractor(double ix, double iy) const {
    if (!protractor.enabled) return false;
    return std::hypot(ix - protractor.cx, iy - protractor.cy) <= protractor.radius - 10.0;
}

bool SnipCanvas::protractor_snap(double ix, double iy) const {
    if (!protractor.enabled) return false;
    double tol = 18.0 / std::max(0.25, get_effective_zoom());
    return std::abs(std::hypot(ix - protractor.cx, iy - protractor.cy) - protractor.radius) <= tol;
}

Point SnipCanvas::apply_snap(double ix, double iy) const {
    if (snap_kind_ == "ruler") {
        double dx = ix - ruler.cx, dy = iy - ruler.cy;
        double ca = std::cos(-ruler.angle), sa = std::sin(-ruler.angle);
        double lx = std::clamp(dx * ca - dy * sa, -ruler.length / 2.0, ruler.length / 2.0);
        double ly = snap_val_;
        double cb = std::cos(ruler.angle), sb = std::sin(ruler.angle);
        return {ruler.cx + lx * cb - ly * sb, ruler.cy + lx * sb + ly * cb};
    }
    if (snap_kind_ == "protractor") {
        double a = std::atan2(iy - protractor.cy, ix - protractor.cx);
        return {protractor.cx + std::cos(a) * snap_val_, protractor.cy + std::sin(a) * snap_val_};
    }
    return {ix, iy};
}

std::string SnipCanvas::hit_test_crop_handle(double wx, double wy) const {
    if (!pending_crop_) return "";
    Point p1 = img_to_widget(pending_crop_->x, pending_crop_->y);
    Point p2 = img_to_widget(pending_crop_->x + pending_crop_->w, pending_crop_->y + pending_crop_->h);
    double mx = (p1.x + p2.x) / 2.0, my = (p1.y + p2.y) / 2.0;
    struct H { const char* name; double x, y; };
    H handles[] = {{"tl", p1.x, p1.y}, {"tr", p2.x, p1.y}, {"bl", p1.x, p2.y}, {"br", p2.x, p2.y},
                   {"t", mx, p1.y}, {"b", mx, p2.y}, {"l", p1.x, my}, {"r", p2.x, my}};
    for (const auto& h : handles) if (std::hypot(wx - h.x, wy - h.y) <= 14.0) return h.name;
    if (wx >= p1.x && wx <= p2.x && wy >= p1.y && wy <= p2.y) return "move";
    return "";
}

bool SnipCanvas::hit_test_item(const Annotation& item, double ix, double iy, double tol) const {
    if (item.points.empty()) return false;
    switch (item.kind) {
        case AnnKind::Ballpoint:
        case AnnKind::Pencil:
        case AnnKind::Highlighter: {
            double hit = tol + item.size / 2.0;
            for (size_t j = 0; j < item.points.size(); ++j) {
                if (std::hypot(ix - item.points[j].x, iy - item.points[j].y) <= hit) return true;
                if (j > 0 && point_to_segment_dist({ix, iy}, item.points[j - 1], item.points[j]) <= hit) return true;
            }
            return false;
        }
        case AnnKind::Arrow:
            return item.points.size() >= 2 &&
                   point_to_segment_dist({ix, iy}, item.points[0], item.points[1]) <= (tol + item.size + 4.0);
        case AnnKind::Rect: {
            if (item.points.size() < 2) return false;
            Rect r = norm_rect(item.points[0], item.points[1]);
            if (item.fill) return ix >= r.x - tol && ix <= r.x + r.w + tol && iy >= r.y - tol && iy <= r.y + r.h + tol;
            double e = tol + item.size / 2.0;
            return point_to_segment_dist({ix, iy}, {r.x, r.y}, {r.x + r.w, r.y}) <= e ||
                   point_to_segment_dist({ix, iy}, {r.x + r.w, r.y}, {r.x + r.w, r.y + r.h}) <= e ||
                   point_to_segment_dist({ix, iy}, {r.x + r.w, r.y + r.h}, {r.x, r.y + r.h}) <= e ||
                   point_to_segment_dist({ix, iy}, {r.x, r.y + r.h}, {r.x, r.y}) <= e;
        }
        case AnnKind::Circle: {
            if (item.points.size() < 2) return false;
            Rect r = norm_rect(item.points[0], item.points[1]);
            double rx = std::max(1.0, r.w / 2.0), ry = std::max(1.0, r.h / 2.0);
            double nx = (ix - (r.x + rx)) / rx;
            double ny = (iy - (r.y + ry)) / ry;
            double d = std::hypot(nx, ny);
            if (item.fill) return d <= 1.0 + tol / std::min(rx, ry);
            double band = (tol + item.size / 2.0) / std::min(rx, ry);
            return std::abs(d - 1.0) <= band;
        }
        case AnnKind::Blur: {
            if (item.points.size() < 2) return false;
            Rect r = norm_rect(item.points[0], item.points[1]);
            return ix >= r.x && ix <= r.x + r.w && iy >= r.y && iy <= r.y + r.h;
        }
        case AnnKind::Text: {
            double tw = 0, th = 0;
            measure_text_box(item, tw, th);
            double px = item.points[0].x, py = item.points[0].y;
            return ix >= px - tol && ix <= px + tw + tol && iy >= py - tol && iy <= py + th + tol;
        }
    }
    return false;
}

bool SnipCanvas::erase_at(double ix, double iy) {
    double tol = 12.0 / std::max(0.25, get_effective_zoom());
    for (int i = static_cast<int>(items_.size()) - 1; i >= 0; --i) {
        if (hit_test_item(items_[i], ix, iy, tol)) {
            push_undo();
            items_.erase(items_.begin() + i);
            dirty_ = true;
            emit_state();
            return true;
        }
    }
    return false;
}

void SnipCanvas::update_cursor(double wx, double wy) {
    if (!base_surface_) { gtk_widget_set_cursor(drawing_, nullptr); return; }
    const char* name = nullptr;
    if (space_held_ || panning_) name = panning_ ? "grabbing" : "grab";
    else if (crop_mode_) {
        std::string h = hit_test_crop_handle(wx, wy);
        if (h == "tl") name = "nw-resize";
        else if (h == "br") name = "se-resize";
        else if (h == "tr") name = "ne-resize";
        else if (h == "bl") name = "sw-resize";
        else if (h == "t") name = "n-resize";
        else if (h == "b") name = "s-resize";
        else if (h == "l") name = "w-resize";
        else if (h == "r") name = "e-resize";
        else if (h == "move") name = "move";
    } else {
        Point ip = widget_to_img(wx, wy);
        bool freehand = is_freehand_tool(active_tool);
        std::optional<double> new_hover;
        if (freehand && ruler.enabled) new_hover = ruler_snap_side(ip.x, ip.y);
        if (new_hover != hover_ruler_side_) {
            hover_ruler_side_ = new_hover;
            gtk_widget_queue_draw(drawing_);
        }
        if (new_hover) name = "crosshair";
        else if (point_in_ruler(ip.x, ip.y) || point_in_protractor(ip.x, ip.y)) name = "move";
        else if (active_tool == "text") name = "text";
        else if (active_tool == "eraser") name = "cell";
        else if (freehand || is_drag_shape_tool(active_tool)) name = "crosshair";
    }
    GdkCursor* c = name ? gdk_cursor_new_from_name(name, nullptr) : nullptr;
    gtk_widget_set_cursor(drawing_, c);
    if (c) g_object_unref(c);
}

std::shared_ptr<cairo_surface_t> SnipCanvas::make_blur_patch(const Rect& r, const std::string& mode, double strength) const {
    if (!base_surface_) return nullptr;
    int x = std::clamp(static_cast<int>(std::floor(r.x)), 0, img_w_ - 1);
    int y = std::clamp(static_cast<int>(std::floor(r.y)), 0, img_h_ - 1);
    int rw = std::clamp(static_cast<int>(std::ceil(r.w)), 1, img_w_ - x);
    int rh = std::clamp(static_cast<int>(std::ceil(r.h)), 1, img_h_ - y);

    cairo_surface_t* raw = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, rw, rh);
    cairo_t* cr = cairo_create(raw);
    cairo_set_source_surface(cr, base_surface_, -x, -y);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(raw);

    int stride = cairo_image_surface_get_stride(raw) / 4;
    uint32_t* pixels = reinterpret_cast<uint32_t*>(cairo_image_surface_get_data(raw));

    if (mode == "blur") {
        std::vector<uint32_t> bufA(rw * rh), bufB(rw * rh);
        for (int py = 0; py < rh; ++py) {
            for (int px = 0; px < rw; ++px) bufA[py * rw + px] = pixels[py * stride + px];
        }
        int rad = std::clamp(static_cast<int>(std::llround(strength * 0.7)), 2, 28);
        for (int pass = 0; pass < 2; ++pass) {
            box_blur_h(bufA, bufB, rw, rh, rad);
            box_blur_v(bufB, bufA, rw, rh, rad);
        }
        for (int py = 0; py < rh; ++py) {
            for (int px = 0; px < rw; ++px) pixels[py * stride + px] = bufA[py * rw + px];
        }
    } else {
        // Pixelate (mosaic block average)
        int block = std::clamp(static_cast<int>(std::llround(strength)), 4, 48);
        for (int by = 0; by < rh; by += block) {
            int ey = std::min(rh, by + block);
            for (int bx = 0; bx < rw; bx += block) {
                int ex = std::min(rw, bx + block);
                uint64_t sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
                for (int py = by; py < ey; ++py) {
                    for (int px = bx; px < ex; ++px) {
                        uint32_t p = pixels[py * stride + px];
                        sa += (p >> 24) & 0xFF; sr += (p >> 16) & 0xFF;
                        sg += (p >> 8) & 0xFF;  sb += p & 0xFF;
                        ++cnt;
                    }
                }
                uint32_t avg = ((sa / cnt) << 24) | ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt);
                for (int py = by; py < ey; ++py) {
                    for (int px = bx; px < ex; ++px) pixels[py * stride + px] = avg;
                }
            }
        }
    }

    cairo_surface_mark_dirty(raw);
    return std::shared_ptr<cairo_surface_t>(raw, cairo_surface_destroy);
}

void SnipCanvas::draw(cairo_t* cr, int width, int height) const {
    if (!base_surface_) return;
    double z = get_effective_zoom();
    Rect vb = active_view_box();
    double cx = width / 2.0 + pan_x_, cy = height / 2.0 + pan_y_;
    double draw_w = vb.w * z, draw_h = vb.h * z;
    double left = cx - draw_w / 2.0, top = cy - draw_h / 2.0;

    cairo_save(cr);
    for (int i = 4; i >= 1; --i) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.045);
        cairo_rectangle(cr, left - i, top - i + 2, draw_w + i * 2, draw_h + i * 2);
        cairo_fill(cr);
    }
    cairo_restore(cr);

    draw_checkerboard(cr, left, top, draw_w, draw_h);

    cairo_save(cr);
    cairo_rectangle(cr, left, top, draw_w, draw_h);
    cairo_clip(cr);
    cairo_translate(cr, left, top);
    cairo_scale(cr, z, z);
    cairo_translate(cr, -vb.x, -vb.y);
    cairo_set_source_surface(cr, base_surface_, 0, 0);
    cairo_paint(cr);
    for (const auto& item : items_) draw_item(cr, item, false);
    if (active_item_) draw_item(cr, *active_item_, true);
    cairo_restore(cr);

    if (outline_enabled && !crop_mode_) {
        RGBA c = parse_hex_color(outline_color, 1.0);
        double lw = std::max(1.0, outline_thickness * z);
        cairo_save(cr);
        cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
        cairo_set_line_width(cr, lw);
        cairo_rectangle(cr, left - lw / 2.0, top - lw / 2.0, draw_w + lw, draw_h + lw);
        cairo_stroke(cr);
        cairo_restore(cr);
    }

    if (!crop_mode_) {
        if (ruler.enabled) draw_ruler(cr, z);
        if (protractor.enabled) draw_protractor(cr, z);
    } else if (pending_crop_) {
        draw_crop_overlay(cr, left, top, draw_w, draw_h);
    }
}

void SnipCanvas::draw_checkerboard(cairo_t* cr, double x, double y, double w, double h, int cell) const {
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, 0.92, 0.92, 0.92);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0.82, 0.82, 0.82);
    int sx = static_cast<int>(x), sy = static_cast<int>(y);
    int ex = static_cast<int>(x + w) + 1, ey = static_cast<int>(y + h) + 1;
    for (int py = sy; py < ey; py += cell) {
        int row = ((py - sy) / cell) % 2;
        for (int px = sx + row * cell; px < ex; px += cell * 2) cairo_rectangle(cr, px, py, cell, cell);
    }
    cairo_fill(cr);
    cairo_restore(cr);
}

void SnipCanvas::trace_smooth_path(cairo_t* cr, const std::vector<Point>& pts) {
    cairo_new_path(cr);
    if (pts.size() == 1) {
        cairo_move_to(cr, pts[0].x, pts[0].y);
        cairo_line_to(cr, pts[0].x + 0.01, pts[0].y + 0.01);
        return;
    }
    cairo_move_to(cr, pts[0].x, pts[0].y);
    if (pts.size() == 2) { cairo_line_to(cr, pts[1].x, pts[1].y); return; }
    for (size_t i = 1; i + 1 < pts.size(); ++i) {
        double mx = (pts[i].x + pts[i + 1].x) / 2.0;
        double my = (pts[i].y + pts[i + 1].y) / 2.0;
        cairo_curve_to(cr, pts[i].x, pts[i].y, pts[i].x, pts[i].y, mx, my);
    }
    cairo_line_to(cr, pts.back().x, pts.back().y);
}

void SnipCanvas::draw_text_item(cairo_t* cr, const Annotation& item) {
    if (item.points.empty() || item.text.empty()) return;
    RGBA c = parse_hex_color(item.color, 1.0);
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_new();
    pango_font_description_set_family(desc, "Sans");
    pango_font_description_set_weight(desc, item.fill ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(desc, std::max(8.0, item.size) * PANGO_SCALE);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, item.text.c_str(), -1);

    // Subtle readability drop shadow
    cairo_save(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_move_to(cr, item.points[0].x + 1.0, item.points[0].y + 1.0);
    pango_cairo_show_layout(cr, layout);
    cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
    cairo_move_to(cr, item.points[0].x, item.points[0].y);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);

    pango_font_description_free(desc);
    g_object_unref(layout);
}

void SnipCanvas::draw_item(cairo_t* cr, const Annotation& item, bool is_preview) const {
    if (item.points.empty()) return;
    RGBA c = parse_hex_color(item.color, 1.0);
    cairo_save(cr);

    switch (item.kind) {
        case AnnKind::Highlighter:
            cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.42);
            cairo_set_line_width(cr, item.size);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_BEVEL);
            trace_smooth_path(cr, item.points);
            cairo_stroke(cr);
            break;

        case AnnKind::Pencil: {
            cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.68);
            cairo_set_line_width(cr, std::max(1.0, item.size * 0.85));
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            trace_smooth_path(cr, item.points);
            cairo_stroke(cr);
            std::mt19937 rng(item.seed);
            double spread = std::max(0.8, item.size * 0.55);
            std::uniform_real_distribution<double> doff(-spread, spread);
            std::uniform_real_distribution<double> drad(0.4, std::max(0.7, item.size * 0.22));
            cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.32);
            size_t step = std::max<size_t>(1, item.points.size() / 220);
            for (size_t i = 0; i < item.points.size(); i += step) {
                for (int k = 0; k < 3; ++k) {
                    cairo_arc(cr, item.points[i].x + doff(rng), item.points[i].y + doff(rng), drad(rng), 0, 2 * kPi);
                    cairo_fill(cr);
                }
            }
            break;
        }

        case AnnKind::Ballpoint:
            cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
            cairo_set_line_width(cr, item.size);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (item.points.size() == 1) {
                cairo_arc(cr, item.points[0].x, item.points[0].y, item.size / 2.0, 0, 2 * kPi);
                cairo_fill(cr);
            } else {
                trace_smooth_path(cr, item.points);
                cairo_stroke(cr);
            }
            break;

        case AnnKind::Rect: {
            if (item.points.size() < 2) break;
            Rect r = norm_rect(item.points[0], item.points[1]);
            cairo_rectangle(cr, r.x, r.y, r.w, r.h);
            if (item.fill) {
                cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.28);
                cairo_fill_preserve(cr);
            }
            cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
            cairo_set_line_width(cr, item.size);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_stroke(cr);
            break;
        }

        case AnnKind::Circle: {
            if (item.points.size() < 2) break;
            Rect r = norm_rect(item.points[0], item.points[1]);
            double rx = std::max(0.5, r.w / 2.0), ry = std::max(0.5, r.h / 2.0);
            cairo_save(cr);
            cairo_translate(cr, r.x + rx, r.y + ry);
            cairo_scale(cr, rx, ry);
            cairo_arc(cr, 0, 0, 1.0, 0, 2 * kPi);
            cairo_restore(cr);
            if (item.fill) {
                cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.28);
                cairo_fill_preserve(cr);
            }
            cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
            cairo_set_line_width(cr, item.size);
            cairo_stroke(cr);
            break;
        }

        case AnnKind::Arrow: {
            if (item.points.size() < 2) break;
            Point a = item.points[0], b = item.points[1];
            double dx = b.x - a.x, dy = b.y - a.y;
            double len = std::hypot(dx, dy);
            if (len < 2.0) break;
            double ang = std::atan2(dy, dx);
            double head_len = std::max(12.0, item.size * 4.5);
            head_len = std::min(head_len, len * 0.7);
            double head_w = head_len * 0.52;

            // Shaft ends cleanly at the base of the arrowhead
            Point shaft_end = {b.x - std::cos(ang) * head_len * 0.85, b.y - std::sin(ang) * head_len * 0.85};
            cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
            cairo_set_line_width(cr, item.size);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_move_to(cr, a.x, a.y);
            cairo_line_to(cr, shaft_end.x, shaft_end.y);
            cairo_stroke(cr);

            // Triangular arrowhead
            double p1x = b.x - head_len * std::cos(ang) + head_w * std::sin(ang);
            double p1y = b.y - head_len * std::sin(ang) - head_w * std::cos(ang);
            double p2x = b.x - head_len * std::cos(ang) - head_w * std::sin(ang);
            double p2y = b.y - head_len * std::sin(ang) + head_w * std::cos(ang);
            cairo_move_to(cr, b.x, b.y);
            cairo_line_to(cr, p1x, p1y);
            cairo_line_to(cr, p2x, p2y);
            cairo_close_path(cr);
            cairo_fill(cr);
            break;
        }

        case AnnKind::Blur: {
            if (item.points.size() < 2) break;
            Rect r = norm_rect(item.points[0], item.points[1]);
            if (r.w < 2 || r.h < 2) break;
            if (!is_preview) {
                if (!item.blur_cache) {
                    item.blur_cache = make_blur_patch(r, item.blur_mode, item.size);
                }
                if (item.blur_cache) {
                    int px = std::clamp(static_cast<int>(std::floor(r.x)), 0, img_w_ - 1);
                    int py = std::clamp(static_cast<int>(std::floor(r.y)), 0, img_h_ - 1);
                    cairo_set_source_surface(cr, item.blur_cache.get(), px, py);
                    cairo_paint(cr);
                }
            } else {
                // Fast live preview box while dragging blur region
                cairo_rectangle(cr, r.x, r.y, r.w, r.h);
                cairo_set_source_rgba(cr, 0.2, 0.2, 0.25, 0.35);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, 0.0, 0.47, 0.84, 0.95);
                cairo_set_line_width(cr, 1.5);
                double dashes[] = {5.0, 4.0};
                cairo_set_dash(cr, dashes, 2, 0);
                cairo_stroke(cr);
            }
            break;
        }

        case AnnKind::Text:
            draw_text_item(cr, item);
            break;
    }
    cairo_restore(cr);
}

void SnipCanvas::draw_ruler(cairo_t* cr, double zoom) const {
    Point wp = img_to_widget(ruler.cx, ruler.cy);
    double rw = ruler.length * zoom, rh = ruler.thickness * zoom;
    cairo_save(cr);
    cairo_translate(cr, wp.x, wp.y);
    cairo_rotate(cr, ruler.angle);
    cairo_set_source_rgba(cr, 0.95, 0.96, 0.98, 0.80);
    cairo_rectangle(cr, -rw / 2, -rh / 2, rw, rh);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.15, 0.18, 0.24, 0.68);
    cairo_set_line_width(cr, 1.2);
    cairo_stroke(cr);

    // Highlight active snapping edge when hovering or drawing along it
    std::optional<double> active_edge = hover_ruler_side_;
    if (snap_kind_ == "ruler") active_edge = snap_val_;
    if (active_edge) {
        double ey = (*active_edge >= 0) ? (rh / 2.0) : (-rh / 2.0);
        cairo_set_source_rgba(cr, 0.0, 0.47, 0.84, 0.95);
        cairo_set_line_width(cr, 3.0);
        cairo_move_to(cr, -rw / 2.0, ey);
        cairo_line_to(cr,  rw / 2.0, ey);
        cairo_stroke(cr);
    }

    double step = std::max(8.0, 12.0 * zoom);
    int count = static_cast<int>(rw / step);
    cairo_set_source_rgba(cr, 0.12, 0.14, 0.18, 0.75);
    cairo_set_line_width(cr, 1.0);
    for (int i = -count / 2; i <= count / 2; ++i) {
        double tx = i * step, tl = (i % 5 == 0) ? 13.0 : 7.0;
        cairo_move_to(cr, tx, -rh / 2); cairo_line_to(cr, tx, -rh / 2 + tl);
        cairo_move_to(cr, tx,  rh / 2); cairo_line_to(cr, tx,  rh / 2 - tl);
    }
    cairo_stroke(cr);
    cairo_restore(cr);

    // Draw upright center degree badge (always readable regardless of rotation!)
    cairo_save(cr);
    cairo_translate(cr, wp.x, wp.y);
    int deg = (static_cast<int>(std::llround(ruler.angle * 180.0 / kPi)) % 180 + 180) % 180;
    cairo_set_source_rgba(cr, 0.12, 0.14, 0.18, 0.88);
    cairo_arc(cr, 0, 0, 18, 0, 2 * kPi); cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.96);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 11);
    char lbl[16]; std::snprintf(lbl, sizeof(lbl), "%d°", deg);
    cairo_text_extents_t ext; cairo_text_extents(cr, lbl, &ext);
    cairo_move_to(cr, -ext.width / 2 - ext.x_bearing, -ext.height / 2 - ext.y_bearing);
    cairo_show_text(cr, lbl);
    cairo_restore(cr);
}

void SnipCanvas::draw_protractor(cairo_t* cr, double zoom) const {
    Point wp = img_to_widget(protractor.cx, protractor.cy);
    double rad = protractor.radius * zoom;
    cairo_save(cr);
    cairo_translate(cr, wp.x, wp.y);
    cairo_set_source_rgba(cr, 0.95, 0.96, 0.98, 0.55);
    cairo_arc(cr, 0, 0, rad, 0, 2 * kPi);
    cairo_arc_negative(cr, 0, 0, rad * 0.52, 2 * kPi, 0);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, 0.15, 0.18, 0.24, 0.72);
    cairo_set_line_width(cr, 1.3);
    cairo_arc(cr, 0, 0, rad, 0, 2 * kPi); cairo_stroke(cr);
    cairo_arc(cr, 0, 0, rad * 0.52, 0, 2 * kPi); cairo_stroke(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, -10, 0); cairo_line_to(cr, 10, 0);
    cairo_move_to(cr, 0, -10); cairo_line_to(cr, 0, 10);
    for (int d = 0; d < 360; d += 5) {
        double a = d * kPi / 180.0;
        double in = rad - (d % 30 == 0 ? 14 : (d % 10 == 0 ? 10 : 6));
        cairo_move_to(cr, std::cos(a) * in, std::sin(a) * in);
        cairo_line_to(cr, std::cos(a) * rad, std::sin(a) * rad);
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

void SnipCanvas::draw_crop_overlay(cairo_t* cr, double left, double top, double draw_w, double draw_h) const {
    const Rect& r = *pending_crop_;
    Point p1 = img_to_widget(r.x, r.y);
    Point p2 = img_to_widget(r.x + r.w, r.y + r.h);
    double cw = p2.x - p1.x, ch = p2.y - p1.y;

    cairo_save(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, left, top, draw_w, draw_h);
    cairo_rectangle(cr, p1.x, p1.y, cw, ch);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    cairo_fill(cr);
    cairo_restore(cr);

    cairo_save(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
    cairo_set_line_width(cr, 1.0);
    for (int i : {1, 2}) {
        cairo_move_to(cr, p1.x + cw * i / 3.0, p1.y); cairo_line_to(cr, p1.x + cw * i / 3.0, p2.y);
        cairo_move_to(cr, p1.x, p1.y + ch * i / 3.0); cairo_line_to(cr, p2.x, p1.y + ch * i / 3.0);
    }
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
    cairo_set_line_width(cr, 2.0);
    cairo_rectangle(cr, p1.x, p1.y, cw, ch);
    cairo_stroke(cr);

    double mx = (p1.x + p2.x) / 2.0, my = (p1.y + p2.y) / 2.0;
    Point pts[] = {{p1.x, p1.y}, {p2.x, p1.y}, {p1.x, p2.y}, {p2.x, p2.y}, {mx, p1.y}, {mx, p2.y}, {p1.x, my}, {p2.x, my}};
    for (const auto& h : pts) {
        cairo_set_source_rgba(cr, 1, 1, 1, 1);
        cairo_arc(cr, h.x, h.y, 6.0, 0, 2 * kPi); cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.0, 0.47, 0.84, 1.0);
        cairo_set_line_width(cr, 2.0); cairo_stroke(cr);
    }

    char lbl[64];
    std::snprintf(lbl, sizeof(lbl), "%d × %d", static_cast<int>(std::llround(r.w)), static_cast<int>(std::llround(r.h)));
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    cairo_text_extents_t ext; cairo_text_extents(cr, lbl, &ext);
    double bx = std::max(8.0, p1.x + (cw - ext.width) / 2.0 - 8.0);
    double by = p1.y > 34 ? p1.y - 28 : p1.y + 8;
    cairo_set_source_rgba(cr, 0.1, 0.11, 0.13, 0.88);
    cairo_rectangle(cr, bx, by, ext.width + 16, ext.height + 10); cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.96);
    cairo_move_to(cr, bx + 8 - ext.x_bearing, by + 5 - ext.y_bearing);
    cairo_show_text(cr, lbl);
    cairo_restore(cr);
}

} // namespace snip
