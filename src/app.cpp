#include "app.hpp"
#include "capture.hpp"
#include "icons.hpp"
#include "overlay.hpp"
#include "styles.hpp"

#include <algorithm>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;

namespace snip {

namespace {

const std::vector<std::string> kInkColors = {
    "#111111", "#ffffff", "#e81123", "#ff8c00", "#fff100",
    "#107c10", "#0099bc", "#0078d4", "#5c2d91", "#e3008c",
    "#8e562e", "#767676",
};

const std::vector<std::string> kHighlighterColors = {
    "#fff100", "#00ff7f", "#00e5ff", "#ff66cc", "#ff9f1c", "#d8b4fe",
};

const char* kSupportedMimes[] = {
    "image/png", "image/jpeg", "image/bmp", "image/gif",
    "image/tiff", "image/webp", "image/x-icon",
};

void add_css(GtkWidget* w, GtkCssProvider* prov) {
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gtk_style_context_add_provider(
        gtk_widget_get_style_context(w),
        GTK_STYLE_PROVIDER(prov),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    G_GNUC_END_IGNORE_DEPRECATIONS
}

void attach_simple_action(GActionMap* map, const char* name, std::function<void()> cb) {
    GSimpleAction* act = g_simple_action_new(name, nullptr);
    auto* heap_cb = new std::function<void()>(std::move(cb));
    g_signal_connect_data(
        act, "activate",
        G_CALLBACK(+[](GSimpleAction*, GVariant*, gpointer data) {
            (*static_cast<std::function<void()>*>(data))();
        }),
        heap_cb,
        [](gpointer data, GClosure*) { delete static_cast<std::function<void()>*>(data); },
        static_cast<GConnectFlags>(0)
    );
    g_action_map_add_action(map, G_ACTION(act));
    g_object_unref(act);
}

std::string timestamp_filename() {
    std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    char buf[64];
    std::strftime(buf, sizeof(buf), "Screenshot %Y-%m-%d %H%M%S.png", &tm);
    return buf;
}

std::pair<int, int> count_words_and_lines(const std::string& s) {
    int words = 0, lines = 0;
    std::istringstream iss(s);
    std::string line;
    while (std::getline(iss, line)) {
        ++lines;
        std::istringstream ls(line);
        std::string w;
        while (ls >> w) ++words;
    }
    return {words, lines};
}

} // namespace

// =========================================================================
// SnipWindow
// =========================================================================

SnipWindow::SnipWindow(SnipApplication* app)
    : app_(app), settings_(app->settings) {
    window_ = adw_application_window_new(GTK_APPLICATION(app_->gtk_app()));
    gtk_window_set_title(GTK_WINDOW(window_), kAppName);
    gtk_window_set_default_size(GTK_WINDOW(window_), 1080, 700);
    gtk_widget_set_size_request(window_, 560, 420);
    gtk_window_set_icon_name(GTK_WINDOW(window_), "snipping-tool");

    outline_preview_provider_ = gtk_css_provider_new();
    text_editor_css_ = gtk_css_provider_new();

    g_signal_connect(window_, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer data) -> gboolean {
        return static_cast<SnipWindow*>(data)->on_close_request() ? TRUE : FALSE;
    }), this);
    g_signal_connect(window_, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
        delete static_cast<SnipWindow*>(data);
    }), this);

    toast_overlay_ = adw_toast_overlay_new();
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window_), toast_overlay_);

    page_stack_ = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(page_stack_), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toast_overlay_), page_stack_);

    gtk_stack_add_named(GTK_STACK(page_stack_), build_main_page(), "main");
    gtk_stack_add_named(GTK_STACK(page_stack_), build_settings_page(), "settings");

    GtkEventController* keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint kv, guint, GdkModifierType st, gpointer data) -> gboolean {
        return static_cast<SnipWindow*>(data)->on_key_pressed(kv, st) ? TRUE : FALSE;
    }), this);
    gtk_widget_add_controller(window_, keys);

    GtkDropTarget* drop = gtk_drop_target_new(G_TYPE_FILE, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue* val, double, double, gpointer data) -> gboolean {
        auto* self = static_cast<SnipWindow*>(data);
        if (G_VALUE_HOLDS(val, G_TYPE_FILE)) {
            auto* f = G_FILE(g_value_get_object(val));
            if (f) {
                char* p = g_file_get_path(f);
                if (p) { self->open_image_path(p); g_free(p); return TRUE; }
            }
        }
        return FALSE;
    }), this);
    gtk_widget_add_controller(window_, GTK_EVENT_CONTROLLER(drop));

    dark_handler_id_ = g_signal_connect(
        adw_style_manager_get_default(), "notify::dark",
        G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) {
            static_cast<SnipWindow*>(data)->on_dark_changed();
        }),
        this
    );

    apply_outline();
    sync_toolbar_state();
}

SnipWindow::~SnipWindow() {
    if (dark_handler_id_) {
        g_signal_handler_disconnect(adw_style_manager_get_default(), dark_handler_id_);
        dark_handler_id_ = 0;
    }
    cleanup_popovers();
    for (auto& [k, prov] : tool_bar_providers_) {
        if (prov) g_object_unref(prov);
    }
    tool_bar_providers_.clear();
    if (outline_preview_provider_) { g_object_unref(outline_preview_provider_); outline_preview_provider_ = nullptr; }
    if (text_editor_css_) { g_object_unref(text_editor_css_); text_editor_css_ = nullptr; }
    app_->unregister_window(this);
}

void SnipWindow::cleanup_popovers() {
    if (popovers_cleaned_) return;
    popovers_cleaned_ = true;
    auto release_pop = [](GtkPopover*& p) {
        if (!p) return;
        if (GTK_IS_WIDGET(p) && gtk_widget_get_parent(GTK_WIDGET(p)) != nullptr) {
            gtk_widget_unparent(GTK_WIDGET(p));
        }
        g_object_unref(p);
        p = nullptr;
    };
    release_pop(eraser_popover_);
    release_pop(shape_popover_);
    release_pop(blur_popover_);
    release_pop(text_popover_);
    for (auto& [k, pop] : tool_popovers_) {
        release_pop(pop);
    }
    tool_popovers_.clear();
}

void SnipWindow::present() {
    gtk_widget_set_visible(window_, TRUE);
    gtk_window_present(GTK_WINDOW(window_));
}

GtkWidget* SnipWindow::tracked_icon(const std::string& name, int size, const std::string& color) {
    GtkWidget* img = make_icon_widget(name, size, color);
    if (color.empty()) theme_icons_.push_back({GTK_IMAGE(img), name, size});
    return img;
}

void SnipWindow::on_dark_changed() {
    for (const auto& ti : theme_icons_) update_icon_theme_color(ti.img, ti.name, ti.size);
}

void SnipWindow::set_bar_color(const std::string& key, GtkWidget* bar, const std::string& hex) {
    auto it = tool_bar_providers_.find(key);
    GtkCssProvider* prov = (it == tool_bar_providers_.end()) ? gtk_css_provider_new() : it->second;
    if (it == tool_bar_providers_.end()) { tool_bar_providers_[key] = prov; add_css(bar, prov); }
    std::string css = ".tool-color-bar { background-color: " + hex + "; }";
    gtk_css_provider_load_from_string(prov, css.c_str());
}

GtkWidget* SnipWindow::build_main_page() {
    GtkWidget* tv = adw_toolbar_view_new();
    GtkWidget* header = adw_header_bar_new();
    adw_header_bar_set_show_title(ADW_HEADER_BAR(header), TRUE);

    // LEFT GROUP: New split button + Open
    GtkWidget* left_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* new_group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(new_group, "new-snip-group");

    GtkWidget* new_btn = gtk_button_new();
    gtk_widget_add_css_class(new_btn, "new-snip-btn");
    gtk_widget_set_tooltip_text(new_btn, "New snip (Ctrl+N)");
    GtkWidget* inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(inner), make_icon_widget("new-snip", 16, "#ffffff"));
    gtk_box_append(GTK_BOX(inner), gtk_label_new("New"));
    gtk_button_set_child(GTK_BUTTON(new_btn), inner);
    g_signal_connect(new_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->start_snip(0);
    }), this);
    gtk_box_append(GTK_BOX(new_group), new_btn);

    GMenu* delay_menu = g_menu_new();
    g_menu_append(delay_menu, "Snip now", "win.snip-now");
    g_menu_append(delay_menu, "Snip in 3 seconds", "win.snip-delay-3");
    g_menu_append(delay_menu, "Snip in 10 seconds", "win.snip-delay-10");
    GtkWidget* delay_btn = gtk_menu_button_new();
    gtk_widget_add_css_class(delay_btn, "new-snip-dropdown");
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(delay_btn), "pan-down-symbolic");
    gtk_widget_set_tooltip_text(delay_btn, "Delayed snip options");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(delay_btn), G_MENU_MODEL(delay_menu));
    g_object_unref(delay_menu);
    gtk_box_append(GTK_BOX(new_group), delay_btn);
    gtk_box_append(GTK_BOX(left_box), new_group);

    GtkWidget* open_btn = gtk_button_new();
    gtk_widget_add_css_class(open_btn, "flat");
    gtk_widget_add_css_class(open_btn, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(open_btn), tracked_icon("open-file", 18));
    gtk_widget_set_tooltip_text(open_btn, "Open file (Ctrl+O)");
    g_signal_connect(open_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->open_file_dialog();
    }), this);
    gtk_box_append(GTK_BOX(left_box), open_btn);
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), left_box);

    // CENTER GROUP: Pen, Pencil, Highlighter, Eraser | Text, Rect, Circle, Arrow, Blur, Ruler, Crop | Undo, Redo
    GtkWidget* center = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);

    struct ToolDef {
        const char* key; const char* icon; const char* label;
        const std::vector<std::string>* colors; int min_sz; int max_sz;
        std::string cur_color; double cur_size;
    };
    ToolDef defs[] = {
        {"ballpoint", "ballpoint", "Ballpoint pen (B)", &kInkColors, 1, 32, settings_.ballpoint_color, settings_.ballpoint_size},
        {"pencil", "pencil", "Pencil (P)", &kInkColors, 1, 32, settings_.pencil_color, settings_.pencil_size},
        {"highlighter", "highlighter", "Highlighter (H)", &kHighlighterColors, 6, 48, settings_.highlighter_color, settings_.highlighter_size},
    };
    for (const auto& d : defs) {
        GtkWidget* btn = gtk_toggle_button_new();
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_add_css_class(btn, "toolbar-btn");
        gtk_widget_set_tooltip_text(btn, (std::string(d.label) + " — click again for color & size").c_str());

        GtkWidget* binner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_halign(binner, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(binner, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(binner), tracked_icon(d.icon, 17));
        GtkWidget* cbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(cbar, "tool-color-bar");
        set_bar_color(d.key, cbar, d.cur_color);
        gtk_box_append(GTK_BOX(binner), cbar);
        gtk_button_set_child(GTK_BUTTON(btn), binner);

        g_object_set_data_full(G_OBJECT(btn), "tool-key", g_strdup(d.key), g_free);
        g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
            auto* self = static_cast<SnipWindow*>(data);
            const char* key = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "tool-key"));
            if (self->canvas_->active_tool == key) {
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
                gtk_popover_popup(self->tool_popovers_[key]);
                return;
            }
            self->select_tool(key);
        }), this);

        GtkPopover* pop = build_ink_popover(d.key, d.label, *d.colors, d.min_sz, d.max_sz, d.cur_color, d.cur_size);
        g_object_ref_sink(pop);
        gtk_widget_set_parent(GTK_WIDGET(pop), btn);

        tool_buttons_[d.key] = GTK_TOGGLE_BUTTON(btn);
        tool_color_bars_[d.key] = cbar;
        tool_popovers_[d.key] = pop;
        gtk_box_append(GTK_BOX(center), btn);
    }

    GtkWidget* eraser_btn = gtk_toggle_button_new();
    gtk_widget_add_css_class(eraser_btn, "flat");
    gtk_widget_add_css_class(eraser_btn, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(eraser_btn), tracked_icon("eraser", 17));
    gtk_widget_set_tooltip_text(eraser_btn, "Eraser (E) — click again to erase all");
    g_signal_connect(eraser_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (self->canvas_->active_tool == "eraser") {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
            gtk_popover_popup(self->eraser_popover_);
            return;
        }
        self->select_tool("eraser");
    }), this);
    tool_buttons_["eraser"] = GTK_TOGGLE_BUTTON(eraser_btn);
    eraser_popover_ = build_eraser_popover();
    g_object_ref_sink(eraser_popover_);
    gtk_widget_set_parent(GTK_WIDGET(eraser_popover_), eraser_btn);
    gtk_box_append(GTK_BOX(center), eraser_btn);

    gtk_box_append(GTK_BOX(center), gtk_separator_new(GTK_ORIENTATION_VERTICAL));

    // TEXT BOX TOOL (replaces Touch Writing!)
    GtkWidget* text_btn = gtk_toggle_button_new();
    gtk_widget_add_css_class(text_btn, "flat");
    gtk_widget_add_css_class(text_btn, "toolbar-btn");
    GtkWidget* tinner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_halign(tinner, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(tinner, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(tinner), tracked_icon("text-box", 17));
    GtkWidget* tbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(tbar, "tool-color-bar");
    set_bar_color("text", tbar, settings_.text_color);
    gtk_box_append(GTK_BOX(tinner), tbar);
    gtk_button_set_child(GTK_BUTTON(text_btn), tinner);
    gtk_widget_set_tooltip_text(text_btn, "Text box (T) — click again for color & font size");
    g_signal_connect(text_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (self->canvas_->active_tool == "text") {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
            gtk_popover_popup(self->text_popover_);
            return;
        }
        self->select_tool("text");
    }), this);
    text_popover_ = build_text_popover();
    g_object_ref_sink(text_popover_);
    gtk_widget_set_parent(GTK_WIDGET(text_popover_), text_btn);
    tool_buttons_["text"] = GTK_TOGGLE_BUTTON(text_btn);
    tool_color_bars_["text"] = tbar;
    gtk_box_append(GTK_BOX(center), text_btn);

    // SHAPES: Rectangle/Square, Circle/Ellipse, Arrow (sharing ref-counted shape_popover_)
    shape_popover_ = build_shape_popover();
    g_object_ref_sink(shape_popover_);
    struct ShapeBtnDef { const char* key; const char* icon; const char* tip; };
    ShapeBtnDef sdefs[] = {
        {"rect",   "shape-rect",   "Rectangle / Square (U, hold Shift for square) — click again for style"},
        {"circle", "shape-circle", "Circle / Ellipse (I, hold Shift for circle) — click again for style"},
        {"arrow",  "shape-arrow",  "Arrow (A, hold Shift for 45° snap) — click again for style"},
    };
    bool shape_parented = false;
    for (const auto& sd : sdefs) {
        GtkWidget* btn = gtk_toggle_button_new();
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_add_css_class(btn, "toolbar-btn");
        gtk_button_set_child(GTK_BUTTON(btn), tracked_icon(sd.icon, 17));
        gtk_widget_set_tooltip_text(btn, sd.tip);
        g_object_set_data_full(G_OBJECT(btn), "tool-key", g_strdup(sd.key), g_free);
        g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
            auto* self = static_cast<SnipWindow*>(data);
            const char* key = static_cast<const char*>(g_object_get_data(G_OBJECT(b), "tool-key"));
            if (self->canvas_->active_tool == key) {
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
                if (gtk_widget_get_parent(GTK_WIDGET(self->shape_popover_)) != GTK_WIDGET(b)) {
                    if (gtk_widget_get_parent(GTK_WIDGET(self->shape_popover_)) != nullptr) {
                        gtk_widget_unparent(GTK_WIDGET(self->shape_popover_));
                    }
                    gtk_widget_set_parent(GTK_WIDGET(self->shape_popover_), GTK_WIDGET(b));
                }
                gtk_popover_popup(self->shape_popover_);
                return;
            }
            self->select_tool(key);
        }), this);
        if (!shape_parented) {
            gtk_widget_set_parent(GTK_WIDGET(shape_popover_), btn);
            shape_parented = true;
        }
        tool_buttons_[sd.key] = GTK_TOGGLE_BUTTON(btn);
        gtk_box_append(GTK_BOX(center), btn);
    }

    // BLUR / PIXELATE REDACT TOOL
    GtkWidget* blur_btn = gtk_toggle_button_new();
    gtk_widget_add_css_class(blur_btn, "flat");
    gtk_widget_add_css_class(blur_btn, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(blur_btn), tracked_icon("blur", 17));
    gtk_widget_set_tooltip_text(blur_btn, "Blur / Pixelate (X) — click again for mode & strength");
    g_signal_connect(blur_btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (self->canvas_->active_tool == "blur") {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
            gtk_popover_popup(self->blur_popover_);
            return;
        }
        self->select_tool("blur");
    }), this);
    blur_popover_ = build_blur_popover();
    g_object_ref_sink(blur_popover_);
    gtk_widget_set_parent(GTK_WIDGET(blur_popover_), blur_btn);
    tool_buttons_["blur"] = GTK_TOGGLE_BUTTON(blur_btn);
    gtk_box_append(GTK_BOX(center), blur_btn);

    // Ruler / Protractor
    aid_btn_ = gtk_menu_button_new();
    gtk_widget_add_css_class(aid_btn_, "flat");
    gtk_widget_add_css_class(aid_btn_, "toolbar-btn");
    gtk_menu_button_set_child(GTK_MENU_BUTTON(aid_btn_), tracked_icon("ruler", 17));
    gtk_widget_set_tooltip_text(aid_btn_, "Ruler & Protractor");
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(aid_btn_), GTK_WIDGET(build_aid_popover()));
    gtk_box_append(GTK_BOX(center), aid_btn_);

    // Crop
    crop_btn_ = gtk_toggle_button_new();
    gtk_widget_add_css_class(crop_btn_, "flat");
    gtk_widget_add_css_class(crop_btn_, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(crop_btn_), tracked_icon("crop", 17));
    gtk_widget_set_tooltip_text(crop_btn_, "Image crop (C)");
    g_signal_connect(crop_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (!self->canvas_->has_image()) { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(self->crop_btn_), FALSE); return; }
        if (self->canvas_->crop_mode()) self->canvas_->cancel_crop();
        else self->canvas_->enter_crop_mode();
    }), this);
    gtk_box_append(GTK_BOX(center), crop_btn_);

    gtk_box_append(GTK_BOX(center), gtk_separator_new(GTK_ORIENTATION_VERTICAL));

    undo_btn_ = gtk_button_new();
    gtk_widget_add_css_class(undo_btn_, "flat");
    gtk_widget_add_css_class(undo_btn_, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(undo_btn_), tracked_icon("undo", 17));
    gtk_widget_set_tooltip_text(undo_btn_, "Undo (Ctrl+Z)");
    g_signal_connect(undo_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->canvas_->undo();
    }), this);
    gtk_box_append(GTK_BOX(center), undo_btn_);

    redo_btn_ = gtk_button_new();
    gtk_widget_add_css_class(redo_btn_, "flat");
    gtk_widget_add_css_class(redo_btn_, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(redo_btn_), tracked_icon("redo", 17));
    gtk_widget_set_tooltip_text(redo_btn_, "Redo (Ctrl+Y)");
    g_signal_connect(redo_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->canvas_->redo();
    }), this);
    gtk_box_append(GTK_BOX(center), redo_btn_);

    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), center);

    // RIGHT GROUP: OCR, Zoom, Save, Copy, Share, More
    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);

    ocr_btn_ = gtk_button_new();
    gtk_widget_add_css_class(ocr_btn_, "flat");
    gtk_widget_add_css_class(ocr_btn_, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(ocr_btn_), tracked_icon("ocr", 18));
    gtk_widget_set_tooltip_text(ocr_btn_, "Extract text from image (OCR)");
    g_signal_connect(ocr_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->run_ocr();
    }), this);
    gtk_box_append(GTK_BOX(right), ocr_btn_);

    zoom_btn_ = gtk_menu_button_new();
    gtk_widget_add_css_class(zoom_btn_, "flat");
    gtk_widget_add_css_class(zoom_btn_, "toolbar-btn");
    gtk_menu_button_set_child(GTK_MENU_BUTTON(zoom_btn_), tracked_icon("zoom", 17));
    gtk_widget_set_tooltip_text(zoom_btn_, "Zoom (Ctrl+Scroll)");
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(zoom_btn_), GTK_WIDGET(build_zoom_popover()));
    gtk_box_append(GTK_BOX(right), zoom_btn_);

    save_btn_ = gtk_button_new();
    gtk_widget_add_css_class(save_btn_, "flat");
    gtk_widget_add_css_class(save_btn_, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(save_btn_), tracked_icon("save", 17));
    gtk_widget_set_tooltip_text(save_btn_, "Save as (Ctrl+S)");
    g_signal_connect(save_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->save_as_dialog();
    }), this);
    gtk_box_append(GTK_BOX(right), save_btn_);

    copy_btn_ = gtk_button_new();
    gtk_widget_add_css_class(copy_btn_, "flat");
    gtk_widget_add_css_class(copy_btn_, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(copy_btn_), tracked_icon("copy", 17));
    gtk_widget_set_tooltip_text(copy_btn_, "Copy (Ctrl+C)");
    g_signal_connect(copy_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->copy_to_clipboard(true);
    }), this);
    gtk_box_append(GTK_BOX(right), copy_btn_);

    share_btn_ = gtk_button_new();
    gtk_widget_add_css_class(share_btn_, "flat");
    gtk_widget_add_css_class(share_btn_, "toolbar-btn");
    gtk_button_set_child(GTK_BUTTON(share_btn_), tracked_icon("share", 17));
    gtk_widget_set_tooltip_text(share_btn_, "Open with default viewer / Share");
    g_signal_connect(share_btn_, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->open_with_external();
    }), this);
    gtk_box_append(GTK_BOX(right), share_btn_);

    GMenu* more_menu = g_menu_new();
    GMenu* s1 = g_menu_new();
    g_menu_append(s1, "Extract text (OCR)", "win.ocr");
    g_menu_append(s1, "Open with...", "win.open-with");
    g_menu_append(s1, "Print snip", "win.print-snip");
    g_menu_append_section(more_menu, nullptr, G_MENU_MODEL(s1));
    GMenu* s2 = g_menu_new();
    g_menu_append(s2, "Settings", "win.settings");
    g_menu_append(s2, "About Snip & Sketch", "win.about");
    g_menu_append_section(more_menu, nullptr, G_MENU_MODEL(s2));
    g_object_unref(s1);
    g_object_unref(s2);

    GtkWidget* more_btn = gtk_menu_button_new();
    gtk_widget_add_css_class(more_btn, "flat");
    gtk_widget_add_css_class(more_btn, "toolbar-btn");
    gtk_menu_button_set_child(GTK_MENU_BUTTON(more_btn), tracked_icon("more", 17));
    gtk_widget_set_tooltip_text(more_btn, "See more");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(more_btn), G_MENU_MODEL(more_menu));
    g_object_unref(more_menu);
    gtk_box_append(GTK_BOX(right), more_btn);

    adw_header_bar_pack_end(ADW_HEADER_BAR(header), right);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(tv), header);

    content_stack_ = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(content_stack_), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_add_named(GTK_STACK(content_stack_), build_landing_view(), "landing");
    gtk_stack_add_named(GTK_STACK(content_stack_), build_canvas_view(), "canvas");
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(tv), content_stack_);

    GtkWidget* status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_widget_add_css_class(status, "status-bar");
    status_left_ = gtk_label_new("Ready");
    gtk_widget_set_halign(status_left_, GTK_ALIGN_START);
    gtk_widget_set_hexpand(status_left_, TRUE);
    status_right_ = gtk_label_new("");
    gtk_widget_set_halign(status_right_, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(status), status_left_);
    gtk_box_append(GTK_BOX(status), status_right_);
    adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(tv), status);

    register_actions();
    return tv;
}

GtkWidget* SnipWindow::build_landing_view() {
    GtkWidget* sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

    GtkWidget* center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18);
    gtk_widget_set_valign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(center, 32);
    gtk_widget_set_margin_bottom(center, 32);
    gtk_widget_set_margin_start(center, 32);
    gtk_widget_set_margin_end(center, 32);

    fs::path svg = fs::path(get_assets_dir()) / "Landing.svg";
    if (fs::exists(svg)) {
        GtkWidget* card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(card, "landing-illustration-card");
        gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
        GtkWidget* pic = gtk_picture_new_for_filename(svg.c_str());
        gtk_widget_set_size_request(pic, 460, 208);
        gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_CONTAIN);
        gtk_box_append(GTK_BOX(card), pic);
        gtk_box_append(GTK_BOX(center), card);
    }

    GtkWidget* title = gtk_label_new("Press Super + Shift + S to snip what's on your screen");
    gtk_widget_add_css_class(title, "landing-title");
    gtk_label_set_wrap(GTK_LABEL(title), TRUE);
    gtk_label_set_justify(GTK_LABEL(title), GTK_JUSTIFY_CENTER);
    gtk_box_append(GTK_BOX(center), title);

    GtkWidget* sub = gtk_label_new("Capture, annotate with shapes, blur, and text, extract text with OCR, or open any image.");
    gtk_widget_add_css_class(sub, "landing-subtitle");
    gtk_label_set_wrap(GTK_LABEL(sub), TRUE);
    gtk_label_set_justify(GTK_LABEL(sub), GTK_JUSTIFY_CENTER);
    gtk_box_append(GTK_BOX(center), sub);

    GtkWidget* kbd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(kbd, GTK_ALIGN_CENTER);
    const char* keys[] = {"Super", "Shift", "S"};
    for (int i = 0; i < 3; ++i) {
        if (i > 0) { GtkWidget* p = gtk_label_new("+"); gtk_widget_add_css_class(p, "dim-label"); gtk_box_append(GTK_BOX(kbd), p); }
        GtkWidget* k = gtk_label_new(keys[i]);
        gtk_widget_add_css_class(k, "kbd-badge");
        gtk_box_append(GTK_BOX(kbd), k);
    }
    gtk_box_append(GTK_BOX(center), kbd);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(row, 6);
    GtkWidget* snip_btn = gtk_button_new_with_label("New snip");
    gtk_widget_add_css_class(snip_btn, "new-snip-btn");
    gtk_widget_add_css_class(snip_btn, "hero-btn");
    g_signal_connect(snip_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->start_snip(0);
    }), this);
    GtkWidget* open_btn = gtk_button_new_with_label("Open file");
    gtk_widget_add_css_class(open_btn, "hero-btn");
    g_signal_connect(open_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->open_file_dialog();
    }), this);
    gtk_box_append(GTK_BOX(row), snip_btn);
    gtk_box_append(GTK_BOX(row), open_btn);
    gtk_box_append(GTK_BOX(center), row);

    recent_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(recent_box_, 16);
    gtk_widget_set_halign(recent_box_, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(center), recent_box_);
    refresh_recent_gallery();

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), center);
    return sc;
}

void SnipWindow::refresh_recent_gallery() {
    if (!recent_box_) return;
    while (GtkWidget* ch = gtk_widget_get_first_child(recent_box_)) gtk_box_remove(GTK_BOX(recent_box_), ch);
    std::vector<std::string> existing;
    for (const auto& p : settings_.recent_snips) {
        if (fs::is_regular_file(p)) { existing.push_back(p); if (existing.size() >= 4) break; }
    }
    if (existing.empty()) return;
    GtkWidget* hdr = gtk_label_new("Recent snips");
    gtk_widget_add_css_class(hdr, "dim-label");
    gtk_widget_add_css_class(hdr, "heading");
    gtk_box_append(GTK_BOX(recent_box_), hdr);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    for (const auto& p : existing) {
        GError* err = nullptr;
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(p.c_str(), 150, 92, TRUE, &err);
        if (!pb) { if (err) g_error_free(err); continue; }
        int tw = gdk_pixbuf_get_width(pb);
        int th = gdk_pixbuf_get_height(pb);
        int ts = gdk_pixbuf_get_rowstride(pb);
        bool has_alpha = gdk_pixbuf_get_has_alpha(pb);
        GBytes* gb = g_bytes_new(gdk_pixbuf_get_pixels(pb), static_cast<gsize>(ts) * th);
        GdkMemoryTextureBuilder* builder = gdk_memory_texture_builder_new();
        gdk_memory_texture_builder_set_bytes(builder, gb);
        gdk_memory_texture_builder_set_stride(builder, ts);
        gdk_memory_texture_builder_set_width(builder, tw);
        gdk_memory_texture_builder_set_height(builder, th);
        gdk_memory_texture_builder_set_format(builder, has_alpha ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8);
        GdkTexture* tex = gdk_memory_texture_builder_build(builder);
        g_object_unref(builder);
        g_bytes_unref(gb);
        g_object_unref(pb);
        GtkWidget* btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "recent-thumb-btn");
        gtk_widget_set_tooltip_text(btn, p.c_str());
        GtkWidget* pic = gtk_picture_new_for_paintable(GDK_PAINTABLE(tex));
        g_object_unref(tex);
        gtk_widget_set_size_request(pic, 150, 92);
        gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_COVER);
        gtk_button_set_child(GTK_BUTTON(btn), pic);
        g_object_set_data_full(G_OBJECT(btn), "recent-path", g_strdup(p.c_str()), g_free);
        g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
            static_cast<SnipWindow*>(data)->open_image_path(static_cast<const char*>(g_object_get_data(G_OBJECT(b), "recent-path")));
        }), this);
        gtk_box_append(GTK_BOX(row), btn);
    }
    if (gtk_widget_get_first_child(row)) gtk_box_append(GTK_BOX(recent_box_), row);
}

GtkWidget* SnipWindow::build_canvas_view() {
    canvas_overlay_ = gtk_overlay_new();
    gtk_widget_add_css_class(canvas_overlay_, "canvas-backdrop");

    canvas_ = std::make_unique<SnipCanvas>(
        [this]() { sync_toolbar_state(); },
        [this](bool active) {
            gtk_widget_set_visible(crop_bar_, active);
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(crop_btn_), active);
        },
        [this](double z) {
            int pct = static_cast<int>(std::llround(z * 100.0));
            char buf[32]; std::snprintf(buf, sizeof(buf), "%d%%", pct);
            gtk_label_set_text(GTK_LABEL(zoom_pct_label_), buf);
            zoom_scale_guard_ = true;
            gtk_range_set_value(GTK_RANGE(zoom_scale_), std::clamp(pct, 25, 400));
            zoom_scale_guard_ = false;
            update_status_bar();
        },
        [this](double ix, double iy, double wx, double wy) {
            open_inline_text_editor(ix, iy, wx, wy);
        }
    );
    canvas_->ballpoint_color = settings_.ballpoint_color;
    canvas_->ballpoint_size = settings_.ballpoint_size;
    canvas_->pencil_color = settings_.pencil_color;
    canvas_->pencil_size = settings_.pencil_size;
    canvas_->highlighter_color = settings_.highlighter_color;
    canvas_->highlighter_size = settings_.highlighter_size;
    canvas_->shape_color = settings_.shape_color;
    canvas_->shape_size = settings_.shape_size;
    canvas_->shape_fill = settings_.shape_fill;
    canvas_->text_color = settings_.text_color;
    canvas_->text_size = settings_.text_size;
    canvas_->text_bold = settings_.text_bold;
    canvas_->blur_mode = settings_.blur_mode;
    canvas_->blur_strength = settings_.blur_strength;
    gtk_overlay_set_child(GTK_OVERLAY(canvas_overlay_), canvas_->widget());

    // Floating Crop bar
    crop_bar_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(crop_bar_, "crop-action-bar");
    gtk_widget_set_halign(crop_bar_, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(crop_bar_, GTK_ALIGN_START);
    gtk_widget_set_margin_top(crop_bar_, 14);
    gtk_widget_set_visible(crop_bar_, FALSE);

    GtkWidget* lbl = gtk_label_new("Image crop");
    gtk_widget_set_margin_start(lbl, 6); gtk_widget_set_margin_end(lbl, 6);
    gtk_box_append(GTK_BOX(crop_bar_), lbl);

    GtkWidget* apply_btn = gtk_button_new();
    gtk_widget_add_css_class(apply_btn, "suggested-action");
    GtkWidget* ai = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(ai), make_icon_widget("check", 16, "#ffffff"));
    gtk_box_append(GTK_BOX(ai), gtk_label_new("Apply"));
    gtk_button_set_child(GTK_BUTTON(apply_btn), ai);
    g_signal_connect(apply_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->canvas_->apply_crop();
    }), this);
    gtk_box_append(GTK_BOX(crop_bar_), apply_btn);

    GtkWidget* cancel_btn = gtk_button_new();
    GtkWidget* ci = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(ci), make_icon_widget("close", 16, "#f3f4f6"));
    gtk_box_append(GTK_BOX(ci), gtk_label_new("Cancel"));
    gtk_button_set_child(GTK_BUTTON(cancel_btn), ci);
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->canvas_->cancel_crop();
    }), this);
    gtk_box_append(GTK_BOX(crop_bar_), cancel_btn);
    gtk_overlay_add_overlay(GTK_OVERLAY(canvas_overlay_), crop_bar_);

    // Floating Inline Text Box editor (shown at exact click point!)
    text_editor_box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(text_editor_box_, "inline-text-box");
    gtk_widget_set_halign(text_editor_box_, GTK_ALIGN_START);
    gtk_widget_set_valign(text_editor_box_, GTK_ALIGN_START);
    gtk_widget_set_visible(text_editor_box_, FALSE);

    text_editor_view_ = gtk_text_view_new();
    gtk_widget_add_css_class(text_editor_view_, "inline-text-view");
    gtk_widget_set_size_request(text_editor_view_, 220, 44);
    add_css(text_editor_view_, text_editor_css_);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text_editor_view_), GTK_WRAP_WORD_CHAR);

    GtkEventController* tv_keys = gtk_event_controller_key_new();
    g_signal_connect(tv_keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint kv, guint, GdkModifierType st, gpointer data) -> gboolean {
        auto* self = static_cast<SnipWindow*>(data);
        bool ctrl = (st & GDK_CONTROL_MASK) != 0;
        if (kv == GDK_KEY_Escape) { self->cancel_inline_text(); return TRUE; }
        if (ctrl && (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter)) { self->commit_inline_text(); return TRUE; }
        return FALSE;
    }), this);
    gtk_widget_add_controller(text_editor_view_, tv_keys);
    gtk_box_append(GTK_BOX(text_editor_box_), text_editor_view_);

    GtkWidget* tv_actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* tv_hint = gtk_label_new("Ctrl+Enter to place • Esc to cancel");
    gtk_widget_add_css_class(tv_hint, "dim-label");
    gtk_widget_set_hexpand(tv_hint, TRUE);
    gtk_widget_set_halign(tv_hint, GTK_ALIGN_START);
    GtkWidget* tv_cancel = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(tv_cancel, "flat");
    g_signal_connect(tv_cancel, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->cancel_inline_text();
    }), this);
    GtkWidget* tv_ok = gtk_button_new_with_label("Place");
    gtk_widget_add_css_class(tv_ok, "new-snip-btn");
    g_signal_connect(tv_ok, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->commit_inline_text();
    }), this);
    gtk_box_append(GTK_BOX(tv_actions), tv_hint);
    gtk_box_append(GTK_BOX(tv_actions), tv_cancel);
    gtk_box_append(GTK_BOX(tv_actions), tv_ok);
    gtk_box_append(GTK_BOX(text_editor_box_), tv_actions);
    gtk_overlay_add_overlay(GTK_OVERLAY(canvas_overlay_), text_editor_box_);

    return canvas_overlay_;
}

void SnipWindow::open_inline_text_editor(double ix, double iy, double wx, double wy) {
    // Commit any previous open box first
    if (gtk_widget_get_visible(text_editor_box_)) {
        commit_inline_text();
    }
    pending_text_ix_ = ix;
    pending_text_iy_ = iy;

    std::string css = ".inline-text-view { color: " + settings_.text_color +
                      "; font-size: " + std::to_string(static_cast<int>(std::clamp(settings_.text_size, 12.0, 48.0))) +
                      "px; font-weight: " + (settings_.text_bold ? "700" : "400") + "; }";
    gtk_css_provider_load_from_string(text_editor_css_, css.c_str());

    int max_x = std::max(12, gtk_widget_get_width(canvas_overlay_) - 290);
    int max_y = std::max(12, gtk_widget_get_height(canvas_overlay_) - 120);
    gtk_widget_set_margin_start(text_editor_box_, std::clamp(static_cast<int>(wx), 12, max_x));
    gtk_widget_set_margin_top(text_editor_box_, std::clamp(static_cast<int>(wy), 12, max_y));

    GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_editor_view_));
    gtk_text_buffer_set_text(buf, "", 0);
    gtk_widget_set_visible(text_editor_box_, TRUE);
    gtk_widget_grab_focus(text_editor_view_);
}

void SnipWindow::commit_inline_text() {
    if (!gtk_widget_get_visible(text_editor_box_)) return;
    GtkTextBuffer* buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_editor_view_));
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buf, &start, &end);
    char* raw = gtk_text_buffer_get_text(buf, &start, &end, FALSE);
    std::string text = raw ? raw : "";
    if (raw) g_free(raw);
    gtk_widget_set_visible(text_editor_box_, FALSE);
    canvas_->add_text_annotation(pending_text_ix_, pending_text_iy_, text);
    gtk_widget_grab_focus(canvas_->widget());
}

void SnipWindow::cancel_inline_text() {
    gtk_widget_set_visible(text_editor_box_, FALSE);
    gtk_widget_grab_focus(canvas_->widget());
}

GtkPopover* SnipWindow::build_ink_popover(
    const std::string& key, const std::string& title,
    const std::vector<std::string>& colors, int min_sz, int max_sz,
    const std::string& cur_color, double cur_size
) {
    GtkPopover* pop = GTK_POPOVER(gtk_popover_new());
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    GtkWidget* lbl = gtk_label_new(title.c_str());
    gtk_widget_add_css_class(lbl, "heading");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), lbl);

    struct SwatchCtx {
        SnipWindow* win; std::string key;
        std::vector<std::pair<std::string, GtkWidget*>> buttons;
        void apply_color(const std::string& hex) {
            if (key == "ballpoint") { win->canvas_->ballpoint_color = hex; win->settings_.ballpoint_color = hex; }
            else if (key == "pencil") { win->canvas_->pencil_color = hex; win->settings_.pencil_color = hex; }
            else if (key == "highlighter") { win->canvas_->highlighter_color = hex; win->settings_.highlighter_color = hex; }
            else if (key == "shape") { win->canvas_->shape_color = hex; win->settings_.shape_color = hex; }
            else if (key == "text") { win->canvas_->text_color = hex; win->settings_.text_color = hex; }
            win->settings_.save();
            if (auto it = win->tool_color_bars_.find(key); it != win->tool_color_bars_.end()) {
                win->set_bar_color(key, it->second, hex);
            }
            for (const auto& [c, b] : buttons) {
                if (c == hex) gtk_widget_add_css_class(b, "color-swatch-active");
                else gtk_widget_remove_css_class(b, "color-swatch-active");
            }
        }
    };
    auto* ctx = new SwatchCtx{this, key, {}};
    g_object_set_data_full(G_OBJECT(pop), "swatch-ctx", ctx, [](gpointer p) { delete static_cast<SwatchCtx*>(p); });

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6); gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
    int cols = std::min(6, static_cast<int>(colors.size()));
    for (size_t i = 0; i < colors.size(); ++i) {
        GtkWidget* sb = gtk_button_new();
        gtk_widget_add_css_class(sb, "color-swatch");
        if (colors[i] == cur_color) gtk_widget_add_css_class(sb, "color-swatch-active");
        GtkCssProvider* prov = gtk_css_provider_new();
        gtk_css_provider_load_from_string(prov, ("button { background-color: " + colors[i] + "; }").c_str());
        add_css(sb, prov); g_object_unref(prov);
        g_object_set_data_full(G_OBJECT(sb), "swatch-color", g_strdup(colors[i].c_str()), g_free);
        g_signal_connect(sb, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer data) {
            static_cast<SwatchCtx*>(data)->apply_color(static_cast<const char*>(g_object_get_data(G_OBJECT(b), "swatch-color")));
        }), ctx);
        gtk_grid_attach(GTK_GRID(grid), sb, static_cast<int>(i) % cols, static_cast<int>(i) / cols, 1, 1);
        ctx->buttons.push_back({colors[i], sb});
    }
    gtk_box_append(GTK_BOX(box), grid);

    GtkWidget* crow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* clbl = gtk_label_new("Custom color");
    gtk_widget_set_hexpand(clbl, TRUE); gtk_widget_set_halign(clbl, GTK_ALIGN_START);
    GtkWidget* cbtn = gtk_color_dialog_button_new(gtk_color_dialog_new());
    GdkRGBA init_rgba = hex_to_gdk_rgba(cur_color);
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(cbtn), &init_rgba);
    g_signal_connect(cbtn, "notify::rgba", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        if (const GdkRGBA* rgba = gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(o)))
            static_cast<SwatchCtx*>(data)->apply_color(gdk_rgba_to_hex(*rgba));
    }), ctx);
    gtk_box_append(GTK_BOX(crow), clbl); gtk_box_append(GTK_BOX(crow), cbtn);
    gtk_box_append(GTK_BOX(box), crow);

    GtkWidget* srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(srow), gtk_label_new(key == "text" ? "Font" : "Size"));
    GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, min_sz, max_sz, 1);
    gtk_range_set_value(GTK_RANGE(scale), cur_size);
    gtk_widget_set_size_request(scale, 150, -1); gtk_widget_set_hexpand(scale, TRUE);
    char sbuf[32]; std::snprintf(sbuf, sizeof(sbuf), "%d px", static_cast<int>(std::llround(cur_size)));
    GtkWidget* sv = gtk_label_new(sbuf); gtk_widget_add_css_class(sv, "dim-label");

    struct SizeCtx { SnipWindow* win; std::string key; GtkLabel* lbl; };
    auto* sctx = new SizeCtx{this, key, GTK_LABEL(sv)};
    g_object_set_data_full(G_OBJECT(scale), "size-ctx", sctx, [](gpointer p) { delete static_cast<SizeCtx*>(p); });
    g_signal_connect(scale, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer data) {
        auto* c = static_cast<SizeCtx*>(data);
        double v = gtk_range_get_value(r);
        char b[32]; std::snprintf(b, sizeof(b), "%d px", static_cast<int>(std::llround(v)));
        gtk_label_set_text(c->lbl, b);
        if (c->key == "ballpoint") { c->win->canvas_->ballpoint_size = v; c->win->settings_.ballpoint_size = v; }
        else if (c->key == "pencil") { c->win->canvas_->pencil_size = v; c->win->settings_.pencil_size = v; }
        else if (c->key == "highlighter") { c->win->canvas_->highlighter_size = v; c->win->settings_.highlighter_size = v; }
        else if (c->key == "shape") { c->win->canvas_->shape_size = v; c->win->settings_.shape_size = v; }
        else if (c->key == "text") { c->win->canvas_->text_size = v; c->win->settings_.text_size = v; }
        c->win->settings_.save();
    }), sctx);
    gtk_box_append(GTK_BOX(srow), scale); gtk_box_append(GTK_BOX(srow), sv);
    gtk_box_append(GTK_BOX(box), srow);

    gtk_popover_set_child(pop, box);
    return pop;
}

GtkPopover* SnipWindow::build_shape_popover() {
    GtkPopover* pop = build_ink_popover("shape", "Shape & Arrow style", kInkColors, 1, 20, settings_.shape_color, settings_.shape_size);
    GtkWidget* box = gtk_popover_get_child(pop);
    GtkWidget* fill_cb = gtk_check_button_new_with_label("Fill shapes (Rectangle / Circle)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(fill_cb), settings_.shape_fill);
    g_signal_connect(fill_cb, "toggled", G_CALLBACK(+[](GtkCheckButton* b, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        bool f = gtk_check_button_get_active(b);
        self->settings_.shape_fill = f;
        self->canvas_->shape_fill = f;
        self->settings_.save();
    }), this);
    gtk_box_append(GTK_BOX(box), fill_cb);
    return pop;
}

GtkPopover* SnipWindow::build_text_popover() {
    GtkPopover* pop = build_ink_popover("text", "Text box style", kInkColors, 10, 96, settings_.text_color, settings_.text_size);
    GtkWidget* box = gtk_popover_get_child(pop);
    GtkWidget* bold_cb = gtk_check_button_new_with_label("Bold text");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(bold_cb), settings_.text_bold);
    g_signal_connect(bold_cb, "toggled", G_CALLBACK(+[](GtkCheckButton* b, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        bool bold = gtk_check_button_get_active(b);
        self->settings_.text_bold = bold;
        self->canvas_->text_bold = bold;
        self->settings_.save();
    }), this);
    gtk_box_append(GTK_BOX(box), bold_cb);
    return pop;
}

GtkPopover* SnipWindow::build_blur_popover() {
    GtkPopover* pop = GTK_POPOVER(gtk_popover_new());
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);

    GtkWidget* lbl = gtk_label_new("Blur / Redact");
    gtk_widget_add_css_class(lbl, "heading");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), lbl);

    GtkWidget* mode_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* b_pix = gtk_toggle_button_new_with_label("Pixelate");
    GtkWidget* b_blr = gtk_toggle_button_new_with_label("Smooth blur");
    gtk_widget_set_hexpand(b_pix, TRUE);
    gtk_widget_set_hexpand(b_blr, TRUE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b_pix), settings_.blur_mode != "blur");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b_blr), settings_.blur_mode == "blur");

    struct BlurCtx { SnipWindow* win; GtkToggleButton* pix; GtkToggleButton* blr; bool guard = false; };
    auto* ctx = new BlurCtx{this, GTK_TOGGLE_BUTTON(b_pix), GTK_TOGGLE_BUTTON(b_blr)};
    g_object_set_data_full(G_OBJECT(pop), "blur-ctx", ctx, [](gpointer p) { delete static_cast<BlurCtx*>(p); });
    g_signal_connect(b_pix, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer data) {
        auto* c = static_cast<BlurCtx*>(data);
        if (c->guard || !gtk_toggle_button_get_active(b)) return;
        c->guard = true; gtk_toggle_button_set_active(c->blr, FALSE); c->guard = false;
        c->win->settings_.blur_mode = "pixelate";
        c->win->canvas_->blur_mode = "pixelate";
        c->win->settings_.save();
    }), ctx);
    g_signal_connect(b_blr, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer data) {
        auto* c = static_cast<BlurCtx*>(data);
        if (c->guard || !gtk_toggle_button_get_active(b)) return;
        c->guard = true; gtk_toggle_button_set_active(c->pix, FALSE); c->guard = false;
        c->win->settings_.blur_mode = "blur";
        c->win->canvas_->blur_mode = "blur";
        c->win->settings_.save();
    }), ctx);
    gtk_box_append(GTK_BOX(mode_row), b_pix);
    gtk_box_append(GTK_BOX(mode_row), b_blr);
    gtk_box_append(GTK_BOX(box), mode_row);

    GtkWidget* srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(srow), gtk_label_new("Strength"));
    GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 4, 48, 2);
    gtk_range_set_value(GTK_RANGE(scale), settings_.blur_strength);
    gtk_widget_set_size_request(scale, 140, -1);
    g_signal_connect(scale, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        double v = gtk_range_get_value(r);
        self->settings_.blur_strength = v;
        self->canvas_->blur_strength = v;
        self->settings_.save();
    }), this);
    gtk_box_append(GTK_BOX(srow), scale);
    gtk_box_append(GTK_BOX(box), srow);

    gtk_popover_set_child(pop, box);
    return pop;
}

GtkPopover* SnipWindow::build_eraser_popover() {
    GtkPopover* pop = GTK_POPOVER(gtk_popover_new());
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(box, 8); gtk_widget_set_margin_bottom(box, 8);
    gtk_widget_set_margin_start(box, 8); gtk_widget_set_margin_end(box, 8);
    GtkWidget* btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "flat");
    GtkWidget* bi = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(bi), tracked_icon("trash", 16));
    gtk_box_append(GTK_BOX(bi), gtk_label_new("Erase all annotations"));
    gtk_button_set_child(GTK_BUTTON(btn), bi);
    g_signal_connect(btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        self->canvas_->erase_all_ink();
        gtk_popover_popdown(self->eraser_popover_);
    }), this);
    gtk_box_append(GTK_BOX(box), btn);
    gtk_popover_set_child(pop, box);
    return pop;
}

GtkPopover* SnipWindow::build_aid_popover() {
    GtkPopover* pop = GTK_POPOVER(gtk_popover_new());
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 10); gtk_widget_set_margin_bottom(box, 10);
    gtk_widget_set_margin_start(box, 10); gtk_widget_set_margin_end(box, 10);
    ruler_toggle_ = gtk_check_button_new_with_label("Ruler (scroll over it to rotate)");
    protractor_toggle_ = gtk_check_button_new_with_label("Protractor (scroll over it to resize)");
    g_signal_connect(ruler_toggle_, "toggled", G_CALLBACK(+[](GtkCheckButton* b, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (self->aid_guard_) return;
        bool on = gtk_check_button_get_active(b);
        self->canvas_->toggle_ruler(on);
        if (on) { self->aid_guard_ = true; gtk_check_button_set_active(GTK_CHECK_BUTTON(self->protractor_toggle_), FALSE); self->aid_guard_ = false; }
    }), this);
    g_signal_connect(protractor_toggle_, "toggled", G_CALLBACK(+[](GtkCheckButton* b, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (self->aid_guard_) return;
        bool on = gtk_check_button_get_active(b);
        self->canvas_->toggle_protractor(on);
        if (on) { self->aid_guard_ = true; gtk_check_button_set_active(GTK_CHECK_BUTTON(self->ruler_toggle_), FALSE); self->aid_guard_ = false; }
    }), this);
    gtk_box_append(GTK_BOX(box), ruler_toggle_);
    gtk_box_append(GTK_BOX(box), protractor_toggle_);

    // Handy rotation / reset buttons for trackpads or users without a scroll wheel
    GtkWidget* rot_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_top(rot_row, 2);
    auto make_rot = [&](const char* label, double deg, bool reset) {
        GtkWidget* b = gtk_button_new_with_label(label);
        gtk_widget_set_hexpand(b, TRUE);
        if (reset) {
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
                auto* self = static_cast<SnipWindow*>(data);
                if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(self->ruler_toggle_))) {
                    gtk_check_button_set_active(GTK_CHECK_BUTTON(self->ruler_toggle_), TRUE);
                }
                self->canvas_->reset_ruler();
            }), this);
        } else {
            struct RotCtx { SnipWindow* win; double deg; };
            auto* ctx = new RotCtx{this, deg};
            g_object_set_data_full(G_OBJECT(b), "rot-ctx", ctx, [](gpointer p) { delete static_cast<RotCtx*>(p); });
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
                auto* c = static_cast<RotCtx*>(data);
                if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(c->win->ruler_toggle_))) {
                    gtk_check_button_set_active(GTK_CHECK_BUTTON(c->win->ruler_toggle_), TRUE);
                }
                c->win->canvas_->rotate_ruler(c->deg);
            }), ctx);
        }
        gtk_box_append(GTK_BOX(rot_row), b);
    };
    make_rot("−15°", -15.0, false);
    make_rot("0°", 0.0, true);
    make_rot("+15°", 15.0, false);
    gtk_box_append(GTK_BOX(box), rot_row);

    gtk_popover_set_child(pop, box);
    return pop;
}

GtkPopover* SnipWindow::build_zoom_popover() {
    GtkPopover* pop = GTK_POPOVER(gtk_popover_new());
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    zoom_pct_label_ = gtk_label_new("100%");
    gtk_widget_set_halign(zoom_pct_label_, GTK_ALIGN_START);
    gtk_widget_set_hexpand(zoom_pct_label_, TRUE);
    gtk_box_append(GTK_BOX(top), gtk_label_new("Zoom"));
    gtk_box_append(GTK_BOX(top), zoom_pct_label_);
    gtk_box_append(GTK_BOX(box), top);

    zoom_scale_ = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 25, 400, 5);
    gtk_range_set_value(GTK_RANGE(zoom_scale_), 100);
    gtk_widget_set_size_request(zoom_scale_, 180, -1);
    g_signal_connect(zoom_scale_, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (self->zoom_scale_guard_) return;
        self->canvas_->set_zoom(gtk_range_get_value(r) / 100.0);
    }), this);
    gtk_box_append(GTK_BOX(box), zoom_scale_);

    GtkWidget* btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* b100 = gtk_button_new_with_label("100%"); gtk_widget_set_hexpand(b100, TRUE);
    g_signal_connect(b100, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) { static_cast<SnipWindow*>(data)->canvas_->set_zoom(1.0); }), this);
    GtkWidget* bfit = gtk_button_new_with_label("Fit window"); gtk_widget_set_hexpand(bfit, TRUE);
    g_signal_connect(bfit, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) { static_cast<SnipWindow*>(data)->canvas_->set_zoom_fit(); }), this);
    gtk_box_append(GTK_BOX(btns), b100); gtk_box_append(GTK_BOX(btns), bfit);
    gtk_box_append(GTK_BOX(box), btns);
    gtk_popover_set_child(pop, box);
    return pop;
}

void SnipWindow::run_ocr() {
    if (!canvas_->has_image()) return;
    if (!is_tesseract_available()) {
        show_ocr_missing_dialog();
        return;
    }
    auto bytes = canvas_->render_png_bytes();
    std::string text, err;
    if (!run_ocr_on_png_bytes(bytes, settings_.ocr_lang, text, err)) {
        show_toast("OCR failed: " + err);
        return;
    }
    if (text.empty()) {
        show_toast("No text detected in this image.");
        return;
    }
    show_ocr_result_dialog(text);
}

void SnipWindow::show_ocr_missing_dialog() {
    AdwDialog* dlg = adw_alert_dialog_new(
        "OCR unavailable",
        "Tesseract OCR is not installed on this system. Install it to extract text from images."
    );
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dlg), "close", "Close");
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dlg), "close");
    adw_dialog_present(dlg, window_);
}

void SnipWindow::show_ocr_result_dialog(const std::string& text) {
    AdwDialog* dlg = adw_dialog_new();
    adw_dialog_set_title(dlg, "Extracted Text (OCR)");
    adw_dialog_set_content_width(dlg, 560);
    adw_dialog_set_content_height(dlg, 400);

    GtkWidget* tv = adw_toolbar_view_new();
    GtkWidget* hdr = adw_header_bar_new();
    auto [words, lines] = count_words_and_lines(text);
    char sub[64];
    std::snprintf(sub, sizeof(sub), "%d words • %d lines", words, lines);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(hdr), adw_window_title_new("Extracted Text", sub));
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(tv), hdr);

    GtkWidget* sc = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(sc, TRUE);
    GtkWidget* view = gtk_text_view_new();
    gtk_widget_add_css_class(view, "ocr-text-view");
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), text.c_str(), -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), view);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(tv), sc);

    GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(bottom, 10); gtk_widget_set_margin_bottom(bottom, 10);
    gtk_widget_set_margin_start(bottom, 12); gtk_widget_set_margin_end(bottom, 12);
    gtk_widget_set_halign(bottom, GTK_ALIGN_END);

    GtkWidget* copy_btn = gtk_button_new_with_label("Copy all text");
    gtk_widget_add_css_class(copy_btn, "new-snip-btn");
    struct OcrCtx { SnipWindow* win; GtkTextView* tv; AdwDialog* dlg; };
    auto* ctx = new OcrCtx{this, GTK_TEXT_VIEW(view), dlg};
    g_object_set_data_full(G_OBJECT(dlg), "ocr-ctx", ctx, [](gpointer p) { delete static_cast<OcrCtx*>(p); });
    auto on_ocr_copy = +[](GtkButton*, gpointer data) {
        auto* c = static_cast<OcrCtx*>(data);
        GtkTextBuffer* b = gtk_text_view_get_buffer(c->tv);
        GtkTextIter s;
        GtkTextIter e;
        gtk_text_buffer_get_bounds(b, &s, &e);
        char* txt = gtk_text_buffer_get_text(b, &s, &e, FALSE);
        if (txt) {
            bool ok = copy_text_to_clipboard(txt);
            if (!ok) gdk_clipboard_set_text(gtk_widget_get_clipboard(c->win->window_), txt);
            g_free(txt);
            c->win->show_toast("Extracted text copied to clipboard");
        }
        adw_dialog_close(c->dlg);
    };
    g_signal_connect(copy_btn, "clicked", G_CALLBACK(on_ocr_copy), ctx);
    gtk_box_append(GTK_BOX(bottom), copy_btn);
    adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(tv), bottom);

    adw_dialog_set_child(dlg, tv);
    adw_dialog_present(dlg, window_);
}

GtkWidget* SnipWindow::build_settings_page() {
    GtkWidget* tv = adw_toolbar_view_new();
    GtkWidget* header = adw_header_bar_new();
    GtkWidget* back_btn = gtk_button_new();
    gtk_widget_add_css_class(back_btn, "flat");
    gtk_button_set_child(GTK_BUTTON(back_btn), tracked_icon("back", 18));
    gtk_widget_set_tooltip_text(back_btn, "Back");
    g_signal_connect(back_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        gtk_stack_set_visible_child_name(GTK_STACK(static_cast<SnipWindow*>(data)->page_stack_), "main");
    }), this);
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), back_btn);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), adw_window_title_new("Settings", kAppName));
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(tv), header);

    GtkWidget* page = adw_preferences_page_new();
    GtkWidget* grp = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(grp), "Settings");

    GtkWidget* auto_copy = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(auto_copy), "Auto copy to clipboard");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(auto_copy), "Automatically copy snips to the clipboard after capture.");
    adw_switch_row_set_active(ADW_SWITCH_ROW(auto_copy), settings_.auto_copy);
    g_signal_connect(auto_copy, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        self->settings_.auto_copy = adw_switch_row_get_active(ADW_SWITCH_ROW(o));
        self->settings_.save();
    }), this);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(grp), auto_copy);

    GtkWidget* confirm_row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(confirm_row), "Save snips");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(confirm_row), "Ask to save my snip before closing when there are unsaved changes.");
    adw_switch_row_set_active(ADW_SWITCH_ROW(confirm_row), settings_.confirm_unsaved);
    g_signal_connect(confirm_row, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        self->settings_.confirm_unsaved = adw_switch_row_get_active(ADW_SWITCH_ROW(o));
        self->settings_.save();
    }), this);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(grp), confirm_row);

    GtkWidget* multi_row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(multi_row), "Multiple windows");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(multi_row), "Open snips in separate windows instead of reusing the current window.");
    adw_switch_row_set_active(ADW_SWITCH_ROW(multi_row), !settings_.reuse_window);
    g_signal_connect(multi_row, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        self->settings_.reuse_window = !adw_switch_row_get_active(ADW_SWITCH_ROW(o));
        self->settings_.save();
    }), this);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(grp), multi_row);

    GtkWidget* theme_row = adw_combo_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(theme_row), "Appearance");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(theme_row), "Choose light, dark, or system theme.");
    const char* items[] = {"System", "Dark", "Light", nullptr};
    adw_combo_row_set_model(ADW_COMBO_ROW(theme_row), G_LIST_MODEL(gtk_string_list_new(items)));
    guint sel = (settings_.color_scheme == "dark") ? 1 : ((settings_.color_scheme == "light") ? 2 : 0);
    adw_combo_row_set_selected(ADW_COMBO_ROW(theme_row), sel);
    g_signal_connect(theme_row, "notify::selected", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        guint idx = adw_combo_row_get_selected(ADW_COMBO_ROW(o));
        self->settings_.color_scheme = (idx == 1) ? "dark" : ((idx == 2) ? "light" : "system");
        self->settings_.save();
        self->app_->apply_color_scheme();
    }), this);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(grp), theme_row);

    // Save folder picker row
    save_dir_row_ = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(save_dir_row_), "Save folder");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(save_dir_row_), settings_.last_save_dir.c_str());
    GtkWidget* choose_dir_btn = gtk_button_new_with_label("Choose folder…");
    gtk_widget_set_valign(choose_dir_btn, GTK_ALIGN_CENTER);
    g_signal_connect(choose_dir_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        static_cast<SnipWindow*>(data)->choose_save_folder_dialog();
    }), this);
    adw_action_row_add_suffix(ADW_ACTION_ROW(save_dir_row_), choose_dir_btn);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(grp), save_dir_row_);

    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(grp));

    // Snip outline
    GtkWidget* ogrp = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(ogrp), "Snip outline");
    GtkWidget* otog = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(otog), "Snip outline");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(otog), "Add an outline around captured snips.");
    adw_switch_row_set_active(ADW_SWITCH_ROW(otog), settings_.snip_outline);
    g_signal_connect(otog, "notify::active", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        self->settings_.snip_outline = adw_switch_row_get_active(ADW_SWITCH_ROW(o));
        self->settings_.save();
        self->apply_outline();
    }), this);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(ogrp), otog);

    GtkWidget* crow = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(crow), "Outline color");
    GtkWidget* cbtn = gtk_color_dialog_button_new(gtk_color_dialog_new());
    gtk_widget_set_valign(cbtn, GTK_ALIGN_CENTER);
    GdkRGBA init_c = hex_to_gdk_rgba(settings_.outline_color);
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(cbtn), &init_c);
    g_signal_connect(cbtn, "notify::rgba", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        if (const GdkRGBA* rgba = gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(o))) {
            self->settings_.outline_color = gdk_rgba_to_hex(*rgba);
            self->settings_.save(); self->apply_outline();
        }
    }), this);
    adw_action_row_add_suffix(ADW_ACTION_ROW(crow), cbtn);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(ogrp), crow);

    GtkWidget* trow = adw_spin_row_new_with_range(1, 20, 1);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(trow), "Outline thickness (px)");
    adw_spin_row_set_value(ADW_SPIN_ROW(trow), settings_.outline_thickness);
    g_signal_connect(trow, "notify::value", G_CALLBACK(+[](GObject* o, GParamSpec*, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        self->settings_.outline_thickness = static_cast<int>(adw_spin_row_get_value(ADW_SPIN_ROW(o)));
        self->settings_.save(); self->apply_outline();
    }), this);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(ogrp), trow);

    GtkWidget* prow = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(prow), "Outline preview");
    outline_preview_box_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(outline_preview_box_, "outline-preview-box");
    gtk_widget_set_size_request(outline_preview_box_, 140, 48);
    gtk_widget_set_valign(outline_preview_box_, GTK_ALIGN_CENTER);
    add_css(outline_preview_box_, outline_preview_provider_);
    adw_action_row_add_suffix(ADW_ACTION_ROW(prow), outline_preview_box_);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(ogrp), prow);
    update_outline_preview();
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(ogrp));

    // Linux Platform & OCR status
    GtkWidget* sysgrp = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(sysgrp), "System &amp; OCR");
    GtkWidget* back_row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(back_row), "Active capture backend");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(back_row), capture_backend_name().c_str());
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(sysgrp), back_row);

    GtkWidget* ocr_row = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ocr_row), "OCR language (Tesseract code)");
    gtk_editable_set_text(GTK_EDITABLE(ocr_row), settings_.ocr_lang.c_str());
    g_signal_connect(ocr_row, "changed", G_CALLBACK(+[](GtkEditable* e, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        self->settings_.ocr_lang = gtk_editable_get_text(e);
        self->settings_.save();
    }), this);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(sysgrp), ocr_row);

    GtkWidget* ocr_status = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ocr_status), "Tesseract OCR status");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(ocr_status), is_tesseract_available() ? "Installed and ready" : "Not installed");
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(sysgrp), ocr_status);
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(sysgrp));

    // About
    GtkWidget* agrp = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(agrp), "About");
    GtkWidget* arow = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(arow), "Snip &amp; Sketch for Linux (C++)");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(arow), "Version 1.0.0 • Cross-distro Wayland &amp; X11 • GTK4 + Libadwaita + Cairo");
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(agrp), arow);
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(agrp));

    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(tv), page);
    return tv;
}

void SnipWindow::register_actions() {
    auto* map = G_ACTION_MAP(window_);
    attach_simple_action(map, "snip-now", [this]() { start_snip(0); });
    attach_simple_action(map, "snip-delay-3", [this]() { start_snip(3); });
    attach_simple_action(map, "snip-delay-10", [this]() { start_snip(10); });
    attach_simple_action(map, "ocr", [this]() { run_ocr(); });
    attach_simple_action(map, "open-with", [this]() { open_with_external(); });
    attach_simple_action(map, "print-snip", [this]() { print_snip(); });
    attach_simple_action(map, "settings", [this]() { gtk_stack_set_visible_child_name(GTK_STACK(page_stack_), "settings"); });
    attach_simple_action(map, "about", [this]() { show_about_dialog(); });
}

void SnipWindow::select_tool(const std::string& key) {
    if (gtk_widget_get_visible(text_editor_box_) && key != "text") commit_inline_text();
    canvas_->set_tool(key);
    for (const auto& [k, btn] : tool_buttons_) gtk_toggle_button_set_active(btn, k == key);
}

void SnipWindow::sync_toolbar_state() {
    bool has_img = canvas_ && canvas_->has_image();
    for (const auto& [k, btn] : tool_buttons_) gtk_widget_set_sensitive(GTK_WIDGET(btn), has_img);
    gtk_widget_set_sensitive(aid_btn_, has_img);
    gtk_widget_set_sensitive(crop_btn_, has_img);
    gtk_widget_set_sensitive(undo_btn_, has_img && canvas_->can_undo());
    gtk_widget_set_sensitive(redo_btn_, has_img && canvas_->can_redo());
    gtk_widget_set_sensitive(ocr_btn_, has_img);
    gtk_widget_set_sensitive(zoom_btn_, has_img);
    gtk_widget_set_sensitive(save_btn_, has_img);
    gtk_widget_set_sensitive(copy_btn_, has_img);
    gtk_widget_set_sensitive(share_btn_, has_img);
    if (has_img) {
        select_tool(canvas_->active_tool);
        gtk_stack_set_visible_child_name(GTK_STACK(content_stack_), "canvas");
    } else {
        gtk_stack_set_visible_child_name(GTK_STACK(content_stack_), "landing");
    }
    update_status_bar();
}

void SnipWindow::update_status_bar() {
    if (!canvas_ || !canvas_->has_image()) {
        std::string ready = capture_backend_name() + "  —  press Ctrl+N to snip or Ctrl+O to open";
        gtk_label_set_text(GTK_LABEL(status_left_), ready.c_str());
        gtk_label_set_text(GTK_LABEL(status_right_), "");
        return;
    }
    auto [w, h] = canvas_->image_dimensions();
    std::string name = current_file_.empty() ? "Untitled snip" : fs::path(current_file_).filename().string();
    if (canvas_->is_dirty()) name += " •";
    gtk_label_set_text(GTK_LABEL(status_left_), name.c_str());
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d × %d px   •   %d%%", w, h, static_cast<int>(std::llround(canvas_->zoom() * 100.0)));
    gtk_label_set_text(GTK_LABEL(status_right_), buf);
}

void SnipWindow::apply_outline() {
    if (canvas_) canvas_->set_outline(settings_.snip_outline, settings_.outline_color, settings_.outline_thickness);
    if (outline_preview_box_) update_outline_preview();
}

void SnipWindow::update_outline_preview() {
    std::string css = settings_.snip_outline
        ? ".outline-preview-box { border: " + std::to_string(settings_.outline_thickness) + "px solid " + settings_.outline_color + "; background-color: #f3f4f6; }"
        : ".outline-preview-box { border: 1px dashed rgba(128,128,128,0.4); background-color: #f3f4f6; }";
    gtk_css_provider_load_from_string(outline_preview_provider_, css.c_str());
}

void SnipWindow::show_toast(const std::string& msg) {
    AdwToast* t = adw_toast_new(msg.c_str());
    adw_toast_set_timeout(t, 2);
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(toast_overlay_), t);
}

void SnipWindow::start_snip(int delay, const std::string& mode, bool use_slurp) {
    gtk_widget_set_visible(window_, FALSE);
    auto run_capture = [this, mode, use_slurp]() {
        std::string err;
        if (use_slurp) {
            cairo_surface_t* s = capture_with_slurp(err);
            if (!s) { restore_window(); if (!err.empty()) show_toast("Capture failed: " + err); }
            else on_snip_captured(s, "rect");
            return;
        }
        auto mon = get_focused_monitor();
        cairo_surface_t* shot = capture_monitor_surface(mon, err);
        if (!shot) { restore_window(); show_toast("Capture failed: " + err); return; }
        std::string initial = mode.empty() ? settings_.last_snip_mode : mode;
        if (initial == "fullscreen") { on_snip_captured(shot, "fullscreen"); return; }
        auto* ov = new SnipOverlay(
            GTK_APPLICATION(app_->gtk_app()), shot, mon, initial,
            [this](cairo_surface_t* s, const std::string& m) { on_snip_captured(s, m); },
            [this]() { restore_window(); }
        );
        ov->present();
    };
    if (delay > 0) {
        auto* cd = new DelayCountdownWindow(GTK_APPLICATION(app_->gtk_app()), delay, run_capture, [this]() { restore_window(); });
        cd->present();
    } else {
        auto* fn = new std::function<void()>(std::move(run_capture));
        g_timeout_add(200, +[](gpointer data) -> gboolean { auto* f = static_cast<std::function<void()>*>(data); (*f)(); delete f; return G_SOURCE_REMOVE; }, fn);
    }
}

void SnipWindow::on_snip_captured(cairo_surface_t* surf, const std::string& mode) {
    if (mode == "rect" || mode == "freeform" || mode == "window") { settings_.last_snip_mode = mode; settings_.save(); }
    load_surface(surf, "", true);
    present();
    if (settings_.auto_copy && copy_to_clipboard(false)) {
        show_toast("Snip copied to clipboard");
        send_notification("Snip copied to clipboard", "Ready to paste or annotate.");
    }
}

void SnipWindow::restore_window() { present(); }

void SnipWindow::load_surface(cairo_surface_t* surf, const std::string& source_file, bool is_new_snip) {
    current_file_ = source_file;
    cancel_inline_text();
    canvas_->load_surface(surf);
    if (is_new_snip) canvas_->mark_dirty();
    gtk_stack_set_visible_child_name(GTK_STACK(page_stack_), "main");
}

void SnipWindow::open_image_path(const std::string& path) {
    std::string err;
    cairo_surface_t* surf = load_image_surface_from_file(path, err);
    if (!surf) { show_toast("Failed to open the file: " + err); return; }
    load_surface(surf, path, false);
    settings_.add_recent(path);
    refresh_recent_gallery();
    show_toast("Opened " + fs::path(path).filename().string());
}

void SnipWindow::open_file_dialog() {
    GtkFileDialog* dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, "Open File");
    GtkFileFilter* flt = gtk_file_filter_new();
    gtk_file_filter_set_name(flt, "Images");
    for (const char* m : kSupportedMimes) gtk_file_filter_add_mime_type(flt, m);
    GListStore* store = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(store, flt);
    gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(store));
    g_object_unref(flt); g_object_unref(store);
    if (fs::is_directory(settings_.last_save_dir)) {
        GFile* f = g_file_new_for_path(settings_.last_save_dir.c_str());
        gtk_file_dialog_set_initial_folder(dlg, f); g_object_unref(f);
    }
    gtk_file_dialog_open(dlg, GTK_WINDOW(window_), nullptr, [](GObject* src, GAsyncResult* res, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        GError* err = nullptr;
        GFile* f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, &err);
        g_object_unref(src);
        if (err) { g_error_free(err); return; }
        if (f) { char* p = g_file_get_path(f); if (p) { self->open_image_path(p); g_free(p); } g_object_unref(f); }
    }, this);
}

void SnipWindow::save_as_dialog(std::function<void()> after_save) {
    if (!canvas_->has_image()) return;
    if (gtk_widget_get_visible(text_editor_box_)) commit_inline_text();
    GtkFileDialog* dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, "Save as");
    std::string init_name = current_file_.empty() ? timestamp_filename() : fs::path(current_file_).filename().string();
    gtk_file_dialog_set_initial_name(dlg, init_name.c_str());
    if (fs::is_directory(settings_.last_save_dir)) {
        GFile* f = g_file_new_for_path(settings_.last_save_dir.c_str());
        gtk_file_dialog_set_initial_folder(dlg, f); g_object_unref(f);
    }
    GtkFileFilter* flt = gtk_file_filter_new();
    gtk_file_filter_set_name(flt, "PNG, JPEG, BMP, TIFF, WebP");
    for (const char* pat : {"*.png", "*.jpg", "*.jpeg", "*.bmp", "*.tiff", "*.webp"}) gtk_file_filter_add_pattern(flt, pat);
    GListStore* store = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(store, flt);
    gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(store));
    g_object_unref(flt); g_object_unref(store);

    struct SaveCtx { SnipWindow* win; std::function<void()> after; };
    auto* ctx = new SaveCtx{this, std::move(after_save)};
    gtk_file_dialog_save(dlg, GTK_WINDOW(window_), nullptr, [](GObject* src, GAsyncResult* res, gpointer data) {
        auto* c = static_cast<SaveCtx*>(data);
        GError* err = nullptr;
        GFile* f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, &err);
        g_object_unref(src);
        if (err) { g_error_free(err); delete c; return; }
        if (f) {
            char* p = g_file_get_path(f); g_object_unref(f);
            if (p) {
                fs::path path(p); g_free(p);
                if (!path.has_extension()) path += ".png";
                cairo_surface_t* out = c->win->canvas_->render_final_surface();
                std::string serr;
                bool ok = save_surface_to_file(out, path.string(), serr);
                if (out) cairo_surface_destroy(out);
                if (!ok) c->win->show_toast("Couldn't save that image: " + serr);
                else {
                    c->win->current_file_ = path.string();
                    c->win->settings_.last_save_dir = path.parent_path().string();
                    c->win->settings_.add_recent(path.string());
                    c->win->canvas_->mark_clean();
                    c->win->refresh_recent_gallery();
                    c->win->show_toast("Saved to " + path.filename().string());
                    if (c->after) c->after();
                }
            }
        }
        delete c;
    }, ctx);
}

bool SnipWindow::copy_to_clipboard(bool show_toast_flag) {
    if (gtk_widget_get_visible(text_editor_box_)) commit_inline_text();
    auto bytes = canvas_->render_png_bytes();
    if (bytes.empty()) return false;
    bool ok = copy_png_to_clipboard(bytes);
    if (!ok) {
        GBytes* gb = g_bytes_new(bytes.data(), bytes.size());
        GError* err = nullptr;
        GdkTexture* tex = gdk_texture_new_from_bytes(gb, &err);
        g_bytes_unref(gb);
        if (tex) { gdk_clipboard_set_texture(gtk_widget_get_clipboard(window_), tex); g_object_unref(tex); ok = true; }
        if (err) g_error_free(err);
    }
    if (show_toast_flag) show_toast(ok ? "Copied to clipboard" : "Couldn't copy that image.");
    return ok;
}

std::string SnipWindow::write_temp_png() {
    auto bytes = canvas_->render_png_bytes();
    if (bytes.empty()) return "";
    char tmpl[] = "/tmp/snip-XXXXXX.png";
    int fd = mkstemps(tmpl, 4);
    if (fd < 0) return "";
    size_t off = 0;
    while (off < bytes.size()) {
        ssize_t n = write(fd, bytes.data() + off, bytes.size() - off);
        if (n > 0) off += static_cast<size_t>(n);
        else if (n < 0 && errno == EINTR) continue;
        else break;
    }
    close(fd);
    return tmpl;
}

void SnipWindow::open_with_external() {
    if (!canvas_->has_image()) return;
    std::string tmp = write_temp_png();
    if (tmp.empty()) return;
    if (has_command("xdg-open")) {
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                close(devnull);
            }
            execlp("xdg-open", "xdg-open", tmp.c_str(), nullptr);
            _exit(127);
        }
        show_toast("Opened in default image viewer");
    } else show_toast("Saved temporary image to " + tmp);
}

void SnipWindow::print_snip() {
    if (!canvas_->has_image()) return;
    cairo_surface_t* img = canvas_->render_final_surface();
    if (!img) return;
    GtkPrintOperation* op = gtk_print_operation_new();
    gtk_print_operation_set_n_pages(op, 1);
    auto on_draw_page = +[](GtkPrintOperation*, GtkPrintContext* ctx, gint, gpointer data) {
        auto* surf = static_cast<cairo_surface_t*>(data);
        cairo_t* cr = gtk_print_context_get_cairo_context(ctx);
        double pw = gtk_print_context_get_width(ctx);
        double ph = gtk_print_context_get_height(ctx);
        double iw = cairo_image_surface_get_width(surf);
        double ih = cairo_image_surface_get_height(surf);
        double sc = std::min(pw / iw, ph / ih);
        cairo_translate(cr, (pw - iw * sc) / 2.0, (ph - ih * sc) / 2.0);
        cairo_scale(cr, sc, sc);
        cairo_set_source_surface(cr, surf, 0, 0);
        cairo_paint(cr);
    };
    g_signal_connect_data(
        op, "draw-page", G_CALLBACK(on_draw_page),
        img, [](gpointer data, GClosure*) { cairo_surface_destroy(static_cast<cairo_surface_t*>(data)); },
        static_cast<GConnectFlags>(0)
    );
    gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, GTK_WINDOW(window_), nullptr);
    g_object_unref(op);
}

void SnipWindow::choose_save_folder_dialog() {
    GtkFileDialog* dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, "Choose Save Folder");
    if (fs::is_directory(settings_.last_save_dir)) {
        GFile* f = g_file_new_for_path(settings_.last_save_dir.c_str());
        gtk_file_dialog_set_initial_folder(dlg, f);
        g_object_unref(f);
    }
    gtk_file_dialog_select_folder(dlg, GTK_WINDOW(window_), nullptr, [](GObject* src, GAsyncResult* res, gpointer data) {
        auto* self = static_cast<SnipWindow*>(data);
        GError* err = nullptr;
        GFile* f = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(src), res, &err);
        g_object_unref(src);
        if (err) { g_error_free(err); return; }
        if (f) {
            char* p = g_file_get_path(f);
            if (p) {
                self->settings_.last_save_dir = p;
                self->settings_.save();
                if (self->save_dir_row_) {
                    adw_action_row_set_subtitle(ADW_ACTION_ROW(self->save_dir_row_), p);
                }
                self->show_toast("Save folder updated");
                g_free(p);
            }
            g_object_unref(f);
        }
    }, this);
}

void SnipWindow::show_about_dialog() {
    AdwDialog* dlg = adw_dialog_new();
    adw_dialog_set_title(dlg, "About");
    adw_dialog_set_content_width(dlg, 340);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(box, 28);
    gtk_widget_set_margin_bottom(box, 24);
    gtk_widget_set_margin_start(box, 28);
    gtk_widget_set_margin_end(box, 28);

    GtkWidget* icon = gtk_image_new_from_icon_name("snipping-tool");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 72);
    gtk_box_append(GTK_BOX(box), icon);

    GtkWidget* name = gtk_label_new(kAppName);
    gtk_widget_add_css_class(name, "about-title");
    gtk_box_append(GTK_BOX(box), name);

    std::string ver_text = std::string("Version ") + kVersion;
    GtkWidget* ver = gtk_label_new(ver_text.c_str());
    gtk_widget_add_css_class(ver, "about-version");
    gtk_box_append(GTK_BOX(box), ver);

    GtkWidget* desc = gtk_label_new("Screenshot, annotation, blur, text, and OCR tool for Linux (Wayland and X11).");
    gtk_label_set_wrap(GTK_LABEL(desc), TRUE);
    gtk_label_set_justify(GTK_LABEL(desc), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(desc, "landing-subtitle");
    gtk_box_append(GTK_BOX(box), desc);

    GtkWidget* close_btn = gtk_button_new_with_label("Close");
    gtk_widget_add_css_class(close_btn, "new-snip-btn");
    gtk_widget_add_css_class(close_btn, "hero-btn");
    gtk_widget_set_margin_top(close_btn, 12);
    g_signal_connect(close_btn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
        adw_dialog_close(ADW_DIALOG(data));
    }), dlg);
    gtk_box_append(GTK_BOX(box), close_btn);

    adw_dialog_set_child(dlg, box);
    adw_dialog_present(dlg, window_);
}

bool SnipWindow::on_close_request() {
    if (settings_.confirm_unsaved && canvas_->has_image() && canvas_->is_dirty()) {
        AdwDialog* dlg = adw_alert_dialog_new("Save changes before closing?", "All unsaved changes to this snip will be lost.");
        adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dlg), "cancel", "Cancel", "discard", "Discard", "save", "Save as", nullptr);
        adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dlg), "discard", ADW_RESPONSE_DESTRUCTIVE);
        adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dlg), "save", ADW_RESPONSE_SUGGESTED);
        adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dlg), "save");
        adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dlg), "cancel");
        g_signal_connect(dlg, "response", G_CALLBACK(+[](AdwAlertDialog*, const char* resp, gpointer data) {
            auto* self = static_cast<SnipWindow*>(data);
            std::string r = resp ? resp : "";
            if (r == "discard") {
                self->canvas_->mark_clean();
                self->cleanup_popovers();
                gtk_window_close(GTK_WINDOW(self->window_));
            } else if (r == "save") {
                self->save_as_dialog([self]() {
                    self->cleanup_popovers();
                    gtk_window_close(GTK_WINDOW(self->window_));
                });
            }
        }), this);
        adw_dialog_present(dlg, window_);
        return true;
    }
    cleanup_popovers();
    return false;
}

bool SnipWindow::on_key_pressed(guint keyval, GdkModifierType state) {
    // Let inline text box handle typing shortcuts normally
    if (gtk_widget_get_visible(text_editor_box_)) return false;

    bool ctrl = (state & GDK_CONTROL_MASK) != 0;
    bool shift = (state & GDK_SHIFT_MASK) != 0;
    if (ctrl && (keyval == GDK_KEY_n || keyval == GDK_KEY_N)) { start_snip(0); return true; }
    if (ctrl && (keyval == GDK_KEY_o || keyval == GDK_KEY_O)) { open_file_dialog(); return true; }
    if (ctrl && (keyval == GDK_KEY_s || keyval == GDK_KEY_S)) { save_as_dialog(); return true; }
    if (ctrl && (keyval == GDK_KEY_c || keyval == GDK_KEY_C)) { copy_to_clipboard(true); return true; }
    if (ctrl && (keyval == GDK_KEY_p || keyval == GDK_KEY_P)) { print_snip(); return true; }
    if (ctrl && (keyval == GDK_KEY_z || keyval == GDK_KEY_Z)) { if (shift) canvas_->redo(); else canvas_->undo(); return true; }
    if (ctrl && (keyval == GDK_KEY_y || keyval == GDK_KEY_Y)) { canvas_->redo(); return true; }
    if (ctrl && (keyval == GDK_KEY_equal || keyval == GDK_KEY_plus || keyval == GDK_KEY_KP_Add)) { canvas_->zoom_by(1.18); return true; }
    if (ctrl && (keyval == GDK_KEY_minus || keyval == GDK_KEY_KP_Subtract)) { canvas_->zoom_by(1.0 / 1.18); return true; }
    if (ctrl && keyval == GDK_KEY_0) { canvas_->set_zoom_fit(); return true; }
    if (ctrl && keyval == GDK_KEY_1) { canvas_->set_zoom(1.0); return true; }
    if (keyval == GDK_KEY_Escape && std::string(gtk_stack_get_visible_child_name(GTK_STACK(page_stack_))) == "settings") {
        gtk_stack_set_visible_child_name(GTK_STACK(page_stack_), "main"); return true;
    }
    if (!ctrl && canvas_->has_image() && !canvas_->crop_mode()) {
        if (keyval == GDK_KEY_b || keyval == GDK_KEY_B) { select_tool("ballpoint"); return true; }
        if (keyval == GDK_KEY_p || keyval == GDK_KEY_P) { select_tool("pencil"); return true; }
        if (keyval == GDK_KEY_h || keyval == GDK_KEY_H) { select_tool("highlighter"); return true; }
        if (keyval == GDK_KEY_e || keyval == GDK_KEY_E) { select_tool("eraser"); return true; }
        if (keyval == GDK_KEY_t || keyval == GDK_KEY_T) { select_tool("text"); return true; }
        if (keyval == GDK_KEY_u || keyval == GDK_KEY_U) { select_tool("rect"); return true; }
        if (keyval == GDK_KEY_i || keyval == GDK_KEY_I) { select_tool("circle"); return true; }
        if (keyval == GDK_KEY_a || keyval == GDK_KEY_A) { select_tool("arrow"); return true; }
        if (keyval == GDK_KEY_x || keyval == GDK_KEY_X) { select_tool("blur"); return true; }
        if (keyval == GDK_KEY_c || keyval == GDK_KEY_C) { canvas_->enter_crop_mode(); return true; }
    }
    return false;
}

// =========================================================================
// SnipApplication
// =========================================================================

SnipApplication::SnipApplication() {
    settings = Settings::load();
    app_ = adw_application_new(kAppId, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(app_, "startup", G_CALLBACK(+[](GApplication*, gpointer data) {
        static_cast<SnipApplication*>(data)->on_startup();
    }), this);
    g_signal_connect(app_, "activate", G_CALLBACK(+[](GApplication*, gpointer data) {
        static_cast<SnipApplication*>(data)->on_activate();
    }), this);
    g_signal_connect(app_, "command-line", G_CALLBACK(+[](GApplication*, GApplicationCommandLine* cl, gpointer data) -> gint {
        return static_cast<SnipApplication*>(data)->on_command_line(cl);
    }), this);
}

SnipApplication::~SnipApplication() {
    if (app_) { g_object_unref(app_); app_ = nullptr; }
}

int SnipApplication::run(int argc, char** argv) {
    return g_application_run(G_APPLICATION(app_), argc, argv);
}

void SnipApplication::on_startup() {
    GdkDisplay* display = gdk_display_get_default();
    if (display) {
        load_css(display);
        apply_color_scheme();
        GtkIconTheme* theme = gtk_icon_theme_get_for_display(display);
        gtk_icon_theme_add_search_path(theme, get_assets_dir().c_str());
    }
    gtk_window_set_default_icon_name("snipping-tool");
}

void SnipApplication::load_css(GdkDisplay* display) {
    if (css_loaded_) return;
    css_loaded_ = true;
    GtkCssProvider* prov = gtk_css_provider_new();
    gtk_css_provider_load_from_string(prov, kAppCss);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(prov);
}

void SnipApplication::apply_color_scheme() {
    AdwStyleManager* sm = adw_style_manager_get_default();
    if (settings.color_scheme == "dark") adw_style_manager_set_color_scheme(sm, ADW_COLOR_SCHEME_FORCE_DARK);
    else if (settings.color_scheme == "light") adw_style_manager_set_color_scheme(sm, ADW_COLOR_SCHEME_FORCE_LIGHT);
    else adw_style_manager_set_color_scheme(sm, ADW_COLOR_SCHEME_DEFAULT);
}

SnipWindow* SnipApplication::get_or_create_window(bool force_new) {
    if (!force_new && settings.reuse_window && !windows_.empty()) return windows_.front();
    auto* win = new SnipWindow(this);
    windows_.push_back(win);
    return win;
}

void SnipApplication::unregister_window(SnipWindow* win) {
    windows_.erase(std::remove(windows_.begin(), windows_.end(), win), windows_.end());
}

void SnipApplication::on_activate() { get_or_create_window()->present(); }

int SnipApplication::on_command_line(GApplicationCommandLine* cmdline) {
    int argc = 0;
    gchar** argv = g_application_command_line_get_arguments(cmdline, &argc);
    bool start_snip = false, use_slurp = false, new_window = false;
    int delay = 0;
    std::string mode;
    std::vector<std::string> files;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-s" || a == "--snip") start_snip = true;
        else if (a == "--slurp") { start_snip = true; use_slurp = true; }
        else if (a == "--new-window") new_window = true;
        else if (a == "--mode" && i + 1 < argc) { mode = argv[++i]; start_snip = true; }
        else if (a == "--delay" && i + 1 < argc) { delay = std::max(0, std::atoi(argv[++i])); start_snip = true; }
        else if (a == "-h" || a == "--help") {
            g_application_command_line_print(cmdline,
                "Usage: snipping-tool [OPTIONS] [IMAGE...]\n"
                "  --snip, -s               Immediately start capture overlay\n"
                "  --mode MODE              rect | freeform | window | fullscreen\n"
                "  --delay SECONDS          Countdown before capturing (e.g. 3 or 10)\n"
                "  --slurp                  Capture quickly using slurp/maim/scrot\n"
                "  --new-window             Open in a new window\n"
            );
            g_strfreev(argv);
            return 0;
        } else if (!a.empty() && a[0] != '-') {
            files.push_back(a);
        }
    }
    g_strfreev(argv);

    SnipWindow* win = get_or_create_window(new_window);
    if (!files.empty()) { win->open_image_path(files.front()); win->present(); }
    else if (start_snip) { win->start_snip(delay, mode, use_slurp); }
    else { win->present(); }
    return 0;
}

} // namespace snip
