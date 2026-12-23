#pragma once

#include <gtk/gtk.h>
#include <string>

namespace snip {

GdkTexture* render_svg_icon(const std::string& name, const std::string& color = "#f3f4f6", int size = 20);
GtkWidget* make_icon_widget(const std::string& name, int size = 18, const std::string& color = "");
void update_icon_theme_color(GtkImage* img, const std::string& name, int size = 18, const std::string& color = "");

} // namespace snip
