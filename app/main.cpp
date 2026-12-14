#include "fyre/lvgl/devtools.h"
#include "fyre/lvgl/image_loader.h"
#include "fyre/lvgl/lvgl_reconciler.h"
#include "fyre/lvgl/profile.h"
#include "fyre/showcase/showcase_controller.h"

#include <lvgl.h>

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
#include <SDL.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct CliOptions {
    std::string route = "/counter";
    fyre::lvgl::LvglTargetPreset preset = fyre::lvgl::LvglTargetPreset::DesktopSim;
    int width = 0;
    int height = 0;
    std::string screenshotPath;
    bool showInspector = false;
    bool lightMode = false;
    std::string triggerAction; // optional headless demo trigger: "offline" | "503"
};

void defaultDimensionsForPreset(fyre::lvgl::LvglTargetPreset preset, int& w, int& h) {
    switch (preset) {
    case fyre::lvgl::LvglTargetPreset::Kiosk:      w = 1024; h = 600; break;
    case fyre::lvgl::LvglTargetPreset::Automotive: w = 1280; h = 480; break;
    case fyre::lvgl::LvglTargetPreset::Watch:      w = 360;  h = 360; break;
    case fyre::lvgl::LvglTargetPreset::IotTft:     w = 480;  h = 320; break;
    case fyre::lvgl::LvglTargetPreset::DesktopSim: w = 1280; h = 800; break;
    }
}

bool parseCli(int argc, char** argv, CliOptions& opts) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            std::cout
                << "FyreLvglShowcase — Fyre Native Client for LVGL 9.6.0\n"
                << "Usage: FyreLvglShowcase [options]\n"
                << "  --route /path            Deep-link directly to any of the 16 canonical routes\n"
                << "  --target <preset>        kiosk | automotive | watch | iot-tft | desktop-sim\n"
                << "  --theme dark|light       Initial appearance theme (default: dark)\n"
                << "  --width N --height N     Override display resolution\n"
                << "  --screenshot out.png     Render headless software framebuffer to PNG and exit\n"
                << "  --inspector              Open 3-tab syntax-highlighted Source Inspector on launch\n"
                << "  --trigger offline|503    Trigger lifecycle overlay on launch (for /lifecycle demos)\n";
            return false;
        }
        if (arg == "--route" && i + 1 < argc) {
            opts.route = argv[++i];
        } else if (arg.starts_with("--route=")) {
            opts.route = std::string(arg.substr(8));
        } else if (arg == "--target" && i + 1 < argc) {
            if (auto p = fyre::lvgl::parsePresetName(argv[++i])) {
                opts.preset = *p;
            }
        } else if (arg.starts_with("--target=")) {
            if (auto p = fyre::lvgl::parsePresetName(arg.substr(9))) {
                opts.preset = *p;
            }
        } else if (arg == "--theme" && i + 1 < argc) {
            opts.lightMode = (std::string_view(argv[++i]) == "light");
        } else if (arg.starts_with("--theme=")) {
            opts.lightMode = (arg.substr(8) == "light");
        } else if (arg == "--width" && i + 1 < argc) {
            opts.width = std::max(240, std::atoi(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            opts.height = std::max(240, std::atoi(argv[++i]));
        } else if (arg == "--screenshot" && i + 1 < argc) {
            opts.screenshotPath = argv[++i];
        } else if (arg.starts_with("--screenshot=")) {
            opts.screenshotPath = std::string(arg.substr(13));
        } else if (arg == "--inspector") {
            opts.showInspector = true;
        } else if (arg == "--trigger" && i + 1 < argc) {
            opts.triggerAction = argv[++i];
        } else if (arg.starts_with("--trigger=")) {
            opts.triggerAction = std::string(arg.substr(10));
        }
    }
    int defW = 1280;
    int defH = 800;
    defaultDimensionsForPreset(opts.preset, defW, defH);
    if (opts.width <= 0) opts.width = defW;
    if (opts.height <= 0) opts.height = defH;
    return true;
}

void headlessFlushCb(lv_display_t* disp, const lv_area_t*, uint8_t*) {
    lv_display_flush_ready(disp);
}

struct OwnedMonoFont {
    std::vector<uint8_t> ttfBytes;
    lv_font_t* font = nullptr;

    void loadSystemMonospace(int32_t pixelSize) {
#if LV_USE_TINY_TTF
        static constexpr const char* kCandidates[] = {
            "/System/Library/Fonts/SFNSMono.ttf",
            "/System/Library/Fonts/Supplemental/Courier New.ttf",
            "/System/Library/Fonts/Supplemental/Andale Mono.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        };
        for (const char* path : kCandidates) {
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) continue;
            std::ifstream ifs(path, std::ios::binary);
            if (!ifs.is_open()) continue;
            std::vector<uint8_t> bytes(
                (std::istreambuf_iterator<char>(ifs)),
                std::istreambuf_iterator<char>());
            if (bytes.size() < 64) continue;
            lv_font_t* created = lv_tiny_ttf_create_data(bytes.data(), bytes.size(), pixelSize);
            if (created != nullptr) {
                ttfBytes = std::move(bytes);
                font = created;
                return;
            }
        }
#else
        (void)pixelSize;
#endif
    }

    const lv_font_t* get() const noexcept {
        return font != nullptr ? font : &lv_font_montserrat_14;
    }

    void destroy() {
#if LV_USE_TINY_TTF
        if (font != nullptr && lv_is_initialized()) {
            lv_tiny_ttf_destroy(font);
        }
#endif
        font = nullptr;
        ttfBytes.clear();
    }
};

// Populates an lv_spangroup with crisp full-source syntax highlighting (no silent truncation).
void renderSyntaxHighlightedSource(
    lv_obj_t* spangroup,
    std::string_view src,
    bool isVml,
    bool darkMode,
    const lv_font_t* codeFont) {
    while (lv_spangroup_get_span_count(spangroup) > 0) {
        lv_spangroup_delete_span(spangroup, lv_spangroup_get_child(spangroup, 0));
    }

    const uint32_t colString  = darkMode ? 0x86EFACu : 0x15803Du;
    const uint32_t colTag     = darkMode ? 0x38BDF8u : 0x0369A1u;
    const uint32_t colRule    = darkMode ? 0xC084FCu : 0x7E22CEu;
    const uint32_t colComment = darkMode ? 0x64748Bu : 0x64748Bu;
    const uint32_t colPlain   = darkMode ? 0xE2E8F0u : 0x0F172Au;

    auto addColored = [&](std::string_view tok, uint32_t rgb) {
        if (tok.empty()) return;
        lv_span_t* sp = lv_spangroup_add_span(spangroup);
        std::string tmp(tok);
        lv_span_set_text(sp, tmp.c_str());
        lv_style_t* st = lv_span_get_style(sp);
        lv_style_set_text_color(st, lv_color_hex(rgb));
        lv_style_set_text_font(st, codeFont);
    };

    size_t i = 0;
    while (i < src.size()) {
        if (src[i] == '"' || src[i] == '\'') {
            const char q = src[i];
            const size_t start = i++;
            while (i < src.size() && src[i] != q) {
                if (src[i] == '\\' && i + 1 < src.size()) ++i;
                ++i;
            }
            if (i < src.size()) ++i;
            addColored(src.substr(start, i - start), colString);
        } else if (isVml && src[i] == '<') {
            const size_t start = i++;
            while (i < src.size() && src[i] != '>' && src[i] != ' ' && src[i] != '\n') {
                ++i;
            }
            addColored(src.substr(start, i - start), colTag);
        } else if (!isVml && (src[i] == '@' || (src[i] == '-' && i + 1 < src.size() && src[i + 1] == '-'))) {
            const size_t start = i++;
            while (i < src.size() && (std::isalnum(static_cast<unsigned char>(src[i])) || src[i] == '-')) {
                ++i;
            }
            addColored(src.substr(start, i - start), colRule);
        } else if (!isVml && src[i] == '.') {
            const size_t start = i++;
            while (i < src.size() && (std::isalnum(static_cast<unsigned char>(src[i])) || src[i] == '_' || src[i] == '-')) {
                ++i;
            }
            addColored(src.substr(start, i - start), colTag);
        } else if (!isVml && src[i] == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            const size_t end = src.find("*/", i + 2);
            const size_t stop = (end == std::string_view::npos) ? src.size() : (end + 2);
            addColored(src.substr(i, stop - i), colComment);
            i = stop;
        } else {
            const size_t start = i++;
            while (i < src.size()
                   && src[i] != '"' && src[i] != '\''
                   && (!isVml || src[i] != '<')
                   && (isVml || (src[i] != '@' && src[i] != '.' && src[i] != '-' && src[i] != '/'))) {
                ++i;
            }
            addColored(src.substr(start, i - start), colPlain);
        }
    }
    lv_spangroup_refresh(spangroup);
}

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
struct SdlInputBridge {
    std::atomic<bool> quitRequested{false};
    std::mutex wheelMutex;
    float pendingWheelX = 0.0f;
    float pendingWheelY = 0.0f;
    int lastWheelMouseX = 0;
    int lastWheelMouseY = 0;
    bool hasWheelMousePos = false;
};

int SDLCALL sdlEventFilterCb(void* userData, SDL_Event* event) {
    auto* bridge = static_cast<SdlInputBridge*>(userData);
    if (bridge == nullptr || event == nullptr) return 1;

    if (event->type == SDL_QUIT) {
        bridge->quitRequested.store(true, std::memory_order_release);
        return 0; // Consume so lv_sdl_window.c NEVER calls lv_deinit() inside lv_timer_handler()!
    }
    if (event->type == SDL_WINDOWEVENT && event->window.event == SDL_WINDOWEVENT_CLOSE) {
        bridge->quitRequested.store(true, std::memory_order_release);
        return 0;
    }
    if (event->type == SDL_KEYDOWN) {
        const SDL_Keymod mods = static_cast<SDL_Keymod>(event->key.keysym.mod);
        const bool cmdDown = (mods & KMOD_GUI) != 0;
        if (cmdDown && (event->key.keysym.sym == SDLK_q || event->key.keysym.sym == SDLK_w)) {
            bridge->quitRequested.store(true, std::memory_order_release);
            return 0;
        }
    }
    if (event->type == SDL_MOUSEWHEEL) {
        std::lock_guard<std::mutex> lock(bridge->wheelMutex);
#if SDL_VERSION_ATLEAST(2, 0, 18)
        float dx = event->wheel.preciseX;
        float dy = event->wheel.preciseY;
        if (dx == 0.0f && event->wheel.x != 0) dx = static_cast<float>(event->wheel.x);
        if (dy == 0.0f && event->wheel.y != 0) dy = static_cast<float>(event->wheel.y);
#else
        float dx = static_cast<float>(event->wheel.x);
        float dy = static_cast<float>(event->wheel.y);
#endif
        bridge->pendingWheelX += dx;
        bridge->pendingWheelY += dy;
#if SDL_VERSION_ATLEAST(2, 26, 0)
        bridge->lastWheelMouseX = event->wheel.mouseX;
        bridge->lastWheelMouseY = event->wheel.mouseY;
        bridge->hasWheelMousePos = true;
#endif
        return 0; // Handle smoothly under cursor on main thread!
    }
    return 1;
}

void scrollUnderCursor(lv_display_t* disp, int32_t x, int32_t y, int32_t dx, int32_t dy) {
    if (disp == nullptr || (dx == 0 && dy == 0)) return;
    lv_point_t pt{x, y};
    lv_obj_t* hit = lv_indev_search_obj(lv_display_get_layer_top(disp), &pt);
    if (hit == nullptr) {
        hit = lv_indev_search_obj(lv_display_get_screen_active(disp), &pt);
    }

    lv_obj_t* cur = hit;
    while (cur != nullptr) {
        if (lv_obj_is_scrollable(cur)) {
            const bool canScrollY = (dy != 0) && (
                (dy > 0 && lv_obj_get_scroll_top(cur) > 0)
                || (dy < 0 && lv_obj_get_scroll_bottom(cur) > 0));
            const bool canScrollX = (dx != 0) && (
                (dx > 0 && lv_obj_get_scroll_left(cur) > 0)
                || (dx < 0 && lv_obj_get_scroll_right(cur) > 0));
            if (canScrollY || canScrollX) {
                lv_obj_scroll_by_bounded(cur, canScrollX ? dx : 0, canScrollY ? dy : 0, LV_ANIM_OFF);
                return;
            }
        }
        cur = lv_obj_get_parent(cur);
    }
}
#endif

struct ShellState {
    lv_display_t* display = nullptr;
    fyre::showcase::ShowcaseController* controller = nullptr;
    OwnedMonoFont* monoFont = nullptr;

    lv_obj_t* screen = nullptr;
    lv_obj_t* sidebar = nullptr;
    lv_obj_t* brandLabel = nullptr;
    lv_obj_t* mainCol = nullptr;
    lv_obj_t* topBar = nullptr;
    lv_obj_t* routeDropdown = nullptr;
    lv_obj_t* routeTitleLabel = nullptr;
    lv_obj_t* themeBtn = nullptr;
    lv_obj_t* themeBtnLabel = nullptr;
    lv_obj_t* inspectBtn = nullptr;
    lv_obj_t* inspectBtnLabel = nullptr;
    lv_obj_t* viewport = nullptr;
    lv_obj_t* inspectorPanel = nullptr;
    lv_obj_t* codeScroll = nullptr;
    lv_obj_t* inspectorSpan = nullptr;
    lv_obj_t* copyStatusLabel = nullptr;
    lv_obj_t* closeInspectBtn = nullptr;
    std::array<lv_obj_t*, 3> inspectorTabBtns{nullptr, nullptr, nullptr};
    std::array<lv_obj_t*, 3> inspectorTabLbls{nullptr, nullptr, nullptr};
    std::vector<lv_obj_t*> sidebarButtons;
    std::vector<lv_obj_t*> sidebarLabels;

#ifndef NDEBUG
    lv_obj_t* diagBtn = nullptr;
    lv_obj_t* diagBtnLabel = nullptr;
    std::unique_ptr<fyre::lvgl::FyreDiagnosticsOverlay> diagOverlay;
#endif

    std::shared_ptr<const fyre::lvgl::DecodedImageBuffer> brandLogoPixels;
    lv_image_dsc_t brandLogoDsc{};
    int activeSourceTab = 0; // 0 = VML, 1 = lvgl.vss, 2 = tokens.vss
    bool inspectorVisible = false;
    bool darkMode = true;
    bool suppressingRouteDropdown = false;

    void updateInspectorTabHighlights() {
        for (int t = 0; t < 3; ++t) {
            if (inspectorTabBtns[t] == nullptr) continue;
            const bool active = (t == activeSourceTab);
            const uint32_t bg = active ? 0x2563EBu : (darkMode ? 0x1E293Bu : 0xE2E8F0u);
            const uint32_t fg = active ? 0xFFFFFFu : (darkMode ? 0xE2E8F0u : 0x0F172Au);
            lv_obj_set_style_bg_color(inspectorTabBtns[t], lv_color_hex(bg), LV_PART_MAIN);
            if (inspectorTabLbls[t] != nullptr) {
                lv_obj_set_style_text_color(inspectorTabLbls[t], lv_color_hex(fg), LV_PART_MAIN);
            }
        }
    }

    void refreshInspector() {
        updateInspectorTabHighlights();
        if (inspectorSpan == nullptr || controller == nullptr) return;
        const lv_font_t* font = (monoFont != nullptr) ? monoFont->get() : &lv_font_montserrat_14;
        if (activeSourceTab == 0) {
            renderSyntaxHighlightedSource(inspectorSpan, controller->currentVmlSource(), true, darkMode, font);
        } else if (activeSourceTab == 1) {
            renderSyntaxHighlightedSource(inspectorSpan, controller->lvglVssSource(), false, darkMode, font);
        } else {
            renderSyntaxHighlightedSource(inspectorSpan, controller->tokensVssSource(), false, darkMode, font);
        }
    }

    void syncRouteChrome(const std::string& path) {
        if (routeTitleLabel != nullptr) {
            const std::string hdr = "Fyre LVGL 9  |  " + path;
            lv_label_set_text(routeTitleLabel, hdr.c_str());
        }
        const auto& routes = fyre::showcase::ShowcaseController::allRoutes();
        uint32_t activeIdx = 0;
        for (size_t i = 0; i < sidebarButtons.size() && i < routes.size(); ++i) {
            const bool active = (routes[i].path == path)
                || (routes[i].path == "/navigation" && path.starts_with("/navigation/"));
            if (active) activeIdx = static_cast<uint32_t>(i);
            const uint32_t bg = active ? 0x2563EBu : (darkMode ? 0x161F30u : 0xF1F5F9u);
            const uint32_t fg = active ? 0xFFFFFFu : (darkMode ? 0xE2E8F0u : 0x1E293Bu);
            lv_obj_set_style_bg_color(sidebarButtons[i], lv_color_hex(bg), LV_PART_MAIN);
            if (i < sidebarLabels.size() && sidebarLabels[i] != nullptr) {
                lv_obj_set_style_text_color(sidebarLabels[i], lv_color_hex(fg), LV_PART_MAIN);
            }
        }
        if (routeDropdown != nullptr) {
            suppressingRouteDropdown = true;
            lv_dropdown_set_selected(routeDropdown, activeIdx);
            suppressingRouteDropdown = false;
        }
        if (viewport != nullptr) {
            lv_obj_scroll_to_y(viewport, 0, LV_ANIM_OFF);
        }
        if (inspectorVisible) {
            refreshInspector();
        }
#ifndef NDEBUG
        if (diagOverlay && diagOverlay->isVisible()) {
            diagOverlay->refresh();
        }
#endif
    }

    void applyTheme(bool dark) {
        darkMode = dark;
        if (display != nullptr) {
            lv_theme_t* th = lv_theme_default_init(
                display,
                lv_color_hex(0x2563EB),
                lv_color_hex(0x38BDF8),
                darkMode,
                &lv_font_montserrat_16);
            lv_display_set_theme(display, th);
        }

        const uint32_t bgCanvas     = darkMode ? 0x0B1120u : 0xF1F5F9u;
        const uint32_t bgSidebar    = darkMode ? 0x0F172Au : 0xFFFFFFu;
        const uint32_t bgTopBar     = darkMode ? 0x111827u : 0xFFFFFFu;
        const uint32_t bgInspector  = darkMode ? 0x0D1526u : 0xF8FAFCu;
        const uint32_t bgCode       = darkMode ? 0x090F1Du : 0xFFFFFFu;
        const uint32_t borderCol    = darkMode ? 0x1E293Bu : 0xCBD5E1u;
        const uint32_t btnBg        = darkMode ? 0x1E293Bu : 0xE2E8F0u;
        const uint32_t textPrimary  = darkMode ? 0xF8FAFCu : 0x0F172Au;
        const uint32_t textMuted    = darkMode ? 0x94A3B8u : 0x475569u;

        if (screen != nullptr) lv_obj_set_style_bg_color(screen, lv_color_hex(bgCanvas), LV_PART_MAIN);
        if (mainCol != nullptr) lv_obj_set_style_bg_color(mainCol, lv_color_hex(bgCanvas), LV_PART_MAIN);
        if (viewport != nullptr) lv_obj_set_style_bg_color(viewport, lv_color_hex(bgCanvas), LV_PART_MAIN);
        if (sidebar != nullptr) {
            lv_obj_set_style_bg_color(sidebar, lv_color_hex(bgSidebar), LV_PART_MAIN);
            lv_obj_set_style_border_color(sidebar, lv_color_hex(borderCol), LV_PART_MAIN);
        }
        if (brandLabel != nullptr) lv_obj_set_style_text_color(brandLabel, lv_color_hex(textPrimary), LV_PART_MAIN);
        if (topBar != nullptr) {
            lv_obj_set_style_bg_color(topBar, lv_color_hex(bgTopBar), LV_PART_MAIN);
            lv_obj_set_style_border_color(topBar, lv_color_hex(borderCol), LV_PART_MAIN);
        }
        if (routeTitleLabel != nullptr) lv_obj_set_style_text_color(routeTitleLabel, lv_color_hex(textPrimary), LV_PART_MAIN);
        if (themeBtn != nullptr) lv_obj_set_style_bg_color(themeBtn, lv_color_hex(btnBg), LV_PART_MAIN);
        if (themeBtnLabel != nullptr) {
            lv_label_set_text(themeBtnLabel, darkMode ? "Light" : "Dark");
            lv_obj_set_style_text_color(themeBtnLabel, lv_color_hex(textPrimary), LV_PART_MAIN);
        }
        if (inspectBtn != nullptr) lv_obj_set_style_bg_color(inspectBtn, lv_color_hex(btnBg), LV_PART_MAIN);
        if (inspectBtnLabel != nullptr) lv_obj_set_style_text_color(inspectBtnLabel, lv_color_hex(textPrimary), LV_PART_MAIN);
#ifndef NDEBUG
        if (diagBtn != nullptr) lv_obj_set_style_bg_color(diagBtn, lv_color_hex(btnBg), LV_PART_MAIN);
        if (diagBtnLabel != nullptr) lv_obj_set_style_text_color(diagBtnLabel, lv_color_hex(textPrimary), LV_PART_MAIN);
#endif
        if (inspectorPanel != nullptr) {
            lv_obj_set_style_bg_color(inspectorPanel, lv_color_hex(bgInspector), LV_PART_MAIN);
            lv_obj_set_style_border_color(inspectorPanel, lv_color_hex(borderCol), LV_PART_MAIN);
        }
        if (codeScroll != nullptr) {
            lv_obj_set_style_bg_color(codeScroll, lv_color_hex(bgCode), LV_PART_MAIN);
            lv_obj_set_style_border_color(codeScroll, lv_color_hex(borderCol), LV_PART_MAIN);
        }
        if (copyStatusLabel != nullptr) {
            lv_obj_set_style_text_color(copyStatusLabel, lv_color_hex(textMuted), LV_PART_MAIN);
        }
        if (closeInspectBtn != nullptr) {
            lv_obj_set_style_bg_color(closeInspectBtn, lv_color_hex(btnBg), LV_PART_MAIN);
        }

        if (controller != nullptr) {
            syncRouteChrome(controller->currentRoute());
        }
        if (inspectorVisible) {
            refreshInspector();
        }
    }

    void applyResponsiveLayout(int32_t w, int32_t h) {
        const bool wide = (w >= 760);
        const bool ultraCompact = (w < 460);
        if (sidebar != nullptr) {
            lv_obj_set_hidden(sidebar, !wide);
        }
        if (topBar != nullptr) {
            lv_obj_set_style_pad_hor(topBar, ultraCompact ? 6 : 12, LV_PART_MAIN);
            lv_obj_set_style_pad_column(topBar, ultraCompact ? 4 : 8, LV_PART_MAIN);
        }
        if (routeDropdown != nullptr) {
            lv_obj_set_hidden(routeDropdown, wide);
            lv_obj_set_width(routeDropdown, ultraCompact ? 114 : 150);
            lv_obj_set_style_pad_hor(routeDropdown, ultraCompact ? 6 : 10, LV_PART_MAIN);
        }
        if (themeBtn != nullptr) {
            lv_obj_set_style_pad_hor(themeBtn, ultraCompact ? 7 : 10, LV_PART_MAIN);
        }
        if (inspectBtn != nullptr) {
            lv_obj_set_style_pad_hor(inspectBtn, ultraCompact ? 7 : 10, LV_PART_MAIN);
        }
#ifndef NDEBUG
        if (diagBtn != nullptr) {
            lv_obj_set_style_pad_hor(diagBtn, ultraCompact ? 7 : 10, LV_PART_MAIN);
        }
#endif
        if (routeTitleLabel != nullptr) {
            lv_obj_set_hidden(routeTitleLabel, !wide);
        }
        if (inspectorPanel != nullptr) {
            lv_obj_set_width(inspectorPanel, wide ? 400 : lv_pct(100));
        }
        if (controller != nullptr) {
            auto& eng = controller->engine();
            fyre::bridge::ClientProfile prof = eng.clientProfile();
            prof.setParam("width", std::to_string(w));
            prof.setParam("height", std::to_string(h));
            eng.setClientProfile(std::move(prof));
            if (auto* sess = controller->activeSession()) {
                eng.setViewport(sess->tabId(), fyre::bridge::ViewportMetrics{
                    static_cast<double>(w), static_cast<double>(h), 1.0, 60.0});
                sess->setSafeAreaInsets(fyre::bridge::CSSEnv{0.0, 0.0, 0.0, 0.0, 0.0});
                sess->syncGeometry();
            }
        }
    }

    void selectRoute(const std::string& path) {
        if (controller == nullptr) return;
        controller->navigateTo(path);
        syncRouteChrome(controller->currentRoute());
    }
};

struct RouteButtonCtx {
    ShellState* shell = nullptr;
    std::string path;
};

struct TabButtonCtx {
    ShellState* shell = nullptr;
    int tabIdx = 0;
};

} // namespace

int main(int argc, char** argv) {
    CliOptions opts;
    if (!parseCli(argc, argv, opts)) {
        return EXIT_SUCCESS;
    }

    const bool headless = !opts.screenshotPath.empty();

    lv_init();
    lv_display_t* display = nullptr;
    std::vector<uint8_t> headlessBuf;

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
    SdlInputBridge sdlBridge;
#endif

    if (headless) {
        display = lv_display_create(opts.width, opts.height);
        lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
        headlessBuf.resize(static_cast<size_t>(opts.width) * static_cast<size_t>(opts.height) * 4u, 0u);
        lv_display_set_buffers(
            display,
            headlessBuf.data(),
            nullptr,
            static_cast<uint32_t>(headlessBuf.size()),
            LV_DISPLAY_RENDER_MODE_DIRECT);
        lv_display_set_flush_cb(display, headlessFlushCb);
    } else {
#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
        // Sharp scaling & hardware VSync on macOS Metal / OpenGL SDL2 backend
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        SDL_SetHint(SDL_HINT_RENDER_VSYNC, "1");
        SDL_SetHint(SDL_HINT_VIDEO_HIGHDPI_DISABLED, "0");

        display = lv_sdl_window_create(opts.width, opts.height);
        lv_sdl_window_set_title(display, "Fyre LVGL 9 Showcase");
        lv_sdl_window_set_resizeable(display, true);

        // Pointer mouse handles clicks + CROWN wheel mode; custom SDL event filter handles smooth
        // under-cursor scrolling & clean Cmd+Q / SDL_QUIT shutdown without post-lv_deinit() UB!
        (void)lv_sdl_mouse_create();
        lv_indev_t* kb = lv_sdl_keyboard_create();
        lv_group_t* defGroup = lv_group_create();
        lv_group_set_default(defGroup);
        lv_indev_set_group(kb, defGroup);

        SDL_SetEventFilter(sdlEventFilterCb, &sdlBridge);
#else
        display = lv_display_create(opts.width, opts.height);
        lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
        headlessBuf.resize(static_cast<size_t>(opts.width) * static_cast<size_t>(opts.height) * 4u, 0u);
        lv_display_set_buffers(
            display,
            headlessBuf.data(),
            nullptr,
            static_cast<uint32_t>(headlessBuf.size()),
            LV_DISPLAY_RENDER_MODE_DIRECT);
        lv_display_set_flush_cb(display, headlessFlushCb);
#endif
    }

    OwnedMonoFont monoFont;
    monoFont.loadSystemMonospace(13);

    lv_obj_t* screen = lv_display_get_screen_active(display);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_layout(screen, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(screen, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(screen, false);

    auto controller = std::make_unique<fyre::showcase::ShowcaseController>(opts.preset);
    if (!controller->start(opts.route)) {
        std::cerr << "Failed to start ShowcaseController\n";
        monoFont.destroy();
        return EXIT_FAILURE;
    }

    ShellState shell;
    shell.display = display;
    shell.controller = controller.get();
    shell.monoFont = &monoFont;
    shell.screen = screen;
    shell.inspectorVisible = opts.showInspector;
    shell.darkMode = !opts.lightMode;

    // 1. Adaptive Sidebar (dynamically shown when width >= 760, hidden on narrow viewports)
    std::vector<std::unique_ptr<RouteButtonCtx>> routeBtnCtxs;
    shell.sidebar = lv_obj_create(screen);
    lv_obj_set_size(shell.sidebar, 218, lv_pct(100));
    lv_obj_set_layout(shell.sidebar, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(shell.sidebar, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(shell.sidebar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell.sidebar, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(shell.sidebar, LV_BORDER_SIDE_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_radius(shell.sidebar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shell.sidebar, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(shell.sidebar, 5, LV_PART_MAIN);
    lv_obj_set_scrollable(shell.sidebar, true);

    // Brand Header with Faceted Glass Planes Fyre Mark (fyre-mark-128.png)
    lv_obj_t* brandRow = lv_obj_create(shell.sidebar);
    lv_obj_set_size(brandRow, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_layout(brandRow, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(brandRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(brandRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_opa(brandRow, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(brandRow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(brandRow, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_column(brandRow, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(brandRow, false);

    std::filesystem::path assetDir;
    {
        std::error_code ec;
        if (argc > 0 && argv[0] != nullptr) {
            const std::filesystem::path exeAssets = std::filesystem::weakly_canonical(argv[0], ec).parent_path() / "assets";
            if (!ec && std::filesystem::exists(exeAssets / "fyre-mark-128.png", ec)) {
                assetDir = exeAssets;
            }
        }
#ifdef FYRE_LVGL_ASSETS_DIR
        if (assetDir.empty() && std::filesystem::exists(std::filesystem::path(FYRE_LVGL_ASSETS_DIR) / "fyre-mark-128.png", ec)) {
            assetDir = FYRE_LVGL_ASSETS_DIR;
        }
#endif
        if (assetDir.empty() && std::filesystem::exists("app/assets/fyre-mark-128.png", ec)) {
            assetDir = "app/assets";
        }
    }
    if (!assetDir.empty()) {
        fyre::lvgl::FyreImageLoader logoLoader(fyre::lvgl::FyreImageLoader::kDefaultMaxDimension, 36);
        logoLoader.setAssetBaseDir(assetDir.string());
        shell.brandLogoPixels = logoLoader.loadBundledAsset("fyre-mark-128.png");
        if (shell.brandLogoPixels && shell.brandLogoPixels->width > 0) {
            shell.brandLogoDsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            shell.brandLogoDsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
            shell.brandLogoDsc.header.w = shell.brandLogoPixels->width;
            shell.brandLogoDsc.header.h = shell.brandLogoPixels->height;
            shell.brandLogoDsc.header.stride = shell.brandLogoPixels->width * 4u;
            shell.brandLogoDsc.data_size = static_cast<uint32_t>(shell.brandLogoPixels->argb8888.size());
            shell.brandLogoDsc.data = shell.brandLogoPixels->argb8888.data();

            lv_obj_t* logoImg = lv_image_create(brandRow);
            lv_image_set_src(logoImg, &shell.brandLogoDsc);

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
            if (!headless) {
                fyre::lvgl::FyreImageLoader iconLoader(fyre::lvgl::FyreImageLoader::kDefaultMaxDimension, 128);
                iconLoader.setAssetBaseDir(assetDir.string());
                if (auto iconBuf = iconLoader.loadBundledAsset("fyre-mark-128.png"); iconBuf && !iconBuf->argb8888.empty()) {
                    std::vector<uint8_t> mutableIcon = iconBuf->argb8888;
                    lv_sdl_window_set_icon(
                        display,
                        mutableIcon.data(),
                        static_cast<int32_t>(iconBuf->width),
                        static_cast<int32_t>(iconBuf->height));
                }
            }
#endif
        }
    }

    shell.brandLabel = lv_label_create(brandRow);
    lv_label_set_text(shell.brandLabel, "Fyre LVGL");
    lv_obj_set_style_text_font(shell.brandLabel, &lv_font_montserrat_18, LV_PART_MAIN);

    const auto& routes = fyre::showcase::ShowcaseController::allRoutes();
    std::string dropdownOptions;
    for (const auto& r : routes) {
        if (!dropdownOptions.empty()) dropdownOptions.push_back('\n');
        dropdownOptions += r.shortLabel;

        lv_obj_t* btn = lv_button_create(shell.sidebar);
        lv_obj_set_width(btn, lv_pct(100));
        lv_obj_set_style_radius(btn, 6, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(btn, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(btn, 7, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);

        lv_obj_t* lbl = lv_label_create(btn);
        lv_label_set_text(lbl, r.shortLabel.c_str());
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, LV_PART_MAIN);

        auto ctx = std::make_unique<RouteButtonCtx>(RouteButtonCtx{&shell, r.path});
        lv_obj_add_event_cb(
            btn,
            [](lv_event_t* e) {
                auto* c = static_cast<RouteButtonCtx*>(lv_event_get_user_data(e));
                if (c != nullptr && c->shell != nullptr) {
                    c->shell->selectRoute(c->path);
                }
            },
            LV_EVENT_CLICKED,
            ctx.get());
        routeBtnCtxs.push_back(std::move(ctx));
        shell.sidebarButtons.push_back(btn);
        shell.sidebarLabels.push_back(lbl);
    }

    // 2. Main Content Column (Top Chrome Bar + Live VML/VSS Viewport)
    shell.mainCol = lv_obj_create(screen);
    lv_obj_set_flex_grow(shell.mainCol, 1);
    lv_obj_set_height(shell.mainCol, lv_pct(100));
    lv_obj_set_layout(shell.mainCol, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(shell.mainCol, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(shell.mainCol, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell.mainCol, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(shell.mainCol, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shell.mainCol, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(shell.mainCol, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(shell.mainCol, false);

    // Top Chrome Bar
    shell.topBar = lv_obj_create(shell.mainCol);
    lv_obj_set_size(shell.topBar, lv_pct(100), 50);
    lv_obj_set_layout(shell.topBar, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(shell.topBar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(shell.topBar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_opa(shell.topBar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell.topBar, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(shell.topBar, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_radius(shell.topBar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(shell.topBar, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(shell.topBar, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(shell.topBar, false);

    // Compact route switcher for narrow viewports (watch / iot-tft / narrow window)
    shell.routeDropdown = lv_dropdown_create(shell.topBar);
    lv_dropdown_set_options(shell.routeDropdown, dropdownOptions.c_str());
    lv_obj_set_width(shell.routeDropdown, 150);
    lv_obj_add_event_cb(
        shell.routeDropdown,
        [](lv_event_t* e) {
            auto* sh = static_cast<ShellState*>(lv_event_get_user_data(e));
            if (sh == nullptr || sh->suppressingRouteDropdown) return;
            const uint32_t idx = lv_dropdown_get_selected(lv_event_get_target_obj(e));
            const auto& all = fyre::showcase::ShowcaseController::allRoutes();
            if (idx < all.size()) {
                sh->selectRoute(all[idx].path);
            }
        },
        LV_EVENT_VALUE_CHANGED,
        &shell);

    shell.routeTitleLabel = lv_label_create(shell.topBar);
    lv_obj_set_style_text_font(shell.routeTitleLabel, &lv_font_montserrat_16, LV_PART_MAIN);

    lv_obj_t* topActions = lv_obj_create(shell.topBar);
    lv_obj_set_size(topActions, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_layout(topActions, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(topActions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topActions, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_opa(topActions, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(topActions, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(topActions, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(topActions, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(topActions, false);

    // Theme toggle button (Light / Dark)
    shell.themeBtn = lv_button_create(topActions);
    lv_obj_set_style_radius(shell.themeBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(shell.themeBtn, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(shell.themeBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shell.themeBtn, 0, LV_PART_MAIN);
    shell.themeBtnLabel = lv_label_create(shell.themeBtn);
    lv_obj_set_style_text_font(shell.themeBtnLabel, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_add_event_cb(
        shell.themeBtn,
        [](lv_event_t* e) {
            auto* sh = static_cast<ShellState*>(lv_event_get_user_data(e));
            if (sh != nullptr && sh->controller != nullptr) {
                sh->controller->toggleColorScheme();
            }
        },
        LV_EVENT_CLICKED,
        &shell);

#ifndef NDEBUG
    shell.diagOverlay = std::make_unique<fyre::lvgl::FyreDiagnosticsOverlay>(
        controller->engine().diagnostics(), lv_layer_top());
    shell.diagBtn = lv_button_create(topActions);
    lv_obj_set_style_radius(shell.diagBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(shell.diagBtn, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(shell.diagBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shell.diagBtn, 0, LV_PART_MAIN);
    shell.diagBtnLabel = lv_label_create(shell.diagBtn);
    lv_label_set_text(shell.diagBtnLabel, "Diag");
    lv_obj_set_style_text_font(shell.diagBtnLabel, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_add_event_cb(
        shell.diagBtn,
        [](lv_event_t* e) {
            auto* sh = static_cast<ShellState*>(lv_event_get_user_data(e));
            if (sh != nullptr && sh->diagOverlay) {
                sh->diagOverlay->setVisible(!sh->diagOverlay->isVisible());
            }
        },
        LV_EVENT_CLICKED,
        &shell);
#endif

    shell.inspectBtn = lv_button_create(topActions);
    lv_obj_set_style_radius(shell.inspectBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(shell.inspectBtn, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(shell.inspectBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shell.inspectBtn, 0, LV_PART_MAIN);
    shell.inspectBtnLabel = lv_label_create(shell.inspectBtn);
    lv_label_set_text(shell.inspectBtnLabel, "Source");
    lv_obj_set_style_text_font(shell.inspectBtnLabel, &lv_font_montserrat_14, LV_PART_MAIN);

    // Live VML/VSS Viewport Container
    shell.viewport = lv_obj_create(shell.mainCol);
    lv_obj_set_width(shell.viewport, lv_pct(100));
    lv_obj_set_flex_grow(shell.viewport, 1);
    lv_obj_set_layout(shell.viewport, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(shell.viewport, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(shell.viewport, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell.viewport, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(shell.viewport, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shell.viewport, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(shell.viewport, true);

    // 3. Live 3-Tab Syntax-Highlighted Source Inspector + Copy + Close (`VML` | `lvgl.vss` | `tokens.vss`)
    shell.inspectorPanel = lv_obj_create(screen);
    lv_obj_set_size(shell.inspectorPanel, opts.width >= 760 ? 400 : lv_pct(100), lv_pct(100));
    lv_obj_set_layout(shell.inspectorPanel, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(shell.inspectorPanel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_opa(shell.inspectorPanel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell.inspectorPanel, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(shell.inspectorPanel, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
    lv_obj_set_style_radius(shell.inspectorPanel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shell.inspectorPanel, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(shell.inspectorPanel, 8, LV_PART_MAIN);
    // Disable nested scrolling on inspectorPanel so ONLY codeScroll scrolls cleanly!
    lv_obj_set_scrollable(shell.inspectorPanel, false);
    lv_obj_set_hidden(shell.inspectorPanel, !shell.inspectorVisible);

    lv_obj_t* tabRow = lv_obj_create(shell.inspectorPanel);
    lv_obj_set_size(tabRow, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_layout(tabRow, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(tabRow, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(tabRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_opa(tabRow, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(tabRow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(tabRow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(tabRow, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_row(tabRow, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(tabRow, false);

    const char* tabLabels[3] = {"VML", "lvgl.vss", "tokens.vss"};
    TabButtonCtx tabCtxs[3] = {{&shell, 0}, {&shell, 1}, {&shell, 2}};
    for (int t = 0; t < 3; ++t) {
        lv_obj_t* tb = lv_button_create(tabRow);
        lv_obj_set_style_radius(tb, 6, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(tb, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(tb, 5, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(tb, 0, LV_PART_MAIN);
        lv_obj_t* tl = lv_label_create(tb);
        lv_label_set_text(tl, tabLabels[t]);
        lv_obj_set_style_text_font(tl, &lv_font_montserrat_12, LV_PART_MAIN);
        lv_obj_add_event_cb(
            tb,
            [](lv_event_t* e) {
                auto* tc = static_cast<TabButtonCtx*>(lv_event_get_user_data(e));
                if (tc != nullptr && tc->shell != nullptr) {
                    tc->shell->activeSourceTab = tc->tabIdx;
                    tc->shell->refreshInspector();
                }
            },
            LV_EVENT_CLICKED,
            &tabCtxs[t]);
        shell.inspectorTabBtns[t] = tb;
        shell.inspectorTabLbls[t] = tl;
    }

    lv_obj_t* copyBtn = lv_button_create(tabRow);
    lv_obj_set_style_bg_color(copyBtn, lv_color_hex(0x0F766E), LV_PART_MAIN);
    lv_obj_set_style_radius(copyBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(copyBtn, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(copyBtn, 5, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(copyBtn, 0, LV_PART_MAIN);
    lv_obj_t* copyLbl = lv_label_create(copyBtn);
    lv_label_set_text(copyLbl, "Copy");
    lv_obj_set_style_text_font(copyLbl, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(copyLbl, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_add_event_cb(
        copyBtn,
        [](lv_event_t* e) {
            auto* sh = static_cast<ShellState*>(lv_event_get_user_data(e));
            if (sh != nullptr && sh->controller != nullptr) {
                const bool ok = sh->controller->copySourceTabToClipboard(sh->activeSourceTab);
                if (sh->copyStatusLabel != nullptr) {
                    lv_label_set_text(sh->copyStatusLabel, ok ? "Copied via fyre.clipboard" : "Copy failed");
                }
            }
        },
        LV_EVENT_CLICKED,
        &shell);

    // Close button so narrow --target watch / iot-tft viewports can cleanly close the inspector!
    shell.closeInspectBtn = lv_button_create(tabRow);
    lv_obj_set_style_radius(shell.closeInspectBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(shell.closeInspectBtn, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(shell.closeInspectBtn, 5, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shell.closeInspectBtn, 0, LV_PART_MAIN);
    lv_obj_t* closeLbl = lv_label_create(shell.closeInspectBtn);
    lv_label_set_text(closeLbl, "Close");
    lv_obj_set_style_text_font(closeLbl, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_add_event_cb(
        shell.closeInspectBtn,
        [](lv_event_t* e) {
            auto* sh = static_cast<ShellState*>(lv_event_get_user_data(e));
            if (sh == nullptr) return;
            sh->inspectorVisible = false;
            lv_obj_set_hidden(sh->inspectorPanel, true);
        },
        LV_EVENT_CLICKED,
        &shell);

    shell.copyStatusLabel = lv_label_create(shell.inspectorPanel);
    lv_label_set_text(shell.copyStatusLabel, "Live VML / VSS Source");
    lv_obj_set_style_text_font(shell.copyStatusLabel, &lv_font_montserrat_12, LV_PART_MAIN);

    shell.codeScroll = lv_obj_create(shell.inspectorPanel);
    lv_obj_set_width(shell.codeScroll, lv_pct(100));
    lv_obj_set_flex_grow(shell.codeScroll, 1);
    lv_obj_set_style_border_width(shell.codeScroll, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(shell.codeScroll, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shell.codeScroll, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(shell.codeScroll, true);

    shell.inspectorSpan = lv_spangroup_create(shell.codeScroll);
    lv_obj_set_width(shell.inspectorSpan, lv_pct(100));

    lv_obj_add_event_cb(
        shell.inspectBtn,
        [](lv_event_t* e) {
            auto* sh = static_cast<ShellState*>(lv_event_get_user_data(e));
            if (sh == nullptr) return;
            sh->inspectorVisible = !sh->inspectorVisible;
            lv_obj_set_hidden(sh->inspectorPanel, !sh->inspectorVisible);
            if (sh->inspectorVisible) {
                sh->refreshInspector();
            }
        },
        LV_EVENT_CLICKED,
        &shell);

    // Wire live controller -> shell sync for navigation (<Link>/<NavigationLink>/back) & theme toggles!
    controller->setOnRouteChanged([&shell](const std::string& path) {
        shell.syncRouteChrome(path);
    });
    controller->setOnThemeChanged([&shell](bool dark) {
        shell.applyTheme(dark);
    });

    // Wire live window resize -> engine.setViewport + setClientProfile + responsive layout re-sync!
    lv_display_add_event_cb(
        display,
        [](lv_event_t* e) {
            auto* sh = static_cast<ShellState*>(lv_event_get_user_data(e));
            lv_display_t* disp = static_cast<lv_display_t*>(lv_event_get_target(e));
            if (sh == nullptr || disp == nullptr) return;
            sh->applyResponsiveLayout(
                lv_display_get_horizontal_resolution(disp),
                lv_display_get_vertical_resolution(disp));
        },
        LV_EVENT_RESOLUTION_CHANGED,
        &shell);

    // Apply initial theme BEFORE mounting so LVGL widgets inherit the right Dark/Light palette immediately!
    shell.applyTheme(!opts.lightMode);
    if (opts.lightMode) {
        controller->setDarkMode(false);
    }

    // Mount Fyre LVGL reconciler into live viewport and sync responsive layout + geometry!
    controller->mount(shell.viewport, lv_group_get_default());
    shell.applyResponsiveLayout(opts.width, opts.height);
    shell.syncRouteChrome(controller->currentRoute());

    if (opts.triggerAction == "offline" && controller->activeSession() != nullptr) {
        controller->mockHost().simulateConnectionState(
            controller->activeSession()->tabId(),
            fyre::bridge::ConnectionState::disconnected("Simulated link loss"));
    } else if (opts.triggerAction == "503" && controller->activeSession() != nullptr) {
        controller->activeSession()->navigate("https://fyre.local/offline-503");
    }

    if (headless) {
        lv_tick_inc(16);
        lv_timer_handler();
        const bool ok = fyre::lvgl::LvglReconciler::captureDisplayToPng(display, opts.screenshotPath);
        if (!ok) {
            std::cerr << "Failed to capture headless LVGL PNG to " << opts.screenshotPath << "\n";
        } else {
            std::cout << "Captured headless LVGL 9 screenshot (" << opts.width << "x" << opts.height
                      << ", route=" << opts.route << ", theme=" << (opts.lightMode ? "light" : "dark")
                      << ") -> " << opts.screenshotPath << "\n";
        }
#ifndef NDEBUG
        shell.diagOverlay.reset();
#endif
        controller.reset();
        monoFont.destroy();
        lv_display_delete(display);
        lv_deinit();
        return ok ? EXIT_SUCCESS : EXIT_FAILURE;
    }

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
    while (!sdlBridge.quitRequested.load(std::memory_order_acquire)) {
        // Drain mouse wheel / macOS trackpad deltas smoothly under live cursor on the LVGL main thread!
        float wx = 0.0f;
        float wy = 0.0f;
        int mx = 0;
        int my = 0;
        bool hasPos = false;
        {
            std::lock_guard<std::mutex> lock(sdlBridge.wheelMutex);
            wx = sdlBridge.pendingWheelX;
            wy = sdlBridge.pendingWheelY;
            sdlBridge.pendingWheelX = 0.0f;
            sdlBridge.pendingWheelY = 0.0f;
            mx = sdlBridge.lastWheelMouseX;
            my = sdlBridge.lastWheelMouseY;
            hasPos = sdlBridge.hasWheelMousePos;
        }
        if (wx != 0.0f || wy != 0.0f) {
            if (!hasPos) {
                SDL_GetMouseState(&mx, &my);
            }
            const float zoom = std::max(0.1f, lv_sdl_window_get_zoom(display));
            const int32_t lx = static_cast<int32_t>(std::lround(static_cast<float>(mx) / zoom));
            const int32_t ly = static_cast<int32_t>(std::lround(static_cast<float>(my) / zoom));
            const int32_t scrollDx = static_cast<int32_t>(std::lround(-wx * 36.0f));
            const int32_t scrollDy = static_cast<int32_t>(std::lround(wy * 36.0f));
            scrollUnderCursor(display, lx, ly, scrollDx, scrollDy);
        }

        if (auto* sess = controller->activeSession()) {
            (void)sess->pollAsyncMedia();
        }

        const uint32_t waitMs = std::clamp<uint32_t>(lv_timer_handler(), 1u, 16u);
        if (sdlBridge.quitRequested.load(std::memory_order_acquire)) {
            break;
        }
        SDL_Delay(waitMs);
    }

    // Clean teardown BEFORE lv_deinit() — NEVER call any lv_* API after lv_deinit()!
    SDL_SetEventFilter(nullptr, nullptr);
#ifndef NDEBUG
    shell.diagOverlay.reset();
#endif
    controller.reset();
    monoFont.destroy();
    lv_display_delete(display);
    lv_sdl_quit();
    lv_deinit();
#else
#ifndef NDEBUG
    shell.diagOverlay.reset();
#endif
    controller.reset();
    monoFont.destroy();
    lv_display_delete(display);
    lv_deinit();
#endif

    return EXIT_SUCCESS;
}
