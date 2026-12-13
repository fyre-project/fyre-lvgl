#pragma once

#include "fyre/bridge/mock_host.h"
#include "fyre/bridge/profile.h"
#include "fyre/lvgl/engine.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

struct _lv_obj_t;
typedef struct _lv_obj_t lv_obj_t;
struct _lv_group_t;
typedef struct _lv_group_t lv_group_t;

namespace fyre::showcase {

struct ShowcaseRouteInfo {
    std::string path;
    std::string title;
    std::string shortLabel;
    bool intentionalDiagnostics = false;
};

struct BenchmarkMetrics {
    size_t opCount = 0;
    double totalUs = 0.0;
    double avgUs = 0.0;
    double p50Us = 0.0;
    double p95Us = 0.0;
    double modifierColdParseUs = 0.0;
    double modifierLruHitUs = 0.0;
    double depth2000WireUs = 0.0;
};

// Orchestrates all 16 canonical VML 2.0 + VSS 1.0 showcase screens driven end-to-end by crane-mock.
class ShowcaseController {
public:
    explicit ShowcaseController(
        bridge::LvglTargetPreset initialPreset = bridge::LvglTargetPreset::DesktopSim,
        std::filesystem::path cacheDir = {});

    ~ShowcaseController();

    ShowcaseController(const ShowcaseController&) = delete;
    ShowcaseController& operator=(const ShowcaseController&) = delete;

    bool start(std::string_view initialRoute = "/counter");
    void mount(lv_obj_t* container, lv_group_t* focusGroup = nullptr);
    void navigateTo(std::string_view routePath);
    void setTargetPreset(bridge::LvglTargetPreset preset);
    void toggleColorScheme();
    void toggleReducedMotion();

    // Live interactive showcase triggers
    void incrementCounter(int delta = 1);
    BenchmarkMetrics run200OpCommitBurst();

    // Source Inspector tabs (`VML`, `lvgl.vss`, `tokens.vss`) + Copy via fyre.clipboard
    [[nodiscard]] std::string currentVmlSource() const;
    [[nodiscard]] std::string lvglVssSource() const;
    [[nodiscard]] std::string tokensVssSource() const;
    bool copySourceTabToClipboard(int tabIndex);

    [[nodiscard]] static const std::vector<ShowcaseRouteInfo>& allRoutes();
    [[nodiscard]] const std::string& currentRoute() const noexcept { return m_currentRoute; }
    [[nodiscard]] bridge::LvglTargetPreset currentPreset() const noexcept { return m_preset; }
    [[nodiscard]] int counterValue() const noexcept { return m_counter; }

    [[nodiscard]] lvgl::FyreEngine& engine() noexcept { return *m_engine; }
    [[nodiscard]] bridge::LocalVmlMockHost& mockHost() noexcept { return *m_mockHostPtr; }
    [[nodiscard]] lvgl::FyreTabSession* activeSession() noexcept { return m_session; }

private:
    void registerAllRoutesAndStylesheets();
    std::string buildCounterVml() const;
    std::string buildDeviceNativeVml(std::string_view acceptHeader, const bridge::ClientProfile& prof) const;
    std::string buildVssVml() const;
    std::string buildBenchmarkVml() const;

    bridge::LocalVmlMockHost* m_mockHostPtr = nullptr; // owned by m_engine
    std::unique_ptr<lvgl::FyreEngine> m_engine;
    lvgl::FyreTabSession* m_session = nullptr;

    bridge::LvglTargetPreset m_preset;
    std::string m_currentRoute = "/counter";
    std::string m_lastRenderedVml;
    int m_counter = 0;
    bool m_darkMode = true;
    bool m_reducedMotion = false;
    BenchmarkMetrics m_lastBench;
};

// Shared static VML & VSS builders for the 16 canonical routes
[[nodiscard]] std::string tokensVssBody();
[[nodiscard]] std::string lvglVssBody();
[[nodiscard]] std::string staticRouteVml(std::string_view routePath);

} // namespace fyre::showcase
