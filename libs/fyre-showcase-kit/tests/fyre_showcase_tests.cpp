#include "fyre/lvgl/lvgl_reconciler.h"
#include "fyre/showcase/showcase_controller.h"

#include <lvgl.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] fyre_showcase_tests.cpp:" << line << ": " << expr << "\n";
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

void noopFlush(lv_display_t* disp, const lv_area_t*, uint8_t*) {
    lv_display_flush_ready(disp);
}

struct HeadlessDisplay {
    lv_display_t* disp = nullptr;
    std::vector<uint8_t> fb;

    HeadlessDisplay(int w = 1024, int h = 600) {
        if (!lv_is_initialized()) {
            lv_init();
        }
        disp = lv_display_create(w, h);
        lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
        fb.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0u);
        lv_display_set_buffers(disp, fb.data(), nullptr, static_cast<uint32_t>(fb.size()), LV_DISPLAY_RENDER_MODE_DIRECT);
        lv_display_set_flush_cb(disp, noopFlush);
    }

    ~HeadlessDisplay() {
        if (disp != nullptr) {
            lv_display_delete(disp);
        }
    }

    lv_obj_t* screen() const { return lv_display_get_screen_active(disp); }
};

void runBenchmarkCli() {
    HeadlessDisplay hd(1024, 600);
    fyre::showcase::ShowcaseController ctrl(fyre::bridge::LvglTargetPreset::Kiosk);
    ctrl.engine().diagnostics().setMirrorToStderr(false);
    EXPECT(ctrl.start("/benchmark"));
    ctrl.mount(hd.screen());
    const auto m = ctrl.run200OpCommitBurst();
    EXPECT(m.opCount == 200);
    std::cout << std::fixed << std::setprecision(2)
              << "Fyre LVGL 9 Release Benchmark Telemetry:\n"
              << "  modifier_cold_parse_us : " << m.modifierColdParseUs << " us\n"
              << "  modifier_lru_hit_us    : " << m.modifierLruHitUs << " us\n"
              << "  depth_2000_wire_rt_us  : " << m.depth2000WireUs << " us\n"
              << "  burst_200op_total_us   : " << m.totalUs << " us (" << m.opCount << " ops)\n"
              << "  burst_200op_p50_us     : " << m.p50Us << " us\n"
              << "  burst_200op_p95_us     : " << m.p95Us << " us\n";
}

void runFullShowcaseSweep() {
    HeadlessDisplay hd(1024, 600);
    const std::filesystem::path tmpCache =
        std::filesystem::temp_directory_path() / "fyre_lvgl_showcase_test_cache";
    std::error_code ec;
    std::filesystem::remove_all(tmpCache, ec);

    fyre::showcase::ShowcaseController ctrl(fyre::bridge::LvglTargetPreset::Kiosk, tmpCache);
    ctrl.engine().diagnostics().setMirrorToStderr(false);
    EXPECT(ctrl.start("/counter"));
    ctrl.mount(hd.screen());

    // 1. 16-route zero-diagnostic sweep on real headless LVGL 9 display (`SPEC.md` §12.1 Cat 9)
    const auto& routes = fyre::showcase::ShowcaseController::allRoutes();
    EXPECT(routes.size() == 16);

    for (const auto& r : routes) {
        ctrl.engine().diagnostics().resetDeduplication();
        ctrl.engine().diagnostics().clearHistory();

        ctrl.navigateTo(r.path);
        lv_tick_inc(16);
        lv_timer_handler();

        auto* sess = ctrl.activeSession();
        EXPECT(sess != nullptr);
        EXPECT(sess->nodeStore().nodeCount() > 0);
        EXPECT(sess->reconciler().mountedWidgetCount() > 0);
        sess->syncGeometry();
        EXPECT(ctrl.engine().host().geometrySnapshot(sess->tabId()).trackedCount() > 0);

        const auto diags = ctrl.engine().diagnostics().recentEvents();
        if (!r.intentionalDiagnostics) {
            if (!diags.empty()) {
                for (const auto& d : diags) {
                    std::cerr << "Unexpected diagnostic on route " << r.path << ": [" << d.code << "] " << d.message << "\n";
                }
            }
            EXPECT(diags.empty());
        } else {
            // /resiliency must intentionally emit tag, modifier, attr, and throwing view diagnostics without crashing!
            bool sawTag = false, sawMod = false, sawAttr = false, sawView = false;
            for (const auto& d : diags) {
                if (d.code.starts_with("FYRE-TAG-")) sawTag = true;
                if (d.code.starts_with("FYRE-MOD-")) sawMod = true;
                if (d.code.starts_with("FYRE-ATTR-")) sawAttr = true;
                if (d.code == fyre::lvgl::DiagCode::kViewBuilderFault) sawView = true;
            }
            EXPECT(sawTag && sawMod && sawAttr && sawView);
        }
    }

    // 2. Dynamic /device-native RFC 9110 Accept preset switching across all 5 LVGL targets
    ctrl.navigateTo("/device-native");
    const std::vector<std::pair<fyre::bridge::LvglTargetPreset, std::string>> presets = {
        {fyre::bridge::LvglTargetPreset::Kiosk, "target=kiosk"},
        {fyre::bridge::LvglTargetPreset::Automotive, "target=automotive"},
        {fyre::bridge::LvglTargetPreset::Watch, "target=watch"},
        {fyre::bridge::LvglTargetPreset::IotTft, "target=embedded"},
        {fyre::bridge::LvglTargetPreset::DesktopSim, "target=desktop-sim"},
    };
    for (const auto& [preset, expectedToken] : presets) {
        ctrl.setTargetPreset(preset);
        const auto lastAccept = ctrl.mockHost().queryLastAcceptHeader(ctrl.activeSession()->tabId());
        EXPECT(lastAccept.has_value());
        EXPECT(lastAccept->find("text/lvgl+vml") != std::string::npos);
        EXPECT(lastAccept->find(expectedToken) != std::string::npos);
        EXPECT(ctrl.currentVmlSource().find(expectedToken) != std::string::npos);
    }

    // 3. Interactive Counter live incremental RenderOp::SetText diff
    ctrl.navigateTo("/counter");
    ctrl.incrementCounter(1);
    ctrl.incrementCounter(1);
    EXPECT(ctrl.counterValue() == 2);

    // 4. 3-tab Source Inspector + Copy via fyre.clipboard
    ctrl.navigateTo("/vss");
    EXPECT(ctrl.currentVmlSource().find("VSS 1.0 Cascade") != std::string::npos);
    EXPECT(ctrl.lvglVssSource().find("@import url(\"/styles/tokens.vss\")") != std::string::npos);
    EXPECT(ctrl.tokensVssSource().find("--accent") != std::string::npos);
    EXPECT(ctrl.copySourceTabToClipboard(0));
    std::string clipOut;
    EXPECT(ctrl.engine().host().invokeCapability("fyre.clipboard", "read", "{}", clipOut) == fyre::bridge::Status::Ok);
    EXPECT(clipOut.find("VSS 1.0 Cascade") != std::string::npos);

    // 5. Real headless LVGL software render to PNG verification
    const std::filesystem::path pngOut = std::filesystem::temp_directory_path() / "fyre_lvgl_test_vss.png";
    EXPECT(fyre::lvgl::LvglReconciler::captureDisplayToPng(hd.disp, pngOut.string()));
    EXPECT(std::filesystem::exists(pngOut));
    EXPECT(std::filesystem::file_size(pngOut) > 1000);
    std::filesystem::remove(pngOut, ec);

    // 6. 200-op RenderCommit burst telemetry
    const auto bench = ctrl.run200OpCommitBurst();
    EXPECT(bench.opCount == 200);
    EXPECT(bench.totalUs > 0.0);

    std::filesystem::remove_all(tmpCache, ec);
}

} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--benchmark") {
            runBenchmarkCli();
            return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
        }
    }

    runFullShowcaseSweep();
    std::cout << "fyre_showcase_tests: " << g_passed << " assertions passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
