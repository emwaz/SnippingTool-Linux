# Snip & Sketch for Linux Inspired By Windows Snipping Tool

A lightweight, native **C++20** Linux screenshot, annotation, blur/redaction, and OCR tool inspired by Windows Snip & Sketch — built with **GTK4, Libadwaita, Cairo, PangoCairo, librsvg, and libpng**.

Defaults to the **Cairo GSK renderer** (~94 MiB RSS / ~59 MiB PSS idle) to avoid heavy GPU/Vulkan driver overhead while still respecting any explicit `GSK_RENDERER` environment override.

![Snip & Sketch for Linux Preview](assets/preview.png)

## Features

- **Cross-distro Linux capture backends** (auto-detected at runtime):
  - **Wayland (Hyprland)**: `grim` + `hyprctl` window hover-select + `wl-copy`
  - **Wayland (Sway)**: `grim` + `swaymsg` window hover-select + `wl-copy`
  - **Wayland (wlroots: River, Labwc, Niri, etc.)**: `grim` + `wl-copy`
  - **KDE Plasma**: `spectacle`
  - **GNOME**: `gnome-screenshot`
  - **X11**: `maim`, `scrot`, or ImageMagick `import` + `wmctrl` window detection + `xclip` / `xsel`
- **Capture Overlay**:
  - Rectangular snip (`R`), Freeform transparent lasso (`F`), Window hover-select (`W`), Fullscreen snip (`S` / `Enter`)
  - 3-second and 10-second delayed capture countdown
- **Annotation & Redaction Tools**:
  - **Ballpoint pen** (`B`), **Pencil** (`P`, textured graphite grain), **Highlighter** (`H`)
  - **Text box** (`T`) — inline editable box with color swatches, font size (`10–96 px`), and bold toggle
  - **Shapes & Arrow**: Rectangle/Square (`U`), Circle/Ellipse (`I`), Arrow (`A`) — hold `Shift` to lock square/circle or snap arrow to 45°; optional translucent fill
  - **Blur / Pixelate** (`X`) — mosaic pixelate or smooth 2-pass box blur with adjustable strength
  - **Ruler & Protractor** — drag to move, scroll over ruler to rotate (or use `−15° / 0° / +15°` buttons in popover), scroll over protractor to resize, edge/arc snap glow, upright degree readout
  - **Eraser** (`E`) — removes any stroke, shape, arrow, blur box, or text box; plus *Erase all annotations*
  - **Image Crop** (`C`) — 8 resize handles and rule-of-thirds grid
  - **Undo / Redo** (`Ctrl+Z` / `Ctrl+Y`) across all edits and crops
- **OCR (optional)**:
  - Uses `tesseract` when installed to extract selectable text and copy it to the clipboard
  - Configurable Tesseract language code in Settings
- **System-Integrated UI & Settings**:
  - Automatically follows your desktop **system accent color** and light/dark appearance
  - Smart default save folder (matches `screenshot`/`screenshots` under Pictures or creates `~/Pictures/Screenshots`), plus a folder picker in Settings
  - Auto-copy to clipboard, unsaved-changes prompt, window reuse toggle, configurable snip outline with live preview, recent snips gallery, drag-and-drop image opening
  - Save as PNG, JPEG, BMP, TIFF, WebP; Print; Open with default viewer

## Dependencies

### Arch / CachyOS
```bash
sudo pacman -S cmake ninja gcc gtk4 libadwaita librsvg cairo gdk-pixbuf2 libpng \
               grim slurp wl-clipboard tesseract tesseract-data-eng
```

### Ubuntu / Debian
```bash
sudo apt install cmake ninja-build g++ pkg-config \
                 libgtk-4-dev libadwaita-1-dev librsvg2-dev libcairo2-dev \
                 libgdk-pixbuf-2.0-dev libpng-dev libpango1.0-dev \
                 grim slurp wl-clipboard tesseract-ocr
```

### Fedora
```bash
sudo dnf install cmake ninja-build gcc-c++ pkgconfig \
                 gtk4-devel libadwaita-devel librsvg2-devel cairo-devel \
                 gdk-pixbuf2-devel libpng-devel pango-devel \
                 grim slurp wl-clipboard tesseract
```

### openSUSE
```bash
sudo zypper install cmake ninja gcc-c++ pkg-config \
                    gtk4-devel libadwaita-devel librsvg-devel cairo-devel \
                    gdk-pixbuf-devel libpng16-devel pango-devel \
                    grim slurp wl-clipboard tesseract-ocr
```

> On X11 sessions, install `maim` or `scrot`, `xclip`, and `wmctrl` instead of `grim`/`slurp`/`wl-clipboard`.

## Build & Install

```bash
cmake -S . -B build -G Ninja
cmake --build build -j"$(nproc)"
```

To install locally into `~/.local` (binary, desktop entry, icon, and assets):

```bash
./install.sh
```

Or pass a custom prefix (e.g., `/usr/local`):

```bash
./install.sh /usr/local
```

## Usage

```bash
snipping-tool                    # Open main window
snipping-tool --snip             # Immediately launch capture overlay
snipping-tool --mode rect        # rect | freeform | window | fullscreen
snipping-tool --delay 3          # Delayed capture (seconds)
snipping-tool --slurp            # Quick capture via slurp/maim/scrot
snipping-tool --new-window       # Open in a separate window
snipping-tool path/to/image.png  # Open an image to annotate
```

### Compositor Keybind Examples

**Hyprland (`hyprland.conf`)**:
```ini
bind = SUPER SHIFT, S, exec, snipping-tool --snip
```

**Hyprland (Lua / Caelestia `hypr-user.lua`)**:
```lua
hl.bind("SUPER + SHIFT + S", hl.dsp.exec_cmd("snipping-tool --snip"))
```

**Sway (`~/.config/sway/config`)**:
```ini
bindsym $mod+Shift+s exec snipping-tool --snip
```

## License

Source code is licensed under the [MIT License](LICENSE). Bundled visual assets in `assets/` are included for local build convenience; replace them with your own icons/illustrations when redistributing.
