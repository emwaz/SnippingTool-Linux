#include "config.hpp"
#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <sstream>

namespace fs = std::filesystem;

namespace snip {

namespace {

std::string to_lower_str(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string default_screenshots_dir() {
    const char* xdg_pics = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    const char* home_c = std::getenv("HOME");
    fs::path home = home_c ? fs::path(home_c) : fs::path("/");
    fs::path pics = (xdg_pics && *xdg_pics) ? fs::path(xdg_pics) : (home / "Pictures");

    std::error_code ec;
    if (fs::is_directory(pics, ec)) {
        // Case-insensitive match for screenshot / screenshots / Screenshots etc.
        std::string exact_match;
        std::string partial_match;
        for (const auto& entry : fs::directory_iterator(pics, ec)) {
            if (!entry.is_directory(ec)) continue;
            std::string name = to_lower_str(entry.path().filename().string());
            if (name == "screenshots" || name == "screenshot") {
                exact_match = entry.path().string();
                break;
            }
            if (partial_match.empty() && name.find("screenshot") != std::string::npos) {
                partial_match = entry.path().string();
            }
        }
        if (!exact_match.empty()) return exact_match;
        if (!partial_match.empty()) return partial_match;
    }

    // Create Pictures/Screenshots if none found
    fs::path fallback = pics / "Screenshots";
    fs::create_directories(fallback, ec);
    if (fs::is_directory(fallback, ec)) return fallback.string();
    if (fs::is_directory(pics, ec)) return pics.string();
    return home.string();
}

} // namespace

std::string get_config_path() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    fs::path base;
    if (xdg && *xdg) {
        base = fs::path(xdg);
    } else {
        const char* home = std::getenv("HOME");
        base = (home ? fs::path(home) : fs::path("/")) / ".config";
    }
    return (base / "snipping-tool" / "settings.json").string();
}

std::string get_assets_dir() {
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) {
        // Binary sits in cpp/build/snipping-tool-cpp -> ../../assets
        fs::path p1 = exe.parent_path() / ".." / ".." / "assets";
        if (fs::exists(p1)) return fs::weakly_canonical(p1, ec).string();
        fs::path p2 = exe.parent_path() / ".." / "assets";
        if (fs::exists(p2)) return fs::weakly_canonical(p2, ec).string();
        fs::path p3 = exe.parent_path() / "assets";
        if (fs::exists(p3)) return fs::weakly_canonical(p3, ec).string();
        // Installed via CMake GNUInstallDirs -> ../share/snipping-tool/assets
        fs::path p4 = exe.parent_path() / ".." / "share" / "snipping-tool" / "assets";
        if (fs::exists(p4)) return fs::weakly_canonical(p4, ec).string();
    }
    return "assets";
}

Settings Settings::load() {
    Settings s;
    s.last_save_dir = default_screenshots_dir();

    std::ifstream in(get_config_path());
    if (!in) return s;
    std::ostringstream oss;
    oss << in.rdbuf();
    json::Value root;
    if (!json::parse(oss.str(), root) || !root.is_object()) return s;

    s.auto_copy         = root.get_bool("auto_copy", s.auto_copy);
    s.confirm_unsaved   = root.get_bool("confirm_unsaved", s.confirm_unsaved);
    s.reuse_window      = root.get_bool("reuse_window", s.reuse_window);
    s.snip_outline      = root.get_bool("snip_outline", s.snip_outline);
    s.outline_color     = root.get_string("outline_color", s.outline_color);
    s.outline_thickness = std::clamp(root.get_int("outline_thickness", s.outline_thickness), 1, 20);
    s.color_scheme      = root.get_string("color_scheme", s.color_scheme);
    s.last_save_dir     = root.get_string("last_save_dir", s.last_save_dir);
    s.last_snip_mode    = root.get_string("last_snip_mode", s.last_snip_mode);

    s.ballpoint_color   = root.get_string("ballpoint_color", s.ballpoint_color);
    s.ballpoint_size    = root.get_double("ballpoint_size", s.ballpoint_size);
    s.pencil_color      = root.get_string("pencil_color", s.pencil_color);
    s.pencil_size       = root.get_double("pencil_size", s.pencil_size);
    s.highlighter_color = root.get_string("highlighter_color", s.highlighter_color);
    s.highlighter_size  = root.get_double("highlighter_size", s.highlighter_size);
    s.shape_color       = root.get_string("shape_color", s.shape_color);
    s.shape_size        = root.get_double("shape_size", s.shape_size);
    s.shape_fill        = root.get_bool("shape_fill", s.shape_fill);
    s.text_color        = root.get_string("text_color", s.text_color);
    s.text_size         = root.get_double("text_size", s.text_size);
    s.text_bold         = root.get_bool("text_bold", s.text_bold);
    s.blur_mode         = root.get_string("blur_mode", s.blur_mode);
    s.blur_strength     = std::clamp(root.get_double("blur_strength", s.blur_strength), 4.0, 48.0);
    s.ocr_lang          = root.get_string("ocr_lang", s.ocr_lang);
    s.touch_writing     = root.get_bool("touch_writing", s.touch_writing);

    if (const auto* arr = root.find("recent_snips"); arr && arr->is_array()) {
        for (const auto& item : arr->as_array()) {
            if (item.is_string() && s.recent_snips.size() < 12) {
                s.recent_snips.push_back(item.as_string());
            }
        }
    }
    return s;
}

void Settings::save() const {
    fs::path p = get_config_path();
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);

    json::Object obj;
    obj["auto_copy"]         = auto_copy;
    obj["confirm_unsaved"]   = confirm_unsaved;
    obj["reuse_window"]      = reuse_window;
    obj["snip_outline"]      = snip_outline;
    obj["outline_color"]     = outline_color;
    obj["outline_thickness"] = outline_thickness;
    obj["color_scheme"]      = color_scheme;
    obj["last_save_dir"]     = last_save_dir;
    obj["last_snip_mode"]    = last_snip_mode;
    obj["ballpoint_color"]   = ballpoint_color;
    obj["ballpoint_size"]    = ballpoint_size;
    obj["pencil_color"]      = pencil_color;
    obj["pencil_size"]       = pencil_size;
    obj["highlighter_color"] = highlighter_color;
    obj["highlighter_size"]  = highlighter_size;
    obj["shape_color"]       = shape_color;
    obj["shape_size"]        = shape_size;
    obj["shape_fill"]        = shape_fill;
    obj["text_color"]        = text_color;
    obj["text_size"]         = text_size;
    obj["text_bold"]         = text_bold;
    obj["blur_mode"]         = blur_mode;
    obj["blur_strength"]     = blur_strength;
    obj["ocr_lang"]          = ocr_lang;
    obj["touch_writing"]     = touch_writing;

    json::Array rec;
    for (size_t i = 0; i < recent_snips.size() && i < 12; ++i) {
        rec.push_back(recent_snips[i]);
    }
    obj["recent_snips"] = std::move(rec);

    std::ofstream out(p);
    if (out) out << json::dump(json::Value(std::move(obj)));
}

void Settings::add_recent(const std::string& path) {
    std::error_code ec;
    std::string norm = fs::weakly_canonical(path, ec).string();
    if (ec) norm = path;
    recent_snips.erase(std::remove(recent_snips.begin(), recent_snips.end(), norm), recent_snips.end());
    recent_snips.insert(recent_snips.begin(), norm);
    if (recent_snips.size() > 12) recent_snips.resize(12);
    save();
}

} // namespace snip
