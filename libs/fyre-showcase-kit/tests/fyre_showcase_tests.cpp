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
    fyre::showcase::ShowcaseController ctrl(fyre::lvgl::LvglTargetPreset::Kiosk);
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

    fyre::showcase::ShowcaseController ctrl(fyre::lvgl::LvglTargetPreset::Kiosk, tmpCache);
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
        const auto geom = ctrl.engine().host().geometrySnapshot(sess->tabId());
        EXPECT(geom != nullptr && geom->trackedCount() > 0);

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
    const std::vector<std::pair<fyre::lvgl::LvglTargetPreset, std::string>> presets = {
        {fyre::lvgl::LvglTargetPreset::Kiosk, "target=kiosk"},
        {fyre::lvgl::LvglTargetPreset::Automotive, "target=automotive"},
        {fyre::lvgl::LvglTargetPreset::Watch, "target=watch"},
        {fyre::lvgl::LvglTargetPreset::IotTft, "target=embedded"},
        {fyre::lvgl::LvglTargetPreset::DesktopSim, "target=desktop-sim"},
    };
    for (const auto& [preset, expectedToken] : presets) {
        ctrl.setTargetPreset(preset);
        const std::string lastAccept = ctrl.mockHost().queryLastAcceptHeader(ctrl.activeSession()->tabId());
        EXPECT(!lastAccept.empty());
        EXPECT(lastAccept.find("text/lvgl+vml") != std::string::npos);
        EXPECT(lastAccept.find(expectedToken) != std::string::npos);
        EXPECT(ctrl.currentVmlSource().find(expectedToken) != std::string::npos);
    }

    // 3. Interactive Counter live incremental RenderOp::SetText diff
    ctrl.navigateTo("/counter");
    ctrl.incrementCounter(1);
    ctrl.incrementCounter(1);
    EXPECT(ctrl.counterValue() == 2);

    // 4. 3-tab Source Inspector + Copy via fyre.clipboard
    ctrl.navigateTo("/vss");
    EXPECT(ctrl.currentVmlSource().find("VSS 1.1 Cascade") != std::string::npos);
    EXPECT(ctrl.lvglVssSource().find("@import url(\"/styles/tokens.vss\")") != std::string::npos);
    EXPECT(ctrl.tokensVssSource().find("--accent") != std::string::npos);
    EXPECT(ctrl.copySourceTabToClipboard(0));
    std::string clipOut;
    EXPECT(ctrl.engine().host().invokeCapability("fyre.clipboard", "read", "{}", clipOut) == fyre::bridge::Status::Ok);
    EXPECT(clipOut.find("VSS 1.1 Cascade") != std::string::npos);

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

    // 7. Category 11: Real interactive LVGL widget event dispatch across showcase routes
    auto findNodeId = [](const fyre::lvgl::FyreNodeStore& store, std::string_view attrId) -> fyre::bridge::NodeId {
        if (!store.rootId().has_value()) return fyre::bridge::kInvalidNodeId;
        std::vector<fyre::bridge::NodeId> stack{*store.rootId()};
        while (!stack.empty()) {
            const auto cid = stack.back();
            stack.pop_back();
            const auto* fn = store.findNode(cid);
            if (fn == nullptr) continue;
            if (fn->attribute("id") == attrId) return cid;
            for (auto ch : fn->childIds) stack.push_back(ch);
        }
        return fyre::bridge::kInvalidNodeId;
    };

    auto labelTextByAttrId = [&](std::string_view attrId) -> std::string {
        auto* sess = ctrl.activeSession();
        if (sess == nullptr) return {};
        const auto nid = findNodeId(sess->nodeStore(), attrId);
        if (nid == fyre::bridge::kInvalidNodeId) return {};
        lv_obj_t* obj = sess->reconciler().widgetForNode(nid);
        if (obj == nullptr) return {};
        if (lv_obj_check_type(obj, &lv_label_class)) {
            const char* t = lv_label_get_text(obj);
            return t != nullptr ? std::string(t) : std::string{};
        }
        const uint32_t c = lv_obj_get_child_count(obj);
        for (uint32_t i = 0; i < c; ++i) {
            lv_obj_t* ch = lv_obj_get_child(obj, static_cast<int32_t>(i));
            if (ch != nullptr && lv_obj_check_type(ch, &lv_label_class)) {
                const char* t = lv_label_get_text(ch);
                return t != nullptr ? std::string(t) : std::string{};
            }
        }
        return {};
    };

    auto clickByAttrId = [&](std::string_view attrId) -> bool {
        auto* sess = ctrl.activeSession();
        if (sess == nullptr) return false;
        const auto nid = findNodeId(sess->nodeStore(), attrId);
        if (nid == fyre::bridge::kInvalidNodeId) return false;
        lv_obj_t* obj = sess->reconciler().widgetForNode(nid);
        if (obj == nullptr) return false;
        lv_obj_send_event(obj, LV_EVENT_CLICKED, nullptr);
        lv_tick_inc(16);
        lv_timer_handler();
        return true;
    };

    // 7a. /counter: real LV_EVENT_CLICKED updates rendered lv_label_get_text()!
    ctrl.navigateTo("/counter");
    EXPECT(clickByAttrId("counter-reset"));
    EXPECT(labelTextByAttrId("counter-value") == "Count: 0");
    EXPECT(clickByAttrId("counter-inc"));
    EXPECT(clickByAttrId("counter-inc"));
    EXPECT(labelTextByAttrId("counter-value") == "Count: 2");
    EXPECT(clickByAttrId("counter-dec"));
    EXPECT(labelTextByAttrId("counter-value") == "Count: 1");

    // 7b. /buttons: real clicks update rendered btn-status label!
    ctrl.navigateTo("/buttons");
    EXPECT(clickByAttrId("btn-primary"));
    EXPECT(clickByAttrId("btn-danger"));
    {
        const std::string st = labelTextByAttrId("btn-status");
        EXPECT(st.find("Emergency Stop") != std::string::npos);
        EXPECT(st.find("clicks: 2") != std::string::npos);
    }

    // 7c. /forms: real Spinbox '+' button, Slider, TextInput, Switch mutate live rendered form-status!
    ctrl.navigateTo("/forms");
    {
        auto* sess = ctrl.activeSession();
        const auto spinId = findNodeId(sess->nodeStore(), "temp-spin");
        lv_obj_t* spinWrap = sess->reconciler().widgetForNode(spinId);
        EXPECT(spinWrap != nullptr && lv_obj_get_child_count(spinWrap) >= 3);
        lv_obj_t* incBtn = lv_obj_get_child(spinWrap, 2);
        lv_obj_send_event(incBtn, LV_EVENT_CLICKED, nullptr);

        const auto sliderId = findNodeId(sess->nodeStore(), "brightness-slider");
        lv_obj_t* sliderObj = sess->reconciler().widgetForNode(sliderId);
        EXPECT(sliderObj != nullptr);
        lv_slider_set_value(sliderObj, 85, LV_ANIM_OFF);
        lv_obj_send_event(sliderObj, LV_EVENT_VALUE_CHANGED, nullptr);

        const auto nameId = findNodeId(sess->nodeStore(), "device-name");
        lv_obj_t* nameTa = sess->reconciler().widgetForNode(nameId);
        EXPECT(nameTa != nullptr);
        lv_textarea_set_text(nameTa, "kiosk-prod-9");
        lv_obj_send_event(nameTa, LV_EVENT_VALUE_CHANGED, nullptr);

        const auto swId = findNodeId(sess->nodeStore(), "hvac-switch");
        lv_obj_t* swObj = sess->reconciler().widgetForNode(swId);
        EXPECT(swObj != nullptr);
        lv_obj_remove_state(swObj, LV_STATE_CHECKED);
        lv_obj_send_event(swObj, LV_EVENT_VALUE_CHANGED, nullptr);

        lv_tick_inc(16);
        lv_timer_handler();
        const std::string formTxt = labelTextByAttrId("form-status");
        EXPECT(formTxt.find("host=kiosk-prod-9") != std::string::npos);
        EXPECT(formTxt.find("HVAC=OFF") != std::string::npos);
        EXPECT(formTxt.find("Temp=23C") != std::string::npos);
        EXPECT(formTxt.find("Bright=85%") != std::string::npos);
    }

    // 7d. /lifecycle: Simulate Disconnected mounts real LVGL overlay container & Dismiss closes async safely!
    ctrl.navigateTo("/lifecycle");
    EXPECT(clickByAttrId("sim-offline"));
    {
        auto* sess = ctrl.activeSession();
        lv_obj_t* overlay = sess->lifecycleOverlayObject();
        EXPECT(overlay != nullptr);
        EXPECT(lv_obj_get_child_count(overlay) >= 1);

        // Locate the Dismiss button inside the mounted lifecycle overlay and click it!
        lv_obj_t* dismissBtn = nullptr;
        std::vector<lv_obj_t*> st{overlay};
        while (!st.empty() && dismissBtn == nullptr) {
            lv_obj_t* cur = st.back();
            st.pop_back();
            if (lv_obj_check_type(cur, &lv_button_class)) {
                for (uint32_t i = 0; i < lv_obj_get_child_count(cur); ++i) {
                    lv_obj_t* ch = lv_obj_get_child(cur, static_cast<int32_t>(i));
                    if (ch != nullptr && lv_obj_check_type(ch, &lv_label_class)) {
                        const char* txt = lv_label_get_text(ch);
                        if (txt != nullptr && std::string_view(txt) == "Dismiss") {
                            dismissBtn = cur;
                            break;
                        }
                    }
                }
            }
            for (uint32_t i = 0; i < lv_obj_get_child_count(cur); ++i) {
                st.push_back(lv_obj_get_child(cur, static_cast<int32_t>(i)));
            }
        }
        EXPECT(dismissBtn != nullptr);
        if (dismissBtn != nullptr) {
            lv_obj_send_event(dismissBtn, LV_EVENT_CLICKED, nullptr);
            lv_tick_inc(16);
            lv_timer_handler();
        }
        EXPECT(sess->lifecycleOverlayObject() == nullptr);
    }

    // 7e. /animations: Toggle Reduced Motion updates rendered badge & reconciler state!
    ctrl.navigateTo("/animations");
    EXPECT(clickByAttrId("toggle-reduced-motion"));
    EXPECT(labelTextByAttrId("motion-status").find("REDUCED") != std::string::npos);
    EXPECT(clickByAttrId("toggle-reduced-motion"));
    EXPECT(labelTextByAttrId("motion-status").find("ACTIVE") != std::string::npos);

    // 7f. /benchmark: Clicking bench-run updates rendered p50/p95/total badges away from 0.0 us!
    ctrl.navigateTo("/benchmark");
    EXPECT(clickByAttrId("bench-run"));
    EXPECT(labelTextByAttrId("bench-total") != "total: 0.0 us");

    // 7g. /vss Light Mode contrast check: text color becomes dark (high luminance contrast on light card!)
    ctrl.navigateTo("/vss");
    ctrl.setDarkMode(false);
    lv_tick_inc(16);
    lv_timer_handler();
    {
        auto* sess = ctrl.activeSession();
        // Find any mounted Heading/Text on /vss and confirm its RGB is dark (< 128 luma) on light background
        bool sawDarkText = false;
        std::vector<fyre::bridge::NodeId> stack;
        if (sess->nodeStore().rootId().has_value()) stack.push_back(*sess->nodeStore().rootId());
        while (!stack.empty()) {
            auto nid = stack.back();
            stack.pop_back();
            const auto* fn = sess->nodeStore().findNode(nid);
            if (fn == nullptr) continue;
            if (fn->tagName == "Heading") {
                if (lv_obj_t* obj = sess->reconciler().widgetForNode(nid)) {
                    const lv_color_t c = lv_obj_get_style_text_color(obj, LV_PART_MAIN);
                    const int luma = (static_cast<int>(c.red) * 299 + static_cast<int>(c.green) * 587 + static_cast<int>(c.blue) * 114) / 1000;
                    if (luma < 80) sawDarkText = true;
                }
            }
            for (auto ch : fn->childIds) stack.push_back(ch);
        }
        EXPECT(sawDarkText);
    }
    ctrl.setDarkMode(true);

    // 7h. /resiliency: Clicking javascript:alert(1) link MUST NOT leave /resiliency!
    ctrl.navigateTo("/resiliency");
    {
        auto* sess = ctrl.activeSession();
        lv_obj_t* badLinkObj = nullptr;
        std::vector<fyre::bridge::NodeId> stack;
        if (sess->nodeStore().rootId().has_value()) stack.push_back(*sess->nodeStore().rootId());
        while (!stack.empty() && badLinkObj == nullptr) {
            auto nid = stack.back();
            stack.pop_back();
            const auto* fn = sess->nodeStore().findNode(nid);
            if (fn == nullptr) continue;
            if (fn->tagName == "Link" && fn->attribute("href").value_or("").starts_with("javascript:")) {
                badLinkObj = sess->reconciler().widgetForNode(nid);
            }
            for (auto ch : fn->childIds) stack.push_back(ch);
        }
        EXPECT(badLinkObj != nullptr);
        if (badLinkObj != nullptr) {
            lv_obj_send_event(badLinkObj, LV_EVENT_CLICKED, nullptr);
            lv_tick_inc(16);
            lv_timer_handler();
        }
        EXPECT(ctrl.currentRoute() == "/resiliency");
    }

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
