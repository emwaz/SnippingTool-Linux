#pragma once

#include "canvas.hpp"
#include "config.hpp"

#include <adwaita.h>
#include <gtk/gtk.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace snip {

class SnipApplication;

struct TrackedIcon {
    GtkImage* img = nullptr;
    std::string name;
    int size = 18;
};

class SnipWindow {
public:
    explicit SnipWindow(SnipApplication* app);
    ~SnipWindow();

    GtkWidget* widget() const { return window_; }
    void present();
    void start_snip(int delay = 0, const std::string& mode = "", bool use_slurp = false);
    void open_image_path(const std::string& path);
    void load_surface(cairo_surface_t* surf, const std::string& source_file, bool is_new_snip);

private:
    SnipApplication* app_ = nullptr;
    Settings& settings_;
    GtkWidget* window_ = nullptr;
    GtkWidget* toast_overlay_ = nullptr;
    GtkWidget* page_stack_ = nullptr;
    GtkWidget* content_stack_ = nullptr;
    GtkWidget* status_left_ = nullptr;
    GtkWidget* status_right_ = nullptr;
    GtkWidget* recent_box_ = nullptr;
    GtkWidget* crop_bar_ = nullptr;
    GtkWidget* canvas_overlay_ = nullptr;

    // Inline text editor overlay
    GtkWidget* text_editor_box_ = nullptr;
    GtkWidget* text_editor_view_ = nullptr;
    GtkCssProvider* text_editor_css_ = nullptr;
    double pending_text_ix_ = 0.0;
    double pending_text_iy_ = 0.0;

    GtkWidget* aid_btn_ = nullptr;
    GtkWidget* crop_btn_ = nullptr;
    GtkWidget* undo_btn_ = nullptr;
    GtkWidget* redo_btn_ = nullptr;
    GtkWidget* ocr_btn_ = nullptr;
    GtkWidget* zoom_btn_ = nullptr;
    GtkWidget* save_btn_ = nullptr;
    GtkWidget* copy_btn_ = nullptr;
    GtkWidget* share_btn_ = nullptr;

    GtkWidget* zoom_pct_label_ = nullptr;
    GtkWidget* zoom_scale_ = nullptr;
    bool zoom_scale_guard_ = false;
    GtkWidget* ruler_toggle_ = nullptr;
    GtkWidget* protractor_toggle_ = nullptr;
    bool aid_guard_ = false;

    GtkWidget* outline_preview_box_ = nullptr;
    GtkCssProvider* outline_preview_provider_ = nullptr;
    GtkWidget* save_dir_row_ = nullptr;
    bool popovers_cleaned_ = false;

    std::map<std::string, GtkToggleButton*> tool_buttons_;
    std::map<std::string, GtkWidget*> tool_color_bars_;
    std::map<std::string, GtkCssProvider*> tool_bar_providers_;
    std::map<std::string, GtkPopover*> tool_popovers_;
    GtkPopover* eraser_popover_ = nullptr;
    GtkPopover* shape_popover_ = nullptr;
    GtkPopover* blur_popover_ = nullptr;
    GtkPopover* text_popover_ = nullptr;
    std::vector<TrackedIcon> theme_icons_;

    std::unique_ptr<SnipCanvas> canvas_;
    std::string current_file_;
    gulong dark_handler_id_ = 0;

    GtkWidget* tracked_icon(const std::string& name, int size = 18, const std::string& color = "");
    void on_dark_changed();
    GtkWidget* build_main_page();
    GtkWidget* build_landing_view();
    GtkWidget* build_canvas_view();
    GtkWidget* build_settings_page();
    void register_actions();
    void refresh_recent_gallery();

    GtkPopover* build_ink_popover(
        const std::string& key, const std::string& title,
        const std::vector<std::string>& colors, int min_sz, int max_sz,
        const std::string& cur_color, double cur_size
    );
    GtkPopover* build_shape_popover();
    GtkPopover* build_blur_popover();
    GtkPopover* build_text_popover();
    GtkPopover* build_eraser_popover();
    GtkPopover* build_aid_popover();
    GtkPopover* build_zoom_popover();

    void open_inline_text_editor(double ix, double iy, double wx, double wy);
    void commit_inline_text();
    void cancel_inline_text();

    void run_ocr();
    void show_ocr_result_dialog(const std::string& text);
    void show_ocr_missing_dialog();

    void set_bar_color(const std::string& key, GtkWidget* bar, const std::string& hex);
    void select_tool(const std::string& key);
    void sync_toolbar_state();
    void update_status_bar();
    void apply_outline();
    void update_outline_preview();
    void show_toast(const std::string& msg);

    void on_snip_captured(cairo_surface_t* surf, const std::string& mode);
    void restore_window();
    void open_file_dialog();
    void save_as_dialog(std::function<void()> after_save = nullptr);
    bool copy_to_clipboard(bool show_toast_flag);
    std::string write_temp_png();
    void open_with_external();
    void print_snip();
    void show_about_dialog();
    void choose_save_folder_dialog();
    void cleanup_popovers();
    bool on_close_request();
    bool on_key_pressed(guint keyval, GdkModifierType state);
};

class SnipApplication {
public:
    SnipApplication();
    ~SnipApplication();

    int run(int argc, char** argv);
    AdwApplication* gtk_app() const { return app_; }
    Settings settings;

    void apply_color_scheme();
    SnipWindow* get_or_create_window(bool force_new = false);
    void unregister_window(SnipWindow* win);

private:
    AdwApplication* app_ = nullptr;
    bool css_loaded_ = false;
    std::vector<SnipWindow*> windows_;

    void on_startup();
    void on_activate();
    int on_command_line(GApplicationCommandLine* cmdline);
    void load_css(GdkDisplay* display);
};

} // namespace snip
