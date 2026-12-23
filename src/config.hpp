#pragma once

#include <string>
#include <vector>

namespace snip {

inline constexpr const char* kAppName = "Snip & Sketch";
inline constexpr const char* kAppId   = "io.github.snippingtool.Linux";
inline constexpr const char* kVersion = "1.0.0";

std::string get_config_path();
std::string get_assets_dir();

struct Settings {
    bool auto_copy = true;
    bool confirm_unsaved = true;
    bool reuse_window = true;
    bool snip_outline = false;
    std::string outline_color = "#e81123";
    int outline_thickness = 2;
    std::string color_scheme = "system"; // system | dark | light
    std::string last_save_dir;
    std::string last_snip_mode = "rect"; // rect | freeform | window | fullscreen
    std::vector<std::string> recent_snips;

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

    std::string ocr_lang = "eng";
    bool touch_writing = true;

    static Settings load();
    void save() const;
    void add_recent(const std::string& path);
};

} // namespace snip
