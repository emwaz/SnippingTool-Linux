#pragma once

namespace snip {

inline constexpr const char* kAppCss = R"CSS(
/* Primary action buttons using system accent color */
.new-snip-btn {
    background-color: @accent_bg_color;
    color: @accent_fg_color;
    border-radius: 8px;
    padding: 6px 14px;
    font-weight: 600;
    transition: background-color 140ms ease, box-shadow 140ms ease, filter 140ms ease;
    box-shadow: 0 1px 2px rgba(0, 0, 0, 0.16);
}
.new-snip-btn:hover {
    filter: brightness(1.09);
    box-shadow: 0 2px 6px rgba(0, 0, 0, 0.22);
}
.new-snip-btn:active {
    filter: brightness(0.92);
    box-shadow: none;
}

.new-snip-dropdown {
    background-color: @accent_bg_color;
    color: @accent_fg_color;
    border-radius: 8px;
    padding: 6px 7px;
    transition: background-color 140ms ease, filter 140ms ease;
    box-shadow: 0 1px 2px rgba(0, 0, 0, 0.16);
}
.new-snip-dropdown:hover {
    filter: brightness(1.09);
}
.new-snip-dropdown:active {
    filter: brightness(0.92);
}

.new-snip-group .new-snip-btn {
    border-top-right-radius: 0;
    border-bottom-right-radius: 0;
    border-right: 1px solid alpha(@accent_fg_color, 0.22);
}
.new-snip-group .new-snip-dropdown {
    border-top-left-radius: 0;
    border-bottom-left-radius: 0;
}

.hero-btn {
    min-width: 128px;
    padding: 9px 22px;
    border-radius: 999px;
    font-weight: 600;
    font-size: 14px;
}

.toolbar-btn {
    min-width: 28px;
    min-height: 30px;
    border-radius: 7px;
    padding: 3px 4px;
    transition: background-color 120ms ease;
}
.toolbar-btn:hover {
    background-color: alpha(@window_fg_color, 0.08);
}
.toolbar-btn:checked {
    background-color: alpha(@accent_bg_color, 0.22);
    box-shadow: inset 0 -2px 0 @accent_bg_color;
}

.tool-color-bar {
    min-height: 3px;
    min-width: 18px;
    border-radius: 2px;
    margin-top: 2px;
}

.color-swatch {
    min-width: 24px;
    min-height: 24px;
    border-radius: 999px;
    padding: 0;
    border: 2px solid rgba(128, 128, 128, 0.28);
}
.color-swatch:hover { border-color: alpha(@window_fg_color, 0.8); }
.color-swatch-active {
    border: 2px solid @accent_bg_color;
    box-shadow: 0 0 0 2px alpha(@accent_bg_color, 0.35);
}

.landing-illustration-card {
    background-color: #ffffff;
    border-radius: 14px;
    padding: 16px;
    box-shadow: 0 8px 28px rgba(0, 0, 0, 0.18);
}
.landing-title { font-size: 20px; font-weight: 700; }
.landing-subtitle { opacity: 0.78; }
.kbd-badge {
    font-family: monospace;
    font-size: 12px;
    font-weight: 600;
    padding: 3px 8px;
    border-radius: 5px;
    background-color: alpha(@window_fg_color, 0.10);
    border: 1px solid alpha(@window_fg_color, 0.18);
}
.status-bar {
    padding: 4px 12px;
    font-size: 12px;
    opacity: 0.75;
    border-top: 1px solid alpha(@window_fg_color, 0.08);
}
.canvas-backdrop { background-color: alpha(@window_fg_color, 0.04); }

/* Capture Overlay */
.snip-overlay-window { background-color: #000000; }
.snip-mode-bar {
    background-color: rgba(28, 30, 34, 0.90);
    border: 1px solid rgba(255, 255, 255, 0.14);
    border-radius: 12px;
    padding: 6px 8px;
    box-shadow: 0 10px 30px rgba(0, 0, 0, 0.45);
}
.snip-mode-btn {
    min-width: 38px;
    min-height: 36px;
    border-radius: 8px;
    background: transparent;
    color: #f3f4f6;
    border: none;
    padding: 4px 8px;
    transition: background-color 120ms ease;
}
.snip-mode-btn:hover { background-color: rgba(255, 255, 255, 0.12); }
.snip-mode-btn:checked {
    background-color: @accent_bg_color;
    color: @accent_fg_color;
}
.snip-mode-close:hover { background-color: #e81123; }
.snip-mode-sep {
    background-color: rgba(255, 255, 255, 0.18);
    margin: 6px 4px;
}
.snip-hint-pill {
    background-color: rgba(20, 22, 26, 0.86);
    color: #f3f4f6;
    border-radius: 999px;
    padding: 7px 16px;
    font-size: 13px;
    border: 1px solid rgba(255, 255, 255, 0.14);
}
.crop-action-bar {
    background-color: rgba(28, 30, 34, 0.92);
    border: 1px solid rgba(255, 255, 255, 0.14);
    border-radius: 10px;
    padding: 6px 10px;
    box-shadow: 0 6px 20px rgba(0, 0, 0, 0.35);
}
.countdown-window {
    background-color: rgba(24, 26, 30, 0.94);
    color: #f3f4f6;
    border-radius: 10px;
    border: 1px solid rgba(255, 255, 255, 0.15);
}
.countdown-label { font-size: 15px; font-weight: 600; }
.outline-preview-box { border-radius: 4px; min-height: 54px; background-color: #ffffff; }
.recent-thumb-btn { padding: 6px; border-radius: 8px; }

.inline-text-box {
    background-color: rgba(16, 18, 22, 0.80);
    border: 1.5px solid @accent_bg_color;
    border-radius: 8px;
    padding: 8px 10px;
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.42);
}
.inline-text-view {
    background: transparent;
    color: #ffffff;
}
.inline-text-view text { background: transparent; }
.ocr-text-view {
    font-family: monospace;
    font-size: 13px;
    padding: 8px;
}
.about-title {
    font-size: 18px;
    font-weight: 700;
}
.about-version {
    font-size: 13px;
    opacity: 0.7;
}
)CSS";

} // namespace snip
