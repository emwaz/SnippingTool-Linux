#include "app.hpp"

#include <cstdlib>
#include <cstring>
#include <glib.h>

namespace {

void gdk_log_filter(const gchar* domain, GLogLevelFlags level, const gchar* msg, gpointer) {
    // Filter two harmless upstream GTK4 Wayland wp_presentation warnings triggered
    // by compositors discarding in-flight frames during rapid redraws/transitions.
    if (msg && (std::strstr(msg, "gdk_frame_timings_presented() called on discarded frame") ||
                std::strstr(msg, "Duplicate call to gdk_frame_timings_presented()"))) {
        return;
    }
    g_log_default_handler(domain, level, msg, nullptr);
}

} // namespace

int main(int argc, char** argv) {
    // Default to the lightweight Cairo GSK renderer: halves RAM usage (~94 MiB vs ~180 MiB RSS)
    // while still respecting an explicit GSK_RENDERER env override.
    setenv("GSK_RENDERER", "cairo", 0);

    g_log_set_handler("Gdk", static_cast<GLogLevelFlags>(G_LOG_LEVEL_WARNING), gdk_log_filter, nullptr);

    snip::SnipApplication app;
    return app.run(argc, argv);
}
