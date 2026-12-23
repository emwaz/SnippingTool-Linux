#include "capture.hpp"
#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace snip {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

std::string getenv_str(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

bool run_capture_stdout(const std::vector<std::string>& args, std::vector<uint8_t>& out, int* exit_code = nullptr) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(pipefd[1]);
    out.clear();
    uint8_t buf[65536];
    for (;;) {
        ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n > 0) out.insert(out.end(), buf, buf + n);
        else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (exit_code) *exit_code = code;
    return code == 0;
}

bool run_pipe_stdin(const std::vector<std::string>& args, const uint8_t* data, size_t size) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        close(pipefd[1]);
        dup2(pipefd[0], STDIN_FILENO);
        close(pipefd[0]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(pipefd[0]);
    size_t sent = 0;
    while (sent < size) {
        ssize_t n = write(pipefd[1], data + sent, size - sent);
        if (n > 0) sent += static_cast<size_t>(n);
        else if (n < 0 && errno == EINTR) continue;
        else break;
    }
    close(pipefd[1]);
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

void spawn_detached(const std::vector<std::string>& args) {
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        setsid();
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
}

struct ReadState {
    const uint8_t* data;
    size_t size;
    size_t pos;
};

cairo_status_t png_read_cb(void* closure, unsigned char* data, unsigned int length) {
    auto* st = static_cast<ReadState*>(closure);
    if (st->pos + length > st->size) return CAIRO_STATUS_READ_ERROR;
    std::memcpy(data, st->data + st->pos, length);
    st->pos += length;
    return CAIRO_STATUS_SUCCESS;
}

cairo_status_t png_write_cb(void* closure, const unsigned char* data, unsigned int length) {
    auto* out = static_cast<std::vector<uint8_t>*>(closure);
    out->insert(out->end(), data, data + length);
    return CAIRO_STATUS_SUCCESS;
}

cairo_surface_t* surface_from_png_bytes(const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) return nullptr;
    ReadState st{bytes.data(), bytes.size(), 0};
    cairo_surface_t* surf = cairo_image_surface_create_from_png_stream(png_read_cb, &st);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return nullptr;
    }
    return surf;
}

cairo_surface_t* copy_to_argb32(cairo_surface_t* src) {
    if (!src) return nullptr;
    int w = cairo_image_surface_get_width(src);
    int h = cairo_image_surface_get_height(src);
    cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t* cr = cairo_create(out);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    return out;
}

std::string make_temp_png_path() {
    char tmpl[] = "/tmp/snip-cap-XXXXXX.png";
    int fd = mkstemps(tmpl, 4);
    if (fd < 0) return "";
    close(fd);
    return tmpl;
}

bool is_hyprland() {
    return !getenv_str("HYPRLAND_INSTANCE_SIGNATURE").empty() && has_command("hyprctl");
}

bool is_sway() {
    return !getenv_str("SWAYSOCK").empty() && has_command("swaymsg");
}

void collect_sway_windows(const json::Value& node, int active_ws_id, const std::optional<MonitorInfo>& mon, std::vector<WindowRect>& out) {
    if (!node.is_object()) return;
    std::string type = node.get_string("type");
    int cur_ws = active_ws_id;
    if (type == "workspace") {
        cur_ws = node.get_int("num", -1);
    }
    bool is_leaf = (type == "con" || type == "floating_con") &&
                   node.find("app_id") != nullptr &&
                   node.get_bool("visible", true);
    if (is_leaf) {
        const auto* rect = node.find("rect");
        if (rect && rect->is_object()) {
            double x = rect->get_double("x");
            double y = rect->get_double("y");
            double w = rect->get_double("width");
            double h = rect->get_double("height");
            if (w > 10 && h > 10) {
                if (mon) {
                    double lx1 = std::max(0.0, x - mon->x);
                    double ly1 = std::max(0.0, y - mon->y);
                    double lx2 = std::min(mon->logical_width(),  (x + w) - mon->x);
                    double ly2 = std::min(mon->logical_height(), (y + h) - mon->y);
                    if (lx2 - lx1 > 10 && ly2 - ly1 > 10) {
                        WindowRect wr;
                        wr.title = node.get_string("name");
                        wr.app_class = node.get_string("app_id");
                        wr.x = lx1; wr.y = ly1; wr.width = lx2 - lx1; wr.height = ly2 - ly1;
                        wr.workspace_id = cur_ws;
                        wr.floating = (type == "floating_con");
                        out.push_back(std::move(wr));
                    }
                } else {
                    WindowRect wr;
                    wr.title = node.get_string("name");
                    wr.app_class = node.get_string("app_id");
                    wr.x = x; wr.y = y; wr.width = w; wr.height = h;
                    wr.workspace_id = cur_ws;
                    wr.floating = (type == "floating_con");
                    out.push_back(std::move(wr));
                }
            }
        }
    }
    for (const char* key : {"nodes", "floating_nodes"}) {
        if (const auto* arr = node.find(key); arr && arr->is_array()) {
            for (const auto& ch : arr->as_array()) collect_sway_windows(ch, cur_ws, mon, out);
        }
    }
}

std::vector<WindowRect> get_x11_windows(const std::optional<MonitorInfo>& monitor) {
    std::vector<WindowRect> wins;
    if (!has_command("wmctrl")) return wins;
    std::vector<uint8_t> raw;
    if (!run_capture_stdout({"wmctrl", "-lG"}, raw)) return wins;
    std::istringstream iss(std::string(raw.begin(), raw.end()));
    std::string line;
    while (std::getline(iss, line)) {
        std::istringstream ls(line);
        std::string id, desk, x_s, y_s, w_s, h_s, host;
        if (!(ls >> id >> desk >> x_s >> y_s >> w_s >> h_s >> host)) continue;
        if (desk == "-1") continue; // sticky/dock
        std::string title;
        std::getline(ls, title);
        if (!title.empty() && title[0] == ' ') title.erase(0, 1);
        double x = std::atof(x_s.c_str()), y = std::atof(y_s.c_str());
        double w = std::atof(w_s.c_str()), h = std::atof(h_s.c_str());
        if (w <= 10 || h <= 10) continue;
        if (monitor) {
            double lx1 = std::max(0.0, x - monitor->x);
            double ly1 = std::max(0.0, y - monitor->y);
            double lx2 = std::min(monitor->logical_width(),  (x + w) - monitor->x);
            double ly2 = std::min(monitor->logical_height(), (y + h) - monitor->y);
            if (lx2 - lx1 <= 10 || ly2 - ly1 <= 10) continue;
            x = lx1; y = ly1; w = lx2 - lx1; h = ly2 - ly1;
        }
        WindowRect wr;
        wr.address = id;
        wr.title = title;
        wr.x = x; wr.y = y; wr.width = w; wr.height = h;
        wr.workspace_id = std::atoi(desk.c_str());
        wins.push_back(std::move(wr));
    }
    return wins;
}

cairo_surface_t* capture_via_temp_file(const std::vector<std::string>& cmd_with_placeholder, const std::string& tmp, std::string& err_out) {
    std::vector<uint8_t> dummy;
    if (!run_capture_stdout(cmd_with_placeholder, dummy)) {
        fs::remove(tmp);
        return nullptr;
    }
    if (!fs::exists(tmp) || fs::file_size(tmp) == 0) {
        fs::remove(tmp);
        return nullptr;
    }
    cairo_surface_t* surf = load_image_surface_from_file(tmp, err_out);
    fs::remove(tmp);
    return surf;
}

cairo_surface_t* capture_via_portal(std::string& err_out) {
    if (!has_command("gdbus")) return nullptr;
    std::vector<uint8_t> raw;
    // Best-effort synchronous call to org.freedesktop.portal.Screenshot (non-interactive)
    std::vector<std::string> cmd = {
        "gdbus", "call", "--session",
        "--dest", "org.freedesktop.portal.Desktop",
        "--object-path", "/org/freedesktop/portal/desktop",
        "--method", "org.freedesktop.portal.Screenshot.Screenshot",
        "", "{'interactive': <false>}"
    };
    if (!run_capture_stdout(cmd, raw)) {
        err_out = "No supported screenshot backend found (install grim, spectacle, gnome-screenshot, maim, or scrot).";
        return nullptr;
    }
    // Portal returns an async Request object path; without a full D-Bus signal listener
    // we report cleanly if no direct backend is installed.
    err_out = "Direct capture backend not installed. Install grim (Wayland wlroots), spectacle (KDE), gnome-screenshot (GNOME), or scrot/maim (X11).";
    return nullptr;
}

} // namespace

bool has_command(const std::string& cmd) {
    gchar* found = g_find_program_in_path(cmd.c_str());
    if (found) { g_free(found); return true; }
    return false;
}

std::string detect_session_type() {
    std::string st = to_lower(getenv_str("XDG_SESSION_TYPE"));
    if (st == "wayland" || st == "x11") return st;
    if (!getenv_str("WAYLAND_DISPLAY").empty()) return "wayland";
    if (!getenv_str("DISPLAY").empty()) return "x11";
    return "unknown";
}

std::string capture_backend_name() {
    std::string session = detect_session_type();
    if (session == "wayland") {
        if (is_hyprland() && has_command("grim")) return "Wayland (Hyprland / grim)";
        if (is_sway() && has_command("grim"))     return "Wayland (Sway / grim)";
        if (has_command("grim"))                  return "Wayland (wlroots / grim)";
        if (has_command("spectacle"))             return "Wayland (KDE / spectacle)";
        if (has_command("gnome-screenshot"))      return "Wayland (GNOME / gnome-screenshot)";
        if (has_command("gdbus"))                 return "Wayland (XDG Portal)";
    } else {
        if (has_command("maim"))                  return "X11 (maim)";
        if (has_command("scrot"))                 return "X11 (scrot)";
        if (has_command("import"))                return "X11 (ImageMagick import)";
    }
    return "Unavailable";
}

bool is_tesseract_available() {
    return has_command("tesseract");
}

RGBA parse_hex_color(const std::string& hex, double alpha) {
    std::string s = hex;
    if (!s.empty() && s[0] == '#') s.erase(0, 1);
    if (s.size() == 3) {
        std::string exp;
        for (char c : s) { exp.push_back(c); exp.push_back(c); }
        s = exp;
    }
    if (s.size() != 6) return {0.91, 0.07, 0.14, alpha};
    char* end = nullptr;
    unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (end != s.c_str() + 6) return {0.91, 0.07, 0.14, alpha};
    return {((v >> 16) & 0xFF) / 255.0, ((v >> 8) & 0xFF) / 255.0, (v & 0xFF) / 255.0, alpha};
}

std::string gdk_rgba_to_hex(const GdkRGBA& rgba) {
    int r = std::clamp(static_cast<int>(std::llround(rgba.red * 255.0)), 0, 255);
    int g = std::clamp(static_cast<int>(std::llround(rgba.green * 255.0)), 0, 255);
    int b = std::clamp(static_cast<int>(std::llround(rgba.blue * 255.0)), 0, 255);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
    return buf;
}

GdkRGBA hex_to_gdk_rgba(const std::string& hex, double alpha) {
    RGBA c = parse_hex_color(hex, alpha);
    return GdkRGBA{static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b), static_cast<float>(c.a)};
}

std::vector<MonitorInfo> get_monitors() {
    std::vector<MonitorInfo> monitors;
    // 1. Hyprland
    if (is_hyprland()) {
        std::vector<uint8_t> raw;
        if (run_capture_stdout({"hyprctl", "monitors", "-j"}, raw)) {
            json::Value root;
            if (json::parse(std::string(raw.begin(), raw.end()), root) && root.is_array()) {
                for (const auto& item : root.as_array()) {
                    if (!item.is_object()) continue;
                    MonitorInfo m;
                    m.name = item.get_string("name");
                    m.x = item.get_int("x"); m.y = item.get_int("y");
                    m.width = item.get_int("width"); m.height = item.get_int("height");
                    m.scale = std::max(0.1, item.get_double("scale", 1.0));
                    m.focused = item.get_bool("focused", false);
                    if (const auto* ws = item.find("activeWorkspace"); ws && ws->is_object()) {
                        m.active_workspace_id = ws->get_int("id", -1);
                    }
                    monitors.push_back(std::move(m));
                }
                if (!monitors.empty()) return monitors;
            }
        }
    }
    // 2. Sway
    if (is_sway()) {
        std::vector<uint8_t> raw;
        if (run_capture_stdout({"swaymsg", "-t", "get_outputs"}, raw)) {
            json::Value root;
            if (json::parse(std::string(raw.begin(), raw.end()), root) && root.is_array()) {
                for (const auto& item : root.as_array()) {
                    if (!item.is_object() || !item.get_bool("active", true)) continue;
                    MonitorInfo m;
                    m.name = item.get_string("name");
                    m.scale = std::max(0.1, item.get_double("scale", 1.0));
                    m.focused = item.get_bool("focused", false);
                    if (const auto* rect = item.find("rect"); rect && rect->is_object()) {
                        m.x = rect->get_int("x"); m.y = rect->get_int("y");
                        m.width = static_cast<int>(std::llround(rect->get_double("width") * m.scale));
                        m.height = static_cast<int>(std::llround(rect->get_double("height") * m.scale));
                    }
                    monitors.push_back(std::move(m));
                }
                if (!monitors.empty()) return monitors;
            }
        }
    }
    // 3. Universal GDK4 monitor fallback (GNOME, KDE, X11, etc.)
    if (GdkDisplay* display = gdk_display_get_default()) {
        GListModel* list = gdk_display_get_monitors(display);
        guint n = g_list_model_get_n_items(list);
        for (guint i = 0; i < n; ++i) {
            auto* gmon = GDK_MONITOR(g_list_model_get_item(list, i));
            if (!gmon) continue;
            GdkRectangle geo{};
            gdk_monitor_get_geometry(gmon, &geo);
            double sc = std::max(0.1, static_cast<double>(gdk_monitor_get_scale(gmon)));
            MonitorInfo m;
            const char* conn = gdk_monitor_get_connector(gmon);
            m.name = conn ? conn : "";
            m.x = geo.x; m.y = geo.y;
            m.scale = sc;
            m.width = static_cast<int>(std::llround(geo.width * sc));
            m.height = static_cast<int>(std::llround(geo.height * sc));
            m.focused = (i == 0);
            monitors.push_back(std::move(m));
            g_object_unref(gmon);
        }
    }
    return monitors;
}

std::optional<MonitorInfo> get_focused_monitor() {
    auto mons = get_monitors();
    for (const auto& m : mons) {
        if (m.focused) return m;
    }
    if (!mons.empty()) return mons.front();
    return std::nullopt;
}

std::vector<WindowRect> get_visible_windows(const std::optional<MonitorInfo>& monitor) {
    // 1. Hyprland
    if (is_hyprland()) {
        std::vector<WindowRect> wins;
        std::vector<uint8_t> raw;
        if (run_capture_stdout({"hyprctl", "clients", "-j"}, raw)) {
            json::Value root;
            if (json::parse(std::string(raw.begin(), raw.end()), root) && root.is_array()) {
                std::vector<int> active_ws;
                if (monitor && monitor->active_workspace_id >= 0) active_ws.push_back(monitor->active_workspace_id);
                else for (const auto& m : get_monitors()) if (m.active_workspace_id >= 0) active_ws.push_back(m.active_workspace_id);

                for (const auto& c : root.as_array()) {
                    if (!c.is_object() || !c.get_bool("mapped", true) || c.get_bool("hidden", false)) continue;
                    int ws_id = -1;
                    if (const auto* ws = c.find("workspace"); ws && ws->is_object()) ws_id = ws->get_int("id", -1);
                    if (!active_ws.empty() && std::find(active_ws.begin(), active_ws.end(), ws_id) == active_ws.end()) continue;
                    const auto* at = c.find("at"); const auto* sz = c.find("size");
                    if (!at || !at->is_array() || at->as_array().size() < 2) continue;
                    if (!sz || !sz->is_array() || sz->as_array().size() < 2) continue;
                    double x = at->as_array()[0].as_double(), y = at->as_array()[1].as_double();
                    double w = sz->as_array()[0].as_double(), h = sz->as_array()[1].as_double();
                    if (w <= 10 || h <= 10) continue;
                    if (monitor) {
                        double lx1 = std::max(0.0, x - monitor->x);
                        double ly1 = std::max(0.0, y - monitor->y);
                        double lx2 = std::min(monitor->logical_width(),  (x + w) - monitor->x);
                        double ly2 = std::min(monitor->logical_height(), (y + h) - monitor->y);
                        if (lx2 - lx1 <= 10 || ly2 - ly1 <= 10) continue;
                        x = lx1; y = ly1; w = lx2 - lx1; h = ly2 - ly1;
                    }
                    wins.push_back({c.get_string("address"), c.get_string("title"), c.get_string("class"),
                                    x, y, w, h, ws_id, c.get_bool("floating", false)});
                }
                std::sort(wins.begin(), wins.end(), [](const WindowRect& a, const WindowRect& b) {
                    if (a.floating != b.floating) return a.floating > b.floating;
                    return (a.width * a.height) < (b.width * b.height);
                });
                return wins;
            }
        }
    }
    // 2. Sway
    if (is_sway()) {
        std::vector<WindowRect> wins;
        std::vector<uint8_t> raw;
        if (run_capture_stdout({"swaymsg", "-t", "get_tree"}, raw)) {
            json::Value root;
            if (json::parse(std::string(raw.begin(), raw.end()), root)) {
                collect_sway_windows(root, -1, monitor, wins);
                return wins;
            }
        }
    }
    // 3. X11 (wmctrl)
    if (detect_session_type() == "x11") {
        return get_x11_windows(monitor);
    }
    return {};
}

cairo_surface_t* capture_monitor_surface(const std::optional<MonitorInfo>& monitor, std::string& err_out) {
    std::string session = detect_session_type();

    // 1. Wayland wlroots (Hyprland, Sway, River, Labwc, Niri, etc.)
    if (session == "wayland" && has_command("grim")) {
        std::vector<std::string> cmd = {"grim"};
        if (monitor && !monitor->name.empty()) {
            cmd.push_back("-o");
            cmd.push_back(monitor->name);
        }
        cmd.push_back("-");
        std::vector<uint8_t> png;
        if (run_capture_stdout(cmd, png)) {
            if (auto* surf = surface_from_png_bytes(png)) return surf;
        }
        // Fallback: grim without -o (if compositor rejects connector name)
        if (monitor && !monitor->name.empty()) {
            png.clear();
            if (run_capture_stdout({"grim", "-"}, png)) {
                if (auto* surf = surface_from_png_bytes(png)) return surf;
            }
        }
    }

    // 2. KDE Spectacle (Wayland or X11)
    if (has_command("spectacle")) {
        std::string tmp = make_temp_png_path();
        if (!tmp.empty()) {
            if (auto* surf = capture_via_temp_file({"spectacle", "-b", "-n", "-f", "-o", tmp}, tmp, err_out)) return surf;
        }
    }

    // 3. GNOME Screenshot (Wayland or X11)
    if (has_command("gnome-screenshot")) {
        std::string tmp = make_temp_png_path();
        if (!tmp.empty()) {
            if (auto* surf = capture_via_temp_file({"gnome-screenshot", "-f", tmp}, tmp, err_out)) return surf;
        }
    }

    // 4. X11 backends: maim / scrot / ImageMagick import
    if (has_command("maim")) {
        std::vector<uint8_t> png;
        if (run_capture_stdout({"maim", "-u"}, png)) {
            if (auto* surf = surface_from_png_bytes(png)) return surf;
        }
    }
    if (has_command("scrot")) {
        std::string tmp = make_temp_png_path();
        if (!tmp.empty()) {
            if (auto* surf = capture_via_temp_file({"scrot", "-o", tmp}, tmp, err_out)) return surf;
        }
    }
    if (has_command("import")) {
        std::vector<uint8_t> png;
        if (run_capture_stdout({"import", "-window", "root", "png:-"}, png)) {
            if (auto* surf = surface_from_png_bytes(png)) return surf;
        }
    }

    // 5. Fallback message / portal probe
    return capture_via_portal(err_out);
}

cairo_surface_t* capture_with_slurp(std::string& err_out) {
    if (has_command("slurp") && has_command("grim")) {
        std::vector<uint8_t> geom_bytes;
        int code = 0;
        if (!run_capture_stdout({"slurp"}, geom_bytes, &code) || code != 0) return nullptr;
        std::string geom(geom_bytes.begin(), geom_bytes.end());
        while (!geom.empty() && (geom.back() == '\n' || geom.back() == '\r' || geom.back() == ' ')) geom.pop_back();
        if (geom.empty()) return nullptr;
        std::vector<uint8_t> png;
        if (!run_capture_stdout({"grim", "-g", geom, "-"}, png)) {
            err_out = "grim failed to capture selected region.";
            return nullptr;
        }
        return surface_from_png_bytes(png);
    }
    if (has_command("maim")) {
        std::vector<uint8_t> png;
        int code = 0;
        if (!run_capture_stdout({"maim", "-s", "-u"}, png, &code) || code != 0) return nullptr;
        return surface_from_png_bytes(png);
    }
    if (has_command("scrot")) {
        std::string tmp = make_temp_png_path();
        if (!tmp.empty()) return capture_via_temp_file({"scrot", "-s", "-o", tmp}, tmp, err_out);
    }
    err_out = "Install slurp+grim (Wayland) or maim/scrot (X11) for region capture.";
    return nullptr;
}

cairo_surface_t* load_image_surface_from_file(const std::string& path, std::string& err_out) {
    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), &err);
    if (!pb) {
        err_out = err ? err->message : "Failed to load image.";
        if (err) g_error_free(err);
        return nullptr;
    }
    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    int rowstride = gdk_pixbuf_get_rowstride(pb);
    int n_channels = gdk_pixbuf_get_n_channels(pb);
    const guchar* pixels = gdk_pixbuf_get_pixels(pb);

    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_surface_flush(surf);
    unsigned char* dst = cairo_image_surface_get_data(surf);
    int dst_stride = cairo_image_surface_get_stride(surf);

    for (int y = 0; y < h; ++y) {
        const guchar* srow = pixels + y * rowstride;
        uint32_t* drow = reinterpret_cast<uint32_t*>(dst + y * dst_stride);
        for (int x = 0; x < w; ++x) {
            uint8_t r = srow[x * n_channels + 0];
            uint8_t g = srow[x * n_channels + 1];
            uint8_t b = srow[x * n_channels + 2];
            uint8_t a = (n_channels >= 4) ? srow[x * n_channels + 3] : 255;
            if (a < 255) {
                r = static_cast<uint8_t>((r * a + 127) / 255);
                g = static_cast<uint8_t>((g * a + 127) / 255);
                b = static_cast<uint8_t>((b * a + 127) / 255);
            }
            drow[x] = (static_cast<uint32_t>(a) << 24)
                    | (static_cast<uint32_t>(r) << 16)
                    | (static_cast<uint32_t>(g) << 8)
                    | static_cast<uint32_t>(b);
        }
    }
    cairo_surface_mark_dirty(surf);
    g_object_unref(pb);
    return surf;
}

cairo_surface_t* crop_rect_surface(
    cairo_surface_t* src, double x1, double y1, double x2, double y2, double sx, double sy
) {
    if (!src) return nullptr;
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    int left   = std::clamp(static_cast<int>(std::llround(std::min(x1, x2) * sx)), 0, sw - 1);
    int top    = std::clamp(static_cast<int>(std::llround(std::min(y1, y2) * sy)), 0, sh - 1);
    int right  = std::clamp(static_cast<int>(std::llround(std::max(x1, x2) * sx)), left + 1, sw);
    int bottom = std::clamp(static_cast<int>(std::llround(std::max(y1, y2) * sy)), top + 1, sh);
    cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, right - left, bottom - top);
    cairo_t* cr = cairo_create(out);
    cairo_set_source_surface(cr, src, -left, -top);
    cairo_paint(cr);
    cairo_destroy(cr);
    return out;
}

cairo_surface_t* crop_freeform_surface(
    cairo_surface_t* src, const std::vector<std::pair<double, double>>& pts, double sx, double sy
) {
    if (!src || pts.size() < 3) return nullptr;
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    double min_x = 1e9, min_y = 1e9, max_x = -1e9, max_y = -1e9;
    for (const auto& [px, py] : pts) {
        min_x = std::min(min_x, px * sx);
        min_y = std::min(min_y, py * sy);
        max_x = std::max(max_x, px * sx);
        max_y = std::max(max_y, py * sy);
    }
    int left   = std::clamp(static_cast<int>(std::floor(min_x)), 0, sw - 1);
    int top    = std::clamp(static_cast<int>(std::floor(min_y)), 0, sh - 1);
    int right  = std::clamp(static_cast<int>(std::llround(max_x)), left + 1, sw);
    int bottom = std::clamp(static_cast<int>(std::llround(max_y)), top + 1, sh);
    if (right - left < 4 || bottom - top < 4) return nullptr;

    cairo_surface_t* out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, right - left, bottom - top);
    cairo_t* cr = cairo_create(out);
    cairo_new_path(cr);
    cairo_move_to(cr, pts[0].first * sx - left, pts[0].second * sy - top);
    for (size_t i = 1; i < pts.size(); ++i) {
        cairo_line_to(cr, pts[i].first * sx - left, pts[i].second * sy - top);
    }
    cairo_close_path(cr);
    cairo_clip(cr);
    cairo_set_source_surface(cr, src, -left, -top);
    cairo_paint(cr);
    cairo_destroy(cr);
    return out;
}

std::vector<uint8_t> surface_to_png_bytes(cairo_surface_t* surf) {
    std::vector<uint8_t> out;
    if (!surf) return out;
    cairo_surface_write_to_png_stream(surf, png_write_cb, &out);
    return out;
}

bool save_surface_to_file(cairo_surface_t* surf, const std::string& path, std::string& err_out) {
    if (!surf) { err_out = "No image to save."; return false; }
    std::string ext = to_lower(fs::path(path).extension().string());
    if (ext.empty() || ext == ".png") {
        cairo_status_t st = cairo_surface_write_to_png(surf, path.c_str());
        if (st != CAIRO_STATUS_SUCCESS) { err_out = cairo_status_to_string(st); return false; }
        return true;
    }
    cairo_surface_t* argb = copy_to_argb32(surf);
    int w = cairo_image_surface_get_width(argb);
    int h = cairo_image_surface_get_height(argb);
    int stride = cairo_image_surface_get_stride(argb);
    const unsigned char* src = cairo_image_surface_get_data(argb);
    bool opaque = (ext == ".jpg" || ext == ".jpeg" || ext == ".bmp");
    int ch = opaque ? 3 : 4;
    GdkPixbuf* pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, !opaque, 8, w, h);
    guchar* dst = gdk_pixbuf_get_pixels(pb);
    int dstride = gdk_pixbuf_get_rowstride(pb);
    for (int y = 0; y < h; ++y) {
        const uint32_t* srow = reinterpret_cast<const uint32_t*>(src + y * stride);
        guchar* drow = dst + y * dstride;
        for (int x = 0; x < w; ++x) {
            uint32_t px = srow[x];
            uint8_t a = (px >> 24) & 0xFF;
            uint8_t r = (px >> 16) & 0xFF;
            uint8_t g = (px >> 8) & 0xFF;
            uint8_t b = px & 0xFF;
            if (a > 0 && a < 255) {
                r = static_cast<uint8_t>(std::min(255, (r * 255 + a / 2) / a));
                g = static_cast<uint8_t>(std::min(255, (g * 255 + a / 2) / a));
                b = static_cast<uint8_t>(std::min(255, (b * 255 + a / 2) / a));
            }
            if (opaque) {
                drow[x * ch + 0] = static_cast<guchar>((r * a + 255 * (255 - a)) / 255);
                drow[x * ch + 1] = static_cast<guchar>((g * a + 255 * (255 - a)) / 255);
                drow[x * ch + 2] = static_cast<guchar>((b * a + 255 * (255 - a)) / 255);
            } else {
                drow[x * ch + 0] = r; drow[x * ch + 1] = g; drow[x * ch + 2] = b; drow[x * ch + 3] = a;
            }
        }
    }
    const char* fmt = "png";
    if (ext == ".jpg" || ext == ".jpeg") fmt = "jpeg";
    else if (ext == ".bmp") fmt = "bmp";
    else if (ext == ".tif" || ext == ".tiff") fmt = "tiff";
    else if (ext == ".webp") fmt = "webp";
    GError* err = nullptr;
    bool ok = gdk_pixbuf_save(pb, path.c_str(), fmt, &err, nullptr);
    if (!ok) { err_out = err ? err->message : "Failed to save image."; if (err) g_error_free(err); }
    g_object_unref(pb);
    cairo_surface_destroy(argb);
    return ok;
}

GdkTexture* surface_to_gdk_texture(cairo_surface_t* surf) {
    if (!surf) return nullptr;
    cairo_surface_t* argb = copy_to_argb32(surf);
    int w = cairo_image_surface_get_width(argb);
    int h = cairo_image_surface_get_height(argb);
    int stride = cairo_image_surface_get_stride(argb);
    const unsigned char* data = cairo_image_surface_get_data(argb);
    GBytes* bytes = g_bytes_new(data, static_cast<gsize>(stride) * h);
    GdkMemoryTextureBuilder* builder = gdk_memory_texture_builder_new();
    gdk_memory_texture_builder_set_bytes(builder, bytes);
    gdk_memory_texture_builder_set_stride(builder, stride);
    gdk_memory_texture_builder_set_width(builder, w);
    gdk_memory_texture_builder_set_height(builder, h);
    gdk_memory_texture_builder_set_format(builder, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED);
    GdkTexture* tex = gdk_memory_texture_builder_build(builder);
    g_object_unref(builder);
    g_bytes_unref(bytes);
    cairo_surface_destroy(argb);
    return tex;
}

bool copy_png_to_clipboard(const std::vector<uint8_t>& png_bytes) {
    if (png_bytes.empty()) return false;
    if (detect_session_type() == "wayland" && has_command("wl-copy")) {
        if (run_pipe_stdin({"wl-copy", "--type", "image/png"}, png_bytes.data(), png_bytes.size())) return true;
    }
    if (has_command("xclip")) {
        if (run_pipe_stdin({"xclip", "-selection", "clipboard", "-t", "image/png"}, png_bytes.data(), png_bytes.size())) return true;
    }
    return false;
}

bool copy_text_to_clipboard(const std::string& text) {
    const auto* ptr = reinterpret_cast<const uint8_t*>(text.data());
    if (detect_session_type() == "wayland" && has_command("wl-copy")) {
        if (run_pipe_stdin({"wl-copy"}, ptr, text.size())) return true;
    }
    if (has_command("xclip")) {
        if (run_pipe_stdin({"xclip", "-selection", "clipboard"}, ptr, text.size())) return true;
    }
    if (has_command("xsel")) {
        if (run_pipe_stdin({"xsel", "-b", "-i"}, ptr, text.size())) return true;
    }
    return false;
}

bool run_ocr_on_png_bytes(const std::vector<uint8_t>& png_bytes, const std::string& lang, std::string& text_out, std::string& err_out) {
    text_out.clear();
    if (!has_command("tesseract")) {
        err_out = "tesseract is not installed.";
        return false;
    }
    if (png_bytes.empty()) {
        err_out = "No image data to scan.";
        return false;
    }
    std::string tmp = make_temp_png_path();
    if (tmp.empty()) {
        err_out = "Failed to create temporary image for OCR.";
        return false;
    }
    int fd = open(tmp.c_str(), O_WRONLY | O_TRUNC);
    if (fd < 0) {
        fs::remove(tmp);
        err_out = "Failed to write temporary image for OCR.";
        return false;
    }
    size_t off = 0;
    while (off < png_bytes.size()) {
        ssize_t n = write(fd, png_bytes.data() + off, png_bytes.size() - off);
        if (n > 0) off += static_cast<size_t>(n);
        else if (n < 0 && errno == EINTR) continue;
        else break;
    }
    close(fd);

    std::vector<uint8_t> raw;
    std::vector<std::string> cmd = {"tesseract", tmp, "stdout", "--oem", "3", "--psm", "3"};
    if (!lang.empty()) {
        cmd.push_back("-l");
        cmd.push_back(lang);
    }
    bool ok = run_capture_stdout(cmd, raw);
    fs::remove(tmp);
    if (!ok) {
        err_out = "Tesseract failed to extract text (check that language data is installed).";
        return false;
    }
    text_out.assign(raw.begin(), raw.end());
    // Trim trailing whitespace/newlines
    while (!text_out.empty() && (text_out.back() == '\n' || text_out.back() == '\r' || text_out.back() == ' ')) {
        text_out.pop_back();
    }
    return true;
}

void send_notification(const std::string& title, const std::string& body) {
    if (!has_command("notify-send")) return;
    std::vector<std::string> args = {"notify-send", "-a", "Snip & Sketch", title};
    if (!body.empty()) args.push_back(body);
    spawn_detached(args);
}

} // namespace snip
