#include "fyre/bridge/profile.h"
#include "fyre/lvgl/image_loader.h"
#include "fyre/lvgl/lvgl_reconciler.h"
#include "fyre/showcase/showcase_controller.h"

#include <lvgl.h>

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
#include <SDL.h>
#endif

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct CliOptions {
    std::string route = "/counter";
    fyre::bridge::LvglTargetPreset preset = fyre::bridge::LvglTargetPreset::DesktopSim;
    int width = 0;
    int height = 0;
    std::string screenshotPath;
    bool showInspector = false;
};

void defaultDimensionsForPreset(fyre::bridge::LvglTargetPreset preset, int& w, int& h) {
    switch (preset) {
    case fyre::bridge::LvglTargetPreset::Kiosk:      w = 1024; h = 600; break;
    case fyre::bridge::LvglTargetPreset::Automotive: w = 1280; h = 480; break;
    case fyre::bridge::LvglTargetPreset::Watch:      w = 360;  h = 360; break;
    case fyre::bridge::LvglTargetPreset::IotTft:     w = 480;  h = 320; break;
    case fyre::bridge::LvglTargetPreset::DesktopSim: w = 1280; h = 800; break;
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
                << "  --width N --height N     Override display resolution\n"
                << "  --screenshot out.png     Render headless software framebuffer to PNG and exit\n"
                << "  --inspector              Open 3-tab syntax-highlighted Source Inspector on launch\n";
            return false;
        }
        if (arg == "--route" && i + 1 < argc) {
            opts.route = argv[++i];
        } else if (arg.starts_with("--route=")) {
            opts.route = std::string(arg.substr(8));
        } else if (arg == "--target" && i + 1 < argc) {
            if (auto p = fyre::bridge::parsePresetName(argv[++i])) {
                opts.preset = *p;
            }
        } else if (arg.starts_with("--target=")) {
            if (auto p = fyre::bridge::parsePresetName(arg.substr(9))) {
                opts.preset = *p;
            }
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

// Populates an lv_spangroup with crisp token-level syntax highlighting for VML or VSS source.
void renderSyntaxHighlightedSource(lv_obj_t* spangroup, std::string_view src, bool isVml) {
    lv_obj_clean(spangroup);
    // Clear existing spans cleanly by recreating or iterating
    while (lv_spangroup_get_span_count(spangroup) > 0) {
        lv_spangroup_delete_span(spangroup, lv_spangroup_get_child(spangroup, 0));
    }

    auto addColored = [&](std::string_view tok, uint32_t rgb) {
        if (tok.empty()) return;
        lv_span_t* sp = lv_spangroup_add_span(spangroup);
        std::string tmp(tok);
        lv_span_set_text(sp, tmp.c_str());
        lv_style_t* st = lv_span_get_style(sp);
        lv_style_set_text_color(st, lv_color_hex(rgb));
        lv_style_set_text_font(st, &lv_font_montserrat_12);
    };

    // Cap display to first 2,400 chars so LVGL software draw stays silky at 60 FPS
    const std::string_view clipped = src.substr(0, std::min<size_t>(src.size(), 2400u));
    size_t i = 0;
    while (i < clipped.size()) {
        if (clipped[i] == '"' || clipped[i] == '\'') {
            const char q = clipped[i];
            const size_t start = i++;
            while (i < clipped.size() && clipped[i] != q) {
                if (clipped[i] == '\\' && i + 1 < clipped.size()) ++i;
                ++i;
            }
            if (i < clipped.size()) ++i;
            addColored(clipped.substr(start, i - start), 0x86EFAC); // green strings
        } else if (isVml && clipped[i] == '<') {
            const size_t start = i++;
            while (i < clipped.size() && clipped[i] != '>' && clipped[i] != ' ' && clipped[i] != '\n') {
                ++i;
            }
            addColored(clipped.substr(start, i - start), 0x38BDF8); // cyan tags
        } else if (!isVml && (clipped[i] == '@' || (clipped[i] == '-' && i + 1 < clipped.size() && clipped[i + 1] == '-'))) {
            const size_t start = i++;
            while (i < clipped.size() && (std::isalnum(static_cast<unsigned char>(clipped[i])) || clipped[i] == '-')) {
                ++i;
            }
            addColored(clipped.substr(start, i - start), 0xC084FC); // purple @rules & --tokens
        } else if (!isVml && clipped[i] == '.') {
            const size_t start = i++;
            while (i < clipped.size() && (std::isalnum(static_cast<unsigned char>(clipped[i])) || clipped[i] == '_' || clipped[i] == '-')) {
                ++i;
            }
            addColored(clipped.substr(start, i - start), 0x38BDF8); // cyan modifiers
        } else if (!isVml && clipped[i] == '/' && i + 1 < clipped.size() && clipped[i + 1] == '*') {
            const size_t end = clipped.find("*/", i + 2);
            const size_t stop = (end == std::string_view::npos) ? clipped.size() : (end + 2);
            addColored(clipped.substr(i, stop - i), 0x64748B); // muted comments
            i = stop;
        } else {
            const size_t start = i++;
            while (i < clipped.size()
                   && clipped[i] != '"' && clipped[i] != '\''
                   && (!isVml || clipped[i] != '<')
                   && (isVml || (clipped[i] != '@' && clipped[i] != '.' && clipped[i] != '-' && clipped[i] != '/'))) {
                ++i;
            }
            addColored(clipped.substr(start, i - start), 0xE2E8F0);
        }
    }
    lv_spangroup_refresh(spangroup);
}

struct ShellState {
    fyre::showcase::ShowcaseController* controller = nullptr;
    lv_obj_t* viewport = nullptr;
    lv_obj_t* inspectorPanel = nullptr;
    lv_obj_t* inspectorSpan = nullptr;
    lv_obj_t* copyStatusLabel = nullptr;
    lv_obj_t* routeTitleLabel = nullptr;
    std::vector<lv_obj_t*> sidebarButtons;
    std::shared_ptr<const fyre::lvgl::DecodedImageBuffer> brandLogoPixels;
    lv_image_dsc_t brandLogoDsc{};
    int activeSourceTab = 0; // 0 = VML, 1 = lvgl.vss, 2 = tokens.vss
    bool inspectorVisible = false;

    void refreshInspector() {
        if (inspectorSpan == nullptr || controller == nullptr) return;
        if (activeSourceTab == 0) {
            renderSyntaxHighlightedSource(inspectorSpan, controller->currentVmlSource(), true);
        } else if (activeSourceTab == 1) {
            renderSyntaxHighlightedSource(inspectorSpan, controller->lvglVssSource(), false);
        } else {
            renderSyntaxHighlightedSource(inspectorSpan, controller->tokensVssSource(), false);
        }
    }

    void selectRoute(const std::string& path) {
        if (controller == nullptr) return;
        controller->navigateTo(path);
        if (routeTitleLabel != nullptr) {
            const std::string hdr = "Fyre LVGL 9  |  " + path;
            lv_label_set_text(routeTitleLabel, hdr.c_str());
        }
        const auto& routes = fyre::showcase::ShowcaseController::allRoutes();
        for (size_t i = 0; i < sidebarButtons.size() && i < routes.size(); ++i) {
            const bool active = (routes[i].path == path);
            lv_obj_set_style_bg_color(
                sidebarButtons[i],
                lv_color_hex(active ? 0x1D4ED8 : 0x161F30),
                LV_PART_MAIN);
        }
        if (inspectorVisible) {
            refreshInspector();
        }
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
        display = lv_sdl_window_create(opts.width, opts.height);
        lv_sdl_window_set_title(display, "Fyre LVGL 9 Showcase");
        (void)lv_sdl_mouse_create();
        (void)lv_sdl_mousewheel_create();
        lv_indev_t* kb = lv_sdl_keyboard_create();
        lv_group_t* defGroup = lv_group_create();
        lv_group_set_default(defGroup);
        lv_indev_set_group(kb, defGroup);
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

    lv_obj_t* screen = lv_display_get_screen_active(display);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x0B1120), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_layout(screen, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(screen, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(screen, false);

    fyre::showcase::ShowcaseController controller(opts.preset);
    if (!controller.start(opts.route)) {
        std::cerr << "Failed to start ShowcaseController\n";
        return EXIT_FAILURE;
    }

    ShellState shell;
    shell.controller = &controller;
    shell.inspectorVisible = opts.showInspector;

    const bool wideViewport = (opts.width >= 760);

    // 1. Adaptive Sidebar (shown on wide viewports: Desktop Sim, Kiosk, Automotive)
    std::vector<std::unique_ptr<RouteButtonCtx>> routeBtnCtxs;
    if (wideViewport) {
        lv_obj_t* sidebar = lv_obj_create(screen);
        lv_obj_set_size(sidebar, 210, lv_pct(100));
        lv_obj_set_layout(sidebar, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(sidebar, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_bg_color(sidebar, lv_color_hex(0x0F172A), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(sidebar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(sidebar, 1, LV_PART_MAIN);
        lv_obj_set_style_border_side(sidebar, LV_BORDER_SIDE_RIGHT, LV_PART_MAIN);
        lv_obj_set_style_border_color(sidebar, lv_color_hex(0x1E293B), LV_PART_MAIN);
        lv_obj_set_style_radius(sidebar, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(sidebar, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_row(sidebar, 4, LV_PART_MAIN);
        lv_obj_set_scrollable(sidebar, true);

        // Brand Header with Faceted Glass Planes Fyre Mark (fyre-mark-128.png)
        lv_obj_t* brandRow = lv_obj_create(sidebar);
        lv_obj_set_size(brandRow, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_layout(brandRow, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(brandRow, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(brandRow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_bg_opa(brandRow, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(brandRow, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(brandRow, 4, LV_PART_MAIN);
        lv_obj_set_style_pad_column(brandRow, 8, LV_PART_MAIN);
        lv_obj_set_scrollable(brandRow, false);

        std::string logoPath;
#ifdef FYRE_LVGL_ASSETS_DIR
        const std::filesystem::path configuredLogo = std::filesystem::path(FYRE_LVGL_ASSETS_DIR) / "fyre-mark-128.png";
        if (std::filesystem::exists(configuredLogo)) {
            logoPath = configuredLogo.string();
        }
#endif
        if (logoPath.empty() && std::filesystem::exists("app/assets/fyre-mark-128.png")) {
            logoPath = "app/assets/fyre-mark-128.png";
        }
        if (!logoPath.empty()) {
            fyre::lvgl::FyreImageLoader logoLoader(36);
            shell.brandLogoPixels = logoLoader.load(logoPath);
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
            }
        }

        lv_obj_t* brandLbl = lv_label_create(brandRow);
        lv_label_set_text(brandLbl, "Fyre LVGL");
        lv_obj_set_style_text_font(brandLbl, &lv_font_montserrat_18, LV_PART_MAIN);
        lv_obj_set_style_text_color(brandLbl, lv_color_hex(0xF8FAFC), LV_PART_MAIN);

        const auto& routes = fyre::showcase::ShowcaseController::allRoutes();
        for (const auto& r : routes) {
            lv_obj_t* btn = lv_button_create(sidebar);
            lv_obj_set_width(btn, lv_pct(100));
            lv_obj_set_style_bg_color(
                btn,
                lv_color_hex(r.path == opts.route ? 0x1D4ED8 : 0x161F30),
                LV_PART_MAIN);
            lv_obj_set_style_radius(btn, 6, LV_PART_MAIN);
            lv_obj_set_style_pad_hor(btn, 10, LV_PART_MAIN);
            lv_obj_set_style_pad_ver(btn, 6, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);

            lv_obj_t* lbl = lv_label_create(btn);
            lv_label_set_text(lbl, r.shortLabel.c_str());
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, LV_PART_MAIN);
            lv_obj_set_style_text_color(lbl, lv_color_hex(0xE2E8F0), LV_PART_MAIN);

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
        }
    }

    // 2. Main Content Column (Top Chrome Bar + Live VML/VSS Viewport)
    lv_obj_t* mainCol = lv_obj_create(screen);
    lv_obj_set_flex_grow(mainCol, 1);
    lv_obj_set_height(mainCol, lv_pct(100));
    lv_obj_set_layout(mainCol, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(mainCol, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(mainCol, lv_color_hex(0x0B1120), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(mainCol, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(mainCol, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(mainCol, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(mainCol, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(mainCol, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(mainCol, false);

    // Top Chrome Bar
    lv_obj_t* topBar = lv_obj_create(mainCol);
    lv_obj_set_size(topBar, lv_pct(100), 46);
    lv_obj_set_layout(topBar, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(topBar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topBar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(topBar, lv_color_hex(0x111827), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(topBar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(topBar, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(topBar, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(topBar, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_radius(topBar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(topBar, 14, LV_PART_MAIN);
    lv_obj_set_scrollable(topBar, false);

    shell.routeTitleLabel = lv_label_create(topBar);
    const std::string initTitle = "Fyre LVGL 9  |  " + opts.route;
    lv_label_set_text(shell.routeTitleLabel, initTitle.c_str());
    lv_obj_set_style_text_font(shell.routeTitleLabel, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(shell.routeTitleLabel, lv_color_hex(0xF8FAFC), LV_PART_MAIN);

    lv_obj_t* inspectBtn = lv_button_create(topBar);
    lv_obj_set_style_bg_color(inspectBtn, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_radius(inspectBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(inspectBtn, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(inspectBtn, 5, LV_PART_MAIN);
    lv_obj_t* inspectLbl = lv_label_create(inspectBtn);
    lv_label_set_text(inspectLbl, "Source Inspector");
    lv_obj_set_style_text_font(inspectLbl, &lv_font_montserrat_12, LV_PART_MAIN);

    // Live VML/VSS Viewport Container
    shell.viewport = lv_obj_create(mainCol);
    lv_obj_set_width(shell.viewport, lv_pct(100));
    lv_obj_set_flex_grow(shell.viewport, 1);
    lv_obj_set_layout(shell.viewport, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(shell.viewport, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(shell.viewport, lv_color_hex(0x0B1120), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(shell.viewport, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell.viewport, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(shell.viewport, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shell.viewport, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(shell.viewport, true);

    // 3. Live 3-Tab Syntax-Highlighted Source Inspector + Copy Button (`VML` | `lvgl.vss` | `tokens.vss`)
    shell.inspectorPanel = lv_obj_create(screen);
    lv_obj_set_size(shell.inspectorPanel, wideViewport ? 380 : lv_pct(100), lv_pct(100));
    lv_obj_set_layout(shell.inspectorPanel, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(shell.inspectorPanel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(shell.inspectorPanel, lv_color_hex(0x0D1526), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(shell.inspectorPanel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(shell.inspectorPanel, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(shell.inspectorPanel, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
    lv_obj_set_style_border_color(shell.inspectorPanel, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_radius(shell.inspectorPanel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shell.inspectorPanel, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(shell.inspectorPanel, 8, LV_PART_MAIN);
    lv_obj_set_hidden(shell.inspectorPanel, !shell.inspectorVisible);

    lv_obj_t* tabRow = lv_obj_create(shell.inspectorPanel);
    lv_obj_set_size(tabRow, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_layout(tabRow, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(tabRow, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_opa(tabRow, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(tabRow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(tabRow, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(tabRow, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(tabRow, false);

    const char* tabLabels[3] = {"VML", "lvgl.vss", "tokens.vss"};
    TabButtonCtx tabCtxs[3] = {{&shell, 0}, {&shell, 1}, {&shell, 2}};
    for (int t = 0; t < 3; ++t) {
        lv_obj_t* tb = lv_button_create(tabRow);
        lv_obj_set_style_bg_color(tb, lv_color_hex(t == 0 ? 0x2563EB : 0x1E293B), LV_PART_MAIN);
        lv_obj_set_style_radius(tb, 6, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(tb, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(tb, 4, LV_PART_MAIN);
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
    }

    lv_obj_t* copyBtn = lv_button_create(tabRow);
    lv_obj_set_style_bg_color(copyBtn, lv_color_hex(0x0F766E), LV_PART_MAIN);
    lv_obj_set_style_radius(copyBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(copyBtn, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(copyBtn, 4, LV_PART_MAIN);
    lv_obj_t* copyLbl = lv_label_create(copyBtn);
    lv_label_set_text(copyLbl, "Copy");
    lv_obj_set_style_text_font(copyLbl, &lv_font_montserrat_12, LV_PART_MAIN);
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

    shell.copyStatusLabel = lv_label_create(shell.inspectorPanel);
    lv_label_set_text(shell.copyStatusLabel, "Live VML / VSS Source");
    lv_obj_set_style_text_font(shell.copyStatusLabel, &lv_font_montserrat_10, LV_PART_MAIN);
    lv_obj_set_style_text_color(shell.copyStatusLabel, lv_color_hex(0x94A3B8), LV_PART_MAIN);

    lv_obj_t* codeScroll = lv_obj_create(shell.inspectorPanel);
    lv_obj_set_width(codeScroll, lv_pct(100));
    lv_obj_set_flex_grow(codeScroll, 1);
    lv_obj_set_style_bg_color(codeScroll, lv_color_hex(0x090F1D), LV_PART_MAIN);
    lv_obj_set_style_border_width(codeScroll, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(codeScroll, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_radius(codeScroll, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(codeScroll, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(codeScroll, true);

    shell.inspectorSpan = lv_spangroup_create(codeScroll);
    lv_obj_set_width(shell.inspectorSpan, lv_pct(100));

    lv_obj_add_event_cb(
        inspectBtn,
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

    // Mount Fyre LVGL reconciler into live viewport and sync geometry!
    controller.mount(shell.viewport, lv_group_get_default());
    if (shell.inspectorVisible) {
        shell.refreshInspector();
    }
    if (auto* sess = controller.activeSession()) {
        sess->syncGeometry();
    }

    if (headless) {
        lv_tick_inc(16);
        lv_timer_handler();
        const bool ok = fyre::lvgl::LvglReconciler::captureDisplayToPng(display, opts.screenshotPath);
        if (!ok) {
            std::cerr << "Failed to capture headless LVGL PNG to " << opts.screenshotPath << "\n";
            return EXIT_FAILURE;
        }
        std::cout << "Captured headless LVGL 9 screenshot (" << opts.width << "x" << opts.height
                  << ", route=" << opts.route << ") -> " << opts.screenshotPath << "\n";
        return EXIT_SUCCESS;
    }

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
    bool running = true;
    auto lastTick = std::chrono::steady_clock::now();
    while (running) {
        const auto now = std::chrono::steady_clock::now();
        const auto deltaMs = static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTick).count());
        if (deltaMs > 0) {
            lv_tick_inc(deltaMs);
            lastTick = now;
        }
        lv_timer_handler();
        if (lv_display_get_next(nullptr) == nullptr) {
            running = false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
#endif

    return EXIT_SUCCESS;
}
