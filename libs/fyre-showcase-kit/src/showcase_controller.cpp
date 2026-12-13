#include "fyre/showcase/showcase_controller.h"

#include "fyre/bridge/vml_parser.h"
#include "fyre/bridge/wire.h"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace fyre::showcase {

const std::vector<ShowcaseRouteInfo>& ShowcaseController::allRoutes() {
    static const std::vector<ShowcaseRouteInfo> kRoutes = {
        {"/counter", "Counter & Overview", "01 Counter", false},
        {"/device-native", "Device-Native (Accept)", "02 Device", false},
        {"/vss", "View Style Sheets (VSS 1.0)", "03 VSS 1.0", false},
        {"/typography", "Typography & Fonts", "04 Type", false},
        {"/buttons", "Buttons, Menus & Actions", "05 Buttons", false},
        {"/forms", "Forms & Controls", "06 Forms", false},
        {"/indicators", "Indicators & Feedback", "07 Indicators", false},
        {"/layout", "Layout & Grids", "08 Layout", false},
        {"/collections", "Lists, Tables & Collections", "09 Collect", false},
        {"/graphics", "Graphics, Shapes & Charts", "10 Graphics", false},
        {"/animations", "Motion & Animations", "11 Motion", false},
        {"/media", "Images & Symbols", "12 Media", false},
        {"/navigation", "Navigation, Sheets & Dialogs", "13 Nav", false},
        {"/lifecycle", "Lifecycle & Offline", "14 Lifecycle", false},
        {"/resiliency", "Resiliency & Diagnostics", "15 Resiliency", true},
        {"/benchmark", "Benchmark & Diff Stress", "16 Bench", false},
    };
    return kRoutes;
}

ShowcaseController::ShowcaseController(
    bridge::LvglTargetPreset initialPreset,
    std::filesystem::path cacheDir)
    : m_preset(initialPreset) {
    auto host = std::make_unique<bridge::LocalVmlMockHost>(bridge::kDialectName);
    m_mockHostPtr = host.get();

    bridge::ClientProfile profile = bridge::makeLvglProfile(initialPreset);
    m_engine = std::make_unique<lvgl::FyreEngine>(
        std::move(host), std::move(profile), std::move(cacheDir));

    // Register intentional throwing custom view for `/resiliency` (`FYRE-VIEW-001`) BEFORE start()!
    bridge::ElementDefinitionSpec explodingSpec;
    explodingSpec.tagName = "ExplodingWidget";
    explodingSpec.defaultAriaRole = "presentation";
    (void)m_engine->registerThrowingView(
        "ExplodingWidget",
        std::move(explodingSpec),
        [](const lvgl::ViewBuildContext&) -> lv_obj_t* {
            throw std::runtime_error("Intentional showcase builder fault");
        });

    // Register showcase NativeFunction RPC BEFORE start()!
    (void)m_engine->registerFunction(
        "showcasePing",
        [](bridge::TabId, bridge::NodeId nid, std::string_view arg) {
            return std::string(R"({"ok":true,"node":)") + std::to_string(nid)
                + ",\"echo\":" + (arg.empty() ? "null" : std::string(arg)) + "}";
        });

    // Register Tier-3 bundled offline fallback template
    (void)m_engine->lifecycleStore().registerBundledVml(R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <VStack template="disconnected" presentation="overlay" style=".pad_all(16)">
      <Heading level="3">Bundled Offline Shell</Heading>
      <Text context="errorMessage">Device is currently offline.</Text>
      <Button action="retry">Retry Connection</Button>
    </VStack>
  </head>
  <body><VStack/></body>
</vml>)VML", &m_engine->diagnostics());

    registerAllRoutesAndStylesheets();
}

ShowcaseController::~ShowcaseController() {
    if (m_engine) {
        m_engine->shutdown();
    }
}

std::string ShowcaseController::buildCounterVml() const {
    std::ostringstream ss;
    ss << "<!doctype lvgl+vml>\n<vml>\n  <head>\n    <title>Counter &amp; Overview</title>\n"
       << "    <link rel=\"stylesheet\" type=\"text/lvgl+vss\" href=\"/styles/lvgl.vss\"/>\n  </head>\n  <body>\n"
       << "    <VStack class=\"page\" spacing=\"12\">\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <HStack spacing=\"10\">\n"
       << "          <Heading level=\"1\">Fyre LVGL 9</Heading>\n"
       << "          <Badge class=\"accent-pill\">dialect: lvgl</Badge>\n"
       << "          <Badge color=\"#6366f1\">crane-mock v" << bridge::craneMockVersion() << "</Badge>\n"
       << "        </HStack>\n"
       << "        <Text class=\"muted\">Spec-conformant embedded, kiosk, automotive, watch, and simulator client powered by VML 2.0, VSS 1.0, and LVGL 9.6.0.</Text>\n"
       << "      </Card>\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">Interactive Counter (RenderOp Diffs)</Heading>\n"
       << "        <Label id=\"counter-value\" style=\".text_font(32).text_color(#38bdf8)\">Count: " << m_counter << "</Label>\n"
       << "        <HStack spacing=\"10\">\n"
       << "          <Button id=\"counter-dec\" variant=\"outlined\">-1</Button>\n"
       << "          <Button id=\"counter-inc\">+1 Increment</Button>\n"
       << "          <Button id=\"counter-reset\" variant=\"tonal\">Reset</Button>\n"
       << "        </HStack>\n"
       << "      </Card>\n"
       << "    </VStack>\n  </body>\n</vml>";
    return ss.str();
}

std::string ShowcaseController::buildDeviceNativeVml(
    std::string_view acceptHeader,
    const bridge::ClientProfile& prof) const {
    const std::string target(prof.param("target").value_or("desktop-sim"));
    const std::string width(prof.param("width").value_or("1280"));
    const std::string height(prof.param("height").value_or("800"));
    const std::string dpi(prof.param("dpi").value_or("130"));
    const std::string shape(prof.param("screen-shape").value_or("rect"));
    const std::string depth(prof.param("color-depth").value_or("32"));
    const std::string encoder(prof.param("encoder").value_or("false"));
    const std::string keypad(prof.param("keypad").value_or("false"));

    std::string tailoredBlock;
    if (target == "automotive") {
        tailoredBlock = R"VML(
      <Card class="hero-card" style=".border_color(#f97316).border_width(2)">
        <Heading level="2">Automotive Instrument Cluster (1280x480)</Heading>
        <HStack spacing="18">
          <Arc value="68" min="0" max="160" interactive="false" style=".arc_color(#38bdf8).arc_width(12)"/>
          <VStack spacing="6">
            <Label style=".text_font(28).text_color(#f8fafc)">68 MPH | DRIVE</Label>
            <Scale mode="horizontal" min="0" max="100" ticks="21" majorEvery="5"/>
            <Badge color="#22c55e">Rotary Encoder + CAN Keypad Active</Badge>
          </VStack>
          <Arc value="84" min="0" max="100" interactive="false" style=".arc_color(#22c55e).arc_width(12)"/>
        </HStack>
      </Card>)VML";
    } else if (target == "watch") {
        tailoredBlock = R"VML(
      <Card class="hero-card" style=".radius(180).border_color(#22c55e).border_width(2)">
        <Heading level="3" style=".text_align(.center)">Round Watch (360x360)</Heading>
        <Arc value="76" min="0" max="100" interactive="false" style=".arc_color(#22c55e).arc_width(10)"/>
        <Label style=".text_font(22).text_align(.center)">72 BPM | Crown Ready</Label>
      </Card>)VML";
    } else if (target == "kiosk") {
        tailoredBlock = R"VML(
      <Card class="hero-card" style=".border_color(#38bdf8).border_width(2)">
        <Heading level="2">Touch Kiosk Terminal (1024x600)</Heading>
        <HStack spacing="12">
          <Button style=".pad_all(16)">Check In</Button>
          <Button variant="tonal" style=".pad_all(16)">Print Badge</Button>
          <Button variant="outlined" style=".pad_all(16)">Wayfinding</Button>
        </HStack>
      </Card>)VML";
    } else if (target == "embedded") {
        tailoredBlock = R"VML(
      <Card class="hero-card" style=".border_color(#a855f7).border_width(2)">
        <Heading level="3">IoT TFT Panel (480x320 | 16-bit RGB565)</Heading>
        <HStack spacing="10">
          <Led color="#22c55e" on="true"/>
          <Label>Compact Keypad UI | 165 DPI</Label>
          <Bar value="62" min="0" max="100"/>
        </HStack>
      </Card>)VML";
    } else {
        tailoredBlock = R"VML(
      <Card class="hero-card" style=".border_color(#6366f1).border_width(2)">
        <Heading level="2">Desktop SDL2 Simulator (1280x800)</Heading>
        <Text class="muted">Full pointer, touch, rotary encoder, and keypad simulation active.</Text>
      </Card>)VML";
    }

    std::ostringstream ss;
    ss << "<!doctype lvgl+vml>\n<vml>\n  <head>\n    <title>Device-Native (Accept)</title>\n"
       << "    <link rel=\"stylesheet\" type=\"text/lvgl+vss\" href=\"/styles/lvgl.vss\"/>\n  </head>\n  <body>\n"
       << "    <VStack class=\"page\" spacing=\"12\">\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">RFC 9110 Accept Negotiation</Heading>\n"
       << "        <HStack spacing=\"8\">\n"
       << "          <Badge color=\"#0ea5e9\">target=" << target << "</Badge>\n"
       << "          <Badge color=\"#6366f1\">" << width << "x" << height << "</Badge>\n"
       << "          <Badge color=\"#10b981\">" << dpi << " dpi | " << depth << "-bit | " << shape << "</Badge>\n"
       << "          <Badge color=\"#f97316\">encoder=" << encoder << " keypad=" << keypad << "</Badge>\n"
       << "        </HStack>\n"
       << "        <Text style=\".text_font(12).text_color(#94a3b8)\">Accept: " << acceptHeader << "</Text>\n"
       << "      </Card>\n"
       << tailoredBlock << "\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Label>Switch Negotiated Device Profile:</Label>\n"
       << "        <HStack spacing=\"8\">\n"
       << "          <Button id=\"preset-kiosk\">Kiosk 1024x600</Button>\n"
       << "          <Button id=\"preset-auto\" variant=\"tonal\">Automotive 1280x480</Button>\n"
       << "          <Button id=\"preset-watch\" variant=\"outlined\">Watch 360x360</Button>\n"
       << "          <Button id=\"preset-tft\" variant=\"outlined\">IoT TFT 480x320</Button>\n"
       << "          <Button id=\"preset-sim\" variant=\"plain\">Desktop Sim</Button>\n"
       << "        </HStack>\n"
       << "      </Card>\n"
       << "    </VStack>\n  </body>\n</vml>";
    return ss.str();
}

std::string ShowcaseController::buildVssVml() const {
    return R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>View Style Sheets (VSS 1.0)</title>
    <link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/>
    <style type="text/lvgl+vss">
      Card.inline-accent {
        .border_color(attr(data-accent type(*), #f97316));
        .border_width(2);
      }
    </style>
  </head>
  <body>
    <VStack class="page" spacing="12">
      <Card class="vss-showcase-card supports-verified">
        <HStack spacing="10">
          <Heading level="2">VSS 1.0 Cascade on LVGL 9</Heading>
          <Badge class="accent-pill">@import + @layer</Badge>
          <Badge class="reset-demo">reset; verified</Badge>
        </HStack>
        <Text class="muted">Powered by external /styles/lvgl.vss (text/lvgl+vss), @import /styles/tokens.vss (text/vss), inline &lt;style&gt;, @media, &amp; nesting, var(), attr(), and lock-free @supports probing.</Text>
      </Card>
      <Card class="hero-card inline-accent" data-accent="#f97316">
        <Heading level="3">Dynamic attr(data-accent) + @supports Probe</Heading>
        <Text class="muted">This card border resolves from data-accent="#f97316" via VSS 1.0 Phase 2 cascade; green border above proves @supports (.bg_color(#38bdf8)) probed true.</Text>
        <HStack spacing="10">
          <Button id="vss-toggle-theme">Toggle Dark / Light (@media)</Button>
          <Arc value="82" min="0" max="100" interactive="false" style=".arc_color(#38bdf8).arc_width(10)"/>
        </HStack>
      </Card>
    </VStack>
  </body>
</vml>)VML";
}

std::string ShowcaseController::buildBenchmarkVml() const {
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(1);
    ss << "<!doctype lvgl+vml>\n<vml>\n  <head>\n    <title>Benchmark &amp; Diff Stress</title>\n"
       << "    <link rel=\"stylesheet\" type=\"text/lvgl+vss\" href=\"/styles/lvgl.vss\"/>\n  </head>\n  <body>\n"
       << "    <VStack class=\"page\" spacing=\"10\">\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">Benchmark &amp; 200-Op RenderCommit Stress</Heading>\n"
       << "        <Text class=\"muted\">Live incremental RenderOp burst across 20 LVGL rows measuring commit-to-reconcile latency.</Text>\n"
       << "        <HStack spacing=\"10\">\n"
       << "          <Button id=\"bench-run\">Run 200-Op Burst</Button>\n"
       << "          <Badge color=\"#22c55e\">p50: " << m_lastBench.p50Us << " us</Badge>\n"
       << "          <Badge color=\"#38bdf8\">p95: " << m_lastBench.p95Us << " us</Badge>\n"
       << "          <Badge color=\"#a855f7\">total: " << m_lastBench.totalUs << " us</Badge>\n"
       << "        </HStack>\n"
       << "      </Card>\n"
       << "      <Card class=\"hero-card\" id=\"bench-list\">\n";
    for (int i = 0; i < 20; ++i) {
        ss << "        <Label id=\"bench-row-" << i << "\">Telemetry Row #" << (i + 1)
           << " | ready</Label>\n";
    }
    ss << "      </Card>\n    </VStack>\n  </body>\n</vml>";
    return ss.str();
}

void ShowcaseController::registerAllRoutesAndStylesheets() {
    (void)m_mockHostPtr->registerStylesheet("/styles/tokens.vss", "text/vss", tokensVssBody(), true);
    (void)m_mockHostPtr->registerStylesheet("/styles/lvgl.vss", "text/lvgl+vss", lvglVssBody(), true);

    (void)m_mockHostPtr->registerDynamicRoute(
        "/counter",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            m_lastRenderedVml = buildCounterVml();
            return m_lastRenderedVml;
        },
        true);

    (void)m_mockHostPtr->registerDynamicRoute(
        "/device-native",
        [this](std::string_view, std::string_view acceptHdr, const bridge::ClientProfile& prof) {
            m_lastRenderedVml = buildDeviceNativeVml(acceptHdr, prof);
            return m_lastRenderedVml;
        },
        true);

    (void)m_mockHostPtr->registerDynamicRoute(
        "/vss",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            m_lastRenderedVml = buildVssVml();
            return m_lastRenderedVml;
        },
        true);

    (void)m_mockHostPtr->registerDynamicRoute(
        "/benchmark",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            m_lastRenderedVml = buildBenchmarkVml();
            return m_lastRenderedVml;
        },
        true);

    const std::vector<std::string> staticPaths = {
        "/typography",
        "/buttons",
        "/forms",
        "/indicators",
        "/layout",
        "/collections",
        "/graphics",
        "/animations",
        "/media",
        "/navigation",
        "/navigation/detail-1",
        "/navigation/detail-2",
        "/lifecycle",
        "/resiliency",
    };

    for (const std::string& path : staticPaths) {
        const bool cachedOffline = (path != "/lifecycle");
        (void)m_mockHostPtr->registerDynamicRoute(
            path,
            [this, path](std::string_view, std::string_view, const bridge::ClientProfile&) {
                m_lastRenderedVml = staticRouteVml(path);
                return m_lastRenderedVml;
            },
            cachedOffline);
    }

    (void)m_mockHostPtr->registerFailingRoute(
        "/offline-503",
        503,
        "Service Temporarily Unavailable (simulated HTTP 503)",
        false);

    // Wire interactive input hook so clicking VML buttons updates live DOM via crane-mock RenderOps!
    m_mockHostPtr->setInputHook([this](bridge::TabId tabId, const bridge::InputEvent& ev) {
        if (m_session == nullptr || tabId != m_session->tabId()) {
            return;
        }
        if (ev.tag == bridge::InputEvent::Tag::Activate) {
            const lvgl::FyreNode* node = m_session->nodeStore().findNode(ev.nodeId);
            if (node == nullptr) return;
            const auto idAttr = node->attribute("id");
            if (!idAttr.has_value()) return;

            if (*idAttr == "counter-inc") {
                incrementCounter(1);
            } else if (*idAttr == "counter-dec") {
                incrementCounter(-1);
            } else if (*idAttr == "counter-reset") {
                incrementCounter(-m_counter);
            } else if (*idAttr == "preset-kiosk") {
                setTargetPreset(bridge::LvglTargetPreset::Kiosk);
            } else if (*idAttr == "preset-auto") {
                setTargetPreset(bridge::LvglTargetPreset::Automotive);
            } else if (*idAttr == "preset-watch") {
                setTargetPreset(bridge::LvglTargetPreset::Watch);
            } else if (*idAttr == "preset-tft") {
                setTargetPreset(bridge::LvglTargetPreset::IotTft);
            } else if (*idAttr == "preset-sim") {
                setTargetPreset(bridge::LvglTargetPreset::DesktopSim);
            } else if (*idAttr == "vss-toggle-theme") {
                toggleColorScheme();
            } else if (*idAttr == "toggle-reduced-motion") {
                toggleReducedMotion();
            } else if (*idAttr == "nav-alert") {
                m_mockHostPtr->emitDialog(bridge::DialogRequest{
                    101, tabId, bridge::DialogKind::Alert, "Native LVGL lv_msgbox Alert!", ""});
            } else if (*idAttr == "nav-confirm") {
                m_mockHostPtr->emitDialog(bridge::DialogRequest{
                    102, tabId, bridge::DialogKind::Confirm, "Confirm firmware reboot?", ""});
            } else if (*idAttr == "sim-offline") {
                m_mockHostPtr->simulateConnectionState(
                    tabId, bridge::ConnectionState::disconnected("Simulated link loss"));
            } else if (*idAttr == "sim-503") {
                m_session->navigate("https://fyre.local/offline-503");
            } else if (*idAttr == "bench-run") {
                (void)run200OpCommitBurst();
            }
        }
    });
}

bool ShowcaseController::start(std::string_view initialRoute) {
    if (m_engine->start() != bridge::Status::Ok) {
        return false;
    }
    m_session = m_engine->createTab("");
    if (m_session == nullptr) {
        return false;
    }
    navigateTo(initialRoute.empty() ? "/counter" : initialRoute);
    return true;
}

void ShowcaseController::mount(lv_obj_t* container, lv_group_t* focusGroup) {
    if (m_session != nullptr) {
        m_session->mount(container, focusGroup);
    }
}

void ShowcaseController::navigateTo(std::string_view routePath) {
    if (m_session == nullptr) {
        return;
    }
    std::string normalized(routePath);
    if (normalized.empty() || normalized.front() != '/') {
        normalized = "/" + normalized;
    }
    m_currentRoute = normalized;
    m_session->navigate("https://fyre.local" + normalized);

    // Extract & cache Tier-1/Tier-2 lifecycle templates from live `<head>` when present!
    if (!m_lastRenderedVml.empty()) {
        bridge::NodeId cursor = 1;
        const auto env = bridge::parseVmlEnvelope(m_lastRenderedVml, cursor);
        if (env.ok() && !env.envelope->lifecycleTemplates.empty()) {
            m_engine->lifecycleStore().updateFromLiveHead(
                "https://fyre.local" + normalized,
                env.envelope->lifecycleTemplates,
                &m_engine->diagnostics());
        }
    }
}

void ShowcaseController::setTargetPreset(bridge::LvglTargetPreset preset) {
    m_preset = preset;
    bridge::ClientProfile prof = bridge::makeLvglProfile(preset);
    prof.setParam("color-scheme", m_darkMode ? "dark" : "light");
    prof.setParam("reduced-motion", m_reducedMotion ? "true" : "false");
    m_engine->setClientProfile(std::move(prof));
    if (m_currentRoute == "/device-native") {
        navigateTo("/device-native");
    }
}

void ShowcaseController::toggleColorScheme() {
    m_darkMode = !m_darkMode;
    bridge::ClientProfile prof = m_engine->clientProfile();
    prof.setParam("color-scheme", m_darkMode ? "dark" : "light");
    m_engine->setClientProfile(std::move(prof));
    if (m_session != nullptr) {
        m_session->reload();
    }
}

void ShowcaseController::toggleReducedMotion() {
    m_reducedMotion = !m_reducedMotion;
    bridge::UserPreferences prefs = m_engine->preferences();
    prefs.reducedMotion = m_reducedMotion;
    m_engine->setPreferences(prefs);
}

void ShowcaseController::incrementCounter(int delta) {
    m_counter += delta;
    if (m_session == nullptr || m_currentRoute != "/counter") {
        return;
    }
    // Emit true incremental RenderOp::SetText diff on the counter label's text child!
    const auto tree = m_mockHostPtr->queryTabTree(m_session->tabId());
    if (!tree.has_value()) {
        return;
    }
    // Find node with id="counter-value" iteratively
    std::vector<const bridge::SubtreeNode*> stack;
    stack.push_back(&*tree);
    while (!stack.empty()) {
        const bridge::SubtreeNode* cur = stack.back();
        stack.pop_back();
        if (cur->attribute("id") == "counter-value") {
            if (!cur->children.empty() && cur->children.front().kind == bridge::NodeKind::Text) {
                const std::string nextTxt = "Count: " + std::to_string(m_counter);
                (void)m_mockHostPtr->emitOps(
                    m_session->tabId(),
                    {bridge::RenderOp::setText(cur->children.front().id, nextTxt)});
                return;
            }
        }
        for (const auto& c : cur->children) {
            stack.push_back(&c);
        }
    }
}

BenchmarkMetrics ShowcaseController::run200OpCommitBurst() {
    BenchmarkMetrics metrics;
    if (m_session == nullptr) {
        return metrics;
    }
    if (m_currentRoute != "/benchmark") {
        navigateTo("/benchmark");
    }

    // Locate the 20 bench row text node IDs
    const auto tree = m_mockHostPtr->queryTabTree(m_session->tabId());
    std::vector<bridge::NodeId> rowTextIds;
    if (tree.has_value()) {
        std::vector<const bridge::SubtreeNode*> stack;
        stack.push_back(&*tree);
        while (!stack.empty()) {
            const bridge::SubtreeNode* cur = stack.back();
            stack.pop_back();
            if (const auto id = cur->attribute("id"); id.has_value() && id->starts_with("bench-row-")) {
                if (!cur->children.empty() && cur->children.front().kind == bridge::NodeKind::Text) {
                    rowTextIds.push_back(cur->children.front().id);
                }
            }
            for (const auto& c : cur->children) {
                stack.push_back(&c);
            }
        }
    }

    // 1. Modifier cold parse vs LRU cache hit microbenchmark
    auto& parser = m_engine->modifierParser();
    parser.clearCache();
    constexpr std::string_view kSampleMod =
        ".pad_all(16).bg_color(#1e293b).radius(12).opacity(0.95)";
    const auto tCold0 = std::chrono::steady_clock::now();
    (void)parser.parse(kSampleMod, 999);
    const auto tCold1 = std::chrono::steady_clock::now();
    metrics.modifierColdParseUs =
        std::chrono::duration<double, std::micro>(tCold1 - tCold0).count();

    constexpr int kHitRuns = 100;
    const auto tHit0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kHitRuns; ++i) {
        (void)parser.parse(kSampleMod, 999);
    }
    const auto tHit1 = std::chrono::steady_clock::now();
    metrics.modifierLruHitUs =
        std::chrono::duration<double, std::micro>(tHit1 - tHit0).count() / kHitRuns;

    // 2. 2,000-depth iterative wire round-trip timing
    bridge::SubtreeNode deepLeaf;
    deepLeaf.id = 2000;
    deepLeaf.kind = bridge::NodeKind::Text;
    deepLeaf.textValue = "deep";
    bridge::SubtreeNode deep = std::move(deepLeaf);
    for (uint64_t i = 1999; i >= 1; --i) {
        bridge::SubtreeNode p;
        p.id = i;
        p.kind = bridge::NodeKind::Element;
        p.tagName = "VStack";
        p.children.push_back(std::move(deep));
        deep = std::move(p);
    }
    const auto tWire0 = std::chrono::steady_clock::now();
    bridge::WireEncoder enc;
    (void)enc.writeSubtreeNodeChecked(deep);
    bridge::WireDecoder dec(enc.bytes());
    bridge::SubtreeNode decoded;
    (void)dec.readSubtreeNode(decoded, true);
    const auto tWire1 = std::chrono::steady_clock::now();
    metrics.depth2000WireUs =
        std::chrono::duration<double, std::micro>(tWire1 - tWire0).count();

    // 3. 200-op RenderCommit burst (10 commits x 20 SetText ops = 200 ops)
    std::vector<double> commitLatencies;
    if (!rowTextIds.empty()) {
        constexpr int kCommits = 10;
        for (int c = 0; c < kCommits; ++c) {
            std::vector<bridge::RenderOp> ops;
            ops.reserve(rowTextIds.size());
            for (size_t r = 0; r < rowTextIds.size(); ++r) {
                ops.push_back(bridge::RenderOp::setText(
                    rowTextIds[r],
                    "Telemetry Row #" + std::to_string(r + 1) + " | frame " + std::to_string(c + 1)));
            }
            const auto t0 = std::chrono::steady_clock::now();
            (void)m_mockHostPtr->emitOps(m_session->tabId(), ops);
            const auto t1 = std::chrono::steady_clock::now();
            commitLatencies.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
            metrics.opCount += ops.size();
        }
    }

    if (!commitLatencies.empty()) {
        for (double us : commitLatencies) metrics.totalUs += us;
        metrics.avgUs = metrics.totalUs / static_cast<double>(commitLatencies.size());
        std::sort(commitLatencies.begin(), commitLatencies.end());
        metrics.p50Us = commitLatencies[commitLatencies.size() / 2];
        metrics.p95Us = commitLatencies[std::min(
            commitLatencies.size() - 1,
            static_cast<size_t>(commitLatencies.size() * 95 / 100))];
    }

    m_lastBench = metrics;
    return metrics;
}

std::string ShowcaseController::currentVmlSource() const {
    return m_lastRenderedVml;
}

std::string ShowcaseController::lvglVssSource() const {
    return lvglVssBody();
}

std::string ShowcaseController::tokensVssSource() const {
    return tokensVssBody();
}

bool ShowcaseController::copySourceTabToClipboard(int tabIndex) {
    std::string text;
    if (tabIndex == 0) text = currentVmlSource();
    else if (tabIndex == 1) text = lvglVssSource();
    else text = tokensVssSource();

    std::string escaped;
    escaped.reserve(text.size() + 16);
    for (char c : text) {
        if (c == '"') escaped += "\\\"";
        else if (c == '\\') escaped += "\\\\";
        else if (c == '\n') escaped += "\\n";
        else if (c == '\r') escaped += "\\r";
        else if (c == '\t') escaped += "\\t";
        else escaped.push_back(c);
    }

    std::string out;
    const auto st = m_engine->host().invokeCapability(
        "fyre.clipboard",
        "write",
        "{\"text\":\"" + escaped + "\"}",
        out);
    return st == bridge::Status::Ok && out.find("\"ok\":true") != std::string::npos;
}

} // namespace fyre::showcase
