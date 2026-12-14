#include "fyre/showcase/showcase_controller.h"

#include "fyre/bridge/bridge.hpp"
#include "fyre/bridge/wire_codec.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace fyre::showcase {

namespace {

std::string extractPathFromUrl(std::string_view url) {
    if (url.empty()) return "/counter";
    if (url.front() == '/') return std::string(url);
    const size_t schemeEnd = url.find("://");
    if (schemeEnd != std::string_view::npos) {
        const size_t pathPos = url.find('/', schemeEnd + 3);
        if (pathPos != std::string_view::npos) {
            return std::string(url.substr(pathPos));
        }
        return "/";
    }
    return "/" + std::string(url);
}

std::string formatDecimal1(double v) {
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(1) << v;
    return ss.str();
}

std::string xmlEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

} // namespace

const std::vector<ShowcaseRouteInfo>& ShowcaseController::allRoutes() {
    static const std::vector<ShowcaseRouteInfo> kRoutes = {
        {"/counter", "Counter & Overview", "01 Counter", false},
        {"/device-native", "Device-Native (Accept)", "02 Device", false},
        {"/vss", "View Style Sheets (VSS 1.1)", "03 VSS 1.1", false},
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
    lvgl::LvglTargetPreset initialPreset,
    std::filesystem::path cacheDir)
    : m_preset(initialPreset) {
    auto host = std::make_unique<bridge::LocalVmlMockHost>(lvgl::kDialectName);
    m_mockHostPtr = host.get();

    bridge::ClientProfile profile = lvgl::makeLvglProfile(initialPreset);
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
</vml>)VML");

    registerAllRoutesAndStylesheets();
}

ShowcaseController::~ShowcaseController() {
    if (m_engine) {
        m_engine->shutdown();
    }
}

void ShowcaseController::setOnRouteChanged(std::function<void(const std::string&)> cb) {
    m_onRouteChanged = std::move(cb);
}

void ShowcaseController::setOnThemeChanged(std::function<void(bool darkMode)> cb) {
    m_onThemeChanged = std::move(cb);
}

void ShowcaseController::updateElementTextById(std::string_view elementId, std::string newText) {
    if (m_session == nullptr) {
        return;
    }
    const auto tree = m_mockHostPtr->queryTabTree(m_session->tabId());
    if (!tree.has_value()) {
        return;
    }
    std::vector<const bridge::SubtreeNode*> stack{&*tree};
    while (!stack.empty()) {
        const bridge::SubtreeNode* cur = stack.back();
        stack.pop_back();
        if (cur->attribute("id") == elementId) {
            for (const auto& ch : cur->children) {
                if (ch.kind == bridge::NodeKind::Text) {
                    (void)m_mockHostPtr->emitOps(
                        m_session->tabId(),
                        {bridge::RenderOp::setText(ch.id, std::move(newText))});
                    return;
                }
            }
            // Fallback: update text attribute if element had no text child
            (void)m_mockHostPtr->emitOps(
                m_session->tabId(),
                {bridge::RenderOp::setAttribute(cur->id, "text", std::move(newText))});
            return;
        }
        for (const auto& c : cur->children) {
            stack.push_back(&c);
        }
    }
}

std::string ShowcaseController::formatFormSummary() const {
    std::ostringstream ss;
    ss << "Live ControlState: host=" << m_formHostname
       << " | HVAC=" << (m_formHvacOn ? "ON" : "OFF")
       << " | CAN=" << (m_formTelemetryOn ? "ON" : "OFF")
       << " | Temp=" << m_formTemp << "C"
       << " | Bright=" << m_formBrightness << "%"
       << " | Fan=" << m_formFan << "%"
       << " | Zone=" << m_formZone
       << " | Date=" << m_formDate;
    return ss.str();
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
       << "        <Text class=\"muted\">Spec-conformant Embedded Linux / MPU, kiosk, automotive, watch, and simulator client powered by VML 2.1, VSS 1.1, and LVGL 9.6.0.</Text>\n"
       << "      </Card>\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">Interactive Counter (RenderOp Diffs)</Heading>\n"
       << "        <Label id=\"counter-value\" style=\".text_font(32).text_color(#0284c7)\">Count: " << m_counter << "</Label>\n"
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
            <Label style=".text_font(28)">68 MPH | DRIVE</Label>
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
        <Text class="muted">Full pointer, touch, mousewheel scrolling, resizable viewport, and keypad simulation active.</Text>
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
       << "        <Text class=\"muted\" style=\".text_font(12)\">Accept: " << xmlEscape(acceptHeader) << "</Text>\n"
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
    <title>View Style Sheets (VSS 1.1)</title>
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
          <Heading level="2">VSS 1.1 Cascade on LVGL 9</Heading>
          <Badge class="accent-pill">@import + @layer</Badge>
          <Badge class="reset-demo">reset; verified</Badge>
        </HStack>
        <Text class="muted">Powered by external /styles/lvgl.vss (text/lvgl+vss), @import /styles/tokens.vss (text/vss), inline &lt;style&gt;, @media, &amp; nesting, var(), attr(), and lock-free @supports probing.</Text>
      </Card>
      <Card class="hero-card inline-accent" data-accent="#f97316">
        <Heading level="3">Dynamic attr(data-accent) + @supports Probe</Heading>
        <Text class="muted">This card border resolves from data-accent="#f97316" via VSS 1.1 Phase 2 cascade; green border above proves @supports (.bg_color(#38bdf8)) probed true.</Text>
        <HStack spacing="12">
          <Button id="vss-toggle-theme">Toggle Dark / Light (@media)</Button>
          <Arc value="82" min="0" max="100" interactive="false" style=".arc_color(#38bdf8).arc_width(10)"/>
        </HStack>
      </Card>
    </VStack>
  </body>
</vml>)VML";
}

std::string ShowcaseController::buildButtonsVml() const {
    std::ostringstream ss;
    ss << "<!doctype lvgl+vml>\n<vml>\n  <head>\n    <title>Buttons, Menus &amp; Actions</title>\n"
       << "    <link rel=\"stylesheet\" type=\"text/lvgl+vss\" href=\"/styles/lvgl.vss\"/>\n  </head>\n  <body>\n"
       << "    <VStack class=\"page\" spacing=\"12\">\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">Buttons, Menus &amp; Actions</Heading>\n"
       << "        <Text class=\"muted\">Native lv_button variants, semantic roles, disabled state, dropdown menus, and PascalCase Link elements.</Text>\n"
       << "      </Card>\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <HStack spacing=\"10\">\n"
       << "          <Button id=\"btn-primary\">Primary Action</Button>\n"
       << "          <Button id=\"btn-tonal\" variant=\"tonal\">Tonal Action</Button>\n"
       << "          <Button id=\"btn-outlined\" variant=\"outlined\">Outlined</Button>\n"
       << "          <Button id=\"btn-plain\" variant=\"plain\">Plain</Button>\n"
       << "          <Button id=\"btn-danger\" role=\"destructive\">Emergency Stop</Button>\n"
       << "          <Button id=\"btn-disabled\" disabled=\"true\">Locked</Button>\n"
       << "        </HStack>\n"
       << "        <Divider/>\n"
       << "        <HStack spacing=\"12\">\n"
       << "          <Dropdown id=\"mode-menu\" options=\"Normal,Eco,Sport,Track,Diagnostic\" selected=\"0\"/>\n"
       << "          <Link id=\"buttons-nav-link\" href=\"/navigation\">Jump to Navigation Stack</Link>\n"
       << "          <Badge class=\"accent-pill\">LVGL 9.6</Badge>\n"
       << "        </HStack>\n"
       << "        <Label id=\"btn-status\">Action: " << xmlEscape(m_lastButtonAction)
       << " (clicks: " << m_buttonClicks << ") | Drive Mode: " << xmlEscape(m_driveMode) << "</Label>\n"
       << "      </Card>\n"
       << "    </VStack>\n  </body>\n</vml>";
    return ss.str();
}

std::string ShowcaseController::buildFormsVml() const {
    std::ostringstream ss;
    ss << "<!doctype lvgl+vml>\n<vml>\n  <head>\n    <title>Forms &amp; Controls</title>\n"
       << "    <link rel=\"stylesheet\" type=\"text/lvgl+vss\" href=\"/styles/lvgl.vss\"/>\n  </head>\n  <body>\n"
       << "    <VStack class=\"page\" spacing=\"12\">\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">Forms &amp; Controls</Heading>\n"
       << "        <Text class=\"muted\">Unidirectional LVGL 9 input controls dispatching ControlState via EditControl with monotonic edit revisions without losing focus.</Text>\n"
       << "        <Text id=\"form-status\">" << xmlEscape(formatFormSummary()) << "</Text>\n"
       << "      </Card>\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <HStack spacing=\"14\">\n"
       << "          <TextField id=\"device-name\" value=\"" << xmlEscape(m_formHostname) << "\" placeholder=\"Device Hostname\"/>\n"
       << "          <TextField id=\"pin-code\" value=\"4821\" password=\"true\" placeholder=\"PIN\"/>\n"
       << "        </HStack>\n"
       << "        <TextArea id=\"notes\" value=\"" << xmlEscape(m_formNotes) << "\" placeholder=\"Operator notes\"/>\n"
       << "        <HStack spacing=\"16\">\n"
       << "          <Switch id=\"hvac-switch\" isOn=\"" << (m_formHvacOn ? "true" : "false") << "\"/>\n"
       << "          <Checkbox id=\"telemetry-cb\" checked=\"" << (m_formTelemetryOn ? "true" : "false") << "\" label=\"Stream CAN Telemetry\"/>\n"
       << "          <Spinbox id=\"temp-spin\" value=\"" << m_formTemp << "\" min=\"16\" max=\"30\" digits=\"2\"/>\n"
       << "        </HStack>\n"
       << "        <HStack spacing=\"16\">\n"
       << "          <Slider id=\"brightness-slider\" value=\"" << m_formBrightness << "\" in=\"0...100\"/>\n"
       << "          <Arc id=\"fan-arc\" value=\"" << m_formFan << "\" min=\"0\" max=\"100\" style=\".arc_color(#38bdf8).arc_width(10)\"/>\n"
       << "          <Roller id=\"zone-roller\" options=\"Zone A,Zone B,Zone C,Lobby\" selected=\"1\"/>\n"
       << "        </HStack>\n"
       << "        <Calendar id=\"maint-cal\" year=\"2026\" month=\"12\" day=\"13\"/>\n"
       << "      </Card>\n"
       << "    </VStack>\n  </body>\n</vml>";
    return ss.str();
}

std::string ShowcaseController::buildCollectionsVml() const {
    std::ostringstream ss;
    ss << "<!doctype lvgl+vml>\n<vml>\n  <head>\n    <title>Lists, Tables &amp; Collections</title>\n"
       << "    <link rel=\"stylesheet\" type=\"text/lvgl+vss\" href=\"/styles/lvgl.vss\"/>\n  </head>\n  <body>\n"
       << "    <VStack class=\"page\" spacing=\"12\">\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">Lists, Tables &amp; Collections</Heading>\n"
       << "        <Text class=\"muted\">Native lv_table telemetry grid, interactive ListItem rows, and TabView segments.</Text>\n"
       << "        <Label id=\"collection-status\">" << xmlEscape(m_collectionStatus) << "</Label>\n"
       << "      </Card>\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Table id=\"sensor-table\" headers=\"Node,Bus,Temp,Status\" data=\"MCU-01,SPI0,42C,OK;HMI-02,I2C1,38C,OK;BMS-03,CAN0,35C,OK\"/>\n"
       << "      </Card>\n"
       << "      <TabView id=\"collection-tabs\">\n"
       << "        <Tab title=\"Sensors\">\n"
       << "          <List>\n"
       << "            <ListItem id=\"item-1\" title=\"IMU-6050 Accelerometer\" subtitle=\"100 Hz | I2C0\"/>\n"
       << "            <ListItem id=\"item-2\" title=\"BME-280 Environmental\" subtitle=\"2 Hz | I2C1\"/>\n"
       << "          </List>\n"
       << "        </Tab>\n"
       << "        <Tab title=\"Actuators\">\n"
       << "          <List>\n"
       << "            <ListItem id=\"item-3\" title=\"PWM Fan Controller\" subtitle=\"65% duty cycle\"/>\n"
       << "            <ListItem id=\"item-4\" title=\"Haptic Linear Resonant Driver\" subtitle=\"175 Hz nominal\"/>\n"
       << "          </List>\n"
       << "        </Tab>\n"
       << "      </TabView>\n"
       << "    </VStack>\n  </body>\n</vml>";
    return ss.str();
}

std::string ShowcaseController::buildAnimationsVml() const {
    std::ostringstream ss;
    ss << "<!doctype lvgl+vml>\n<vml>\n  <head>\n    <title>Motion &amp; Animations</title>\n"
       << "    <link rel=\"stylesheet\" type=\"text/lvgl+vss\" href=\"/styles/lvgl.vss\"/>\n  </head>\n  <body>\n"
       << "    <VStack class=\"page\" spacing=\"12\">\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <Heading level=\"2\">Motion &amp; Reduced-Motion Sync</Heading>\n"
       << "        <Text class=\"muted\">Live lv_anim_t gauge sweeps, translating indicator bars, and spinners pause immediately when reduced-motion is toggled.</Text>\n"
       << "      </Card>\n"
       << "      <Card class=\"hero-card\">\n"
       << "        <HStack spacing=\"20\">\n"
       << "          <Spinner id=\"motion-spinner\" animTime=\"900\"/>\n"
       << "          <Arc id=\"motion-arc\" value=\"74\" min=\"0\" max=\"100\" interactive=\"false\" animate=\"true\" style=\".arc_color(#a855f7).arc_width(10).anim_time(250)\"/>\n"
       << "          <RoundedRectangle id=\"motion-rect\" width=\"120\" height=\"44\" cornerRadius=\"12\" fill=\"#0ea5e9\" animate=\"true\" style=\".anim_time(200)\"/>\n"
       << "        </HStack>\n"
       << "        <HStack spacing=\"12\">\n"
       << "          <Button id=\"toggle-reduced-motion\">Toggle Reduced Motion</Button>\n"
       << "          <Badge id=\"motion-status\" color=\"" << (m_reducedMotion ? "#f59e0b" : "#22c55e") << "\">"
       << (m_reducedMotion ? "Motion: REDUCED (Paused)" : "Motion: ACTIVE") << "</Badge>\n"
       << "        </HStack>\n"
       << "      </Card>\n"
       << "    </VStack>\n  </body>\n</vml>";
    return ss.str();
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
       << "          <Badge id=\"bench-p50\" color=\"#22c55e\">p50: " << m_lastBench.p50Us << " us</Badge>\n"
       << "          <Badge id=\"bench-p95\" color=\"#38bdf8\">p95: " << m_lastBench.p95Us << " us</Badge>\n"
       << "          <Badge id=\"bench-total\" color=\"#a855f7\">total: " << m_lastBench.totalUs << " us</Badge>\n"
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
        "/buttons",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            m_lastRenderedVml = buildButtonsVml();
            return m_lastRenderedVml;
        },
        true);

    (void)m_mockHostPtr->registerDynamicRoute(
        "/forms",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            m_lastRenderedVml = buildFormsVml();
            return m_lastRenderedVml;
        },
        true);

    (void)m_mockHostPtr->registerDynamicRoute(
        "/collections",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            m_lastRenderedVml = buildCollectionsVml();
            return m_lastRenderedVml;
        },
        true);

    (void)m_mockHostPtr->registerDynamicRoute(
        "/animations",
        [this](std::string_view, std::string_view, const bridge::ClientProfile&) {
            m_lastRenderedVml = buildAnimationsVml();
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
        "/indicators",
        "/layout",
        "/graphics",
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

    // Observe dialog responses so /navigation displays live Prompt / Confirm / Alert results!
    m_mockHostPtr->setDialogHook([this](uint64_t reqId, const bridge::DialogResponse& resp) {
        std::ostringstream ss;
        ss << "Last dialog #" << reqId << ": " << (resp.accepted ? "Accepted" : "Cancelled");
        if (resp.text.has_value() && !resp.text->empty()) {
            ss << " (\"" << *resp.text << "\")";
        }
        m_lastNavDialogStatus = ss.str();
        if (m_currentRoute == "/navigation") {
            updateElementTextById("nav-status", m_lastNavDialogStatus);
        }
    });

    // Wire interactive input hook so clicking VML buttons & editing controls mutates live DOM!
    m_mockHostPtr->setInputHook([this](bridge::TabId tabId, const bridge::InputEvent& ev) {
        if (m_session == nullptr || tabId != m_session->tabId()) {
            return;
        }
        const lvgl::FyreNode* node = m_session->nodeStore().findNode(ev.nodeId);
        if (node == nullptr) return;
        const auto idAttr = node->attribute("id");
        if (!idAttr.has_value()) return;

        if (ev.tag == bridge::InputEventTag::Activate) {
            if (*idAttr == "counter-inc") {
                incrementCounter(1);
            } else if (*idAttr == "counter-dec") {
                incrementCounter(-1);
            } else if (*idAttr == "counter-reset") {
                incrementCounter(-m_counter);
            } else if (*idAttr == "preset-kiosk") {
                setTargetPreset(lvgl::LvglTargetPreset::Kiosk);
            } else if (*idAttr == "preset-auto") {
                setTargetPreset(lvgl::LvglTargetPreset::Automotive);
            } else if (*idAttr == "preset-watch") {
                setTargetPreset(lvgl::LvglTargetPreset::Watch);
            } else if (*idAttr == "preset-tft") {
                setTargetPreset(lvgl::LvglTargetPreset::IotTft);
            } else if (*idAttr == "preset-sim") {
                setTargetPreset(lvgl::LvglTargetPreset::DesktopSim);
            } else if (*idAttr == "vss-toggle-theme") {
                toggleColorScheme();
            } else if (*idAttr == "toggle-reduced-motion") {
                toggleReducedMotion();
            } else if (*idAttr == "btn-primary" || *idAttr == "btn-tonal"
                       || *idAttr == "btn-outlined" || *idAttr == "btn-plain"
                       || *idAttr == "btn-danger") {
                ++m_buttonClicks;
                if (*idAttr == "btn-primary") m_lastButtonAction = "Primary Action";
                else if (*idAttr == "btn-tonal") m_lastButtonAction = "Tonal Action";
                else if (*idAttr == "btn-outlined") m_lastButtonAction = "Outlined Action";
                else if (*idAttr == "btn-plain") m_lastButtonAction = "Plain Action";
                else m_lastButtonAction = "Emergency Stop";
                updateElementTextById(
                    "btn-status",
                    "Action: " + m_lastButtonAction + " (clicks: " + std::to_string(m_buttonClicks)
                        + ") | Drive Mode: " + m_driveMode);
            } else if (*idAttr == "item-1" || *idAttr == "item-2"
                       || *idAttr == "item-3" || *idAttr == "item-4") {
                const std::string title(node->attribute("title").value_or(*idAttr));
                m_collectionStatus = "Selected Item: " + title;
                updateElementTextById("collection-status", m_collectionStatus);
            } else if (*idAttr == "nav-alert") {
                m_mockHostPtr->emitDialog(bridge::DialogRequest{
                    101, tabId, bridge::DialogKind::Alert, "Native LVGL lv_msgbox Alert!", ""});
            } else if (*idAttr == "nav-confirm") {
                m_mockHostPtr->emitDialog(bridge::DialogRequest{
                    102, tabId, bridge::DialogKind::Confirm, "Confirm firmware reboot?", ""});
            } else if (*idAttr == "nav-prompt") {
                m_mockHostPtr->emitDialog(bridge::DialogRequest{
                    103, tabId, bridge::DialogKind::Prompt, "Enter new device hostname:", m_formHostname});
            } else if (*idAttr == "nav-sheet") {
                m_session->presentSheet("https://fyre.local/navigation/sheet", "Diagnostics Sheet");
                updateElementTextById("nav-status", "Presented Sheet modal on lv_layer_top");
            } else if (*idAttr == "nav-cover") {
                m_session->presentFullScreenCover("https://fyre.local/navigation/cover", "Full Screen Inspector");
                updateElementTextById("nav-status", "Presented FullScreenCover modal on lv_layer_top");
            } else if (*idAttr == "sim-offline") {
                m_mockHostPtr->simulateConnectionState(
                    tabId, bridge::ConnectionState::disconnected("Simulated link loss"));
            } else if (*idAttr == "sim-503") {
                m_session->navigate("https://fyre.local/offline-503");
            } else if (*idAttr == "bench-run") {
                (void)run200OpCommitBurst();
            }
        } else if (ev.tag == bridge::InputEventTag::EditControl) {
            if (*idAttr == "mode-menu" && !ev.controlState.listValues.empty()) {
                m_driveMode = ev.controlState.listValues.front();
                updateElementTextById(
                    "btn-status",
                    "Action: " + m_lastButtonAction + " (clicks: " + std::to_string(m_buttonClicks)
                        + ") | Drive Mode: " + m_driveMode);
            } else if (*idAttr == "collection-tabs" && !ev.controlState.listValues.empty()) {
                m_collectionStatus = "Active Tab: " + ev.controlState.listValues.front();
                updateElementTextById("collection-status", m_collectionStatus);
            } else if (*idAttr == "device-name" && ev.controlState.tag == bridge::ControlStateSchema::Text) {
                m_formHostname = ev.controlState.textValue;
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "notes" && ev.controlState.tag == bridge::ControlStateSchema::Text) {
                m_formNotes = ev.controlState.textValue;
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "hvac-switch" && ev.controlState.tag == bridge::ControlStateSchema::Checked) {
                m_formHvacOn = ev.controlState.checkedValue;
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "telemetry-cb" && ev.controlState.tag == bridge::ControlStateSchema::Checked) {
                m_formTelemetryOn = ev.controlState.checkedValue;
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "temp-spin" && ev.controlState.tag == bridge::ControlStateSchema::Numeric) {
                m_formTemp = static_cast<int>(std::lround(ev.controlState.numericValue));
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "brightness-slider" && ev.controlState.tag == bridge::ControlStateSchema::Numeric) {
                m_formBrightness = static_cast<int>(std::lround(ev.controlState.numericValue));
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "fan-arc" && ev.controlState.tag == bridge::ControlStateSchema::Numeric) {
                m_formFan = static_cast<int>(std::lround(ev.controlState.numericValue));
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "zone-roller" && !ev.controlState.listValues.empty()) {
                m_formZone = ev.controlState.listValues.front();
                updateElementTextById("form-status", formatFormSummary());
            } else if (*idAttr == "maint-cal" && ev.controlState.tag == bridge::ControlStateSchema::Date) {
                m_formDate = ev.controlState.textValue;
                updateElementTextById("form-status", formatFormSummary());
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

    // Keep ShowcaseController + ShellState synced on EVERY navigation (including <Link>, <NavigationLink>, back, popToRoot)!
    m_session->setOnNavigationCallback([this](const bridge::NavigationEvent& ev) {
        const std::string path = extractPathFromUrl(ev.url);
        m_currentRoute = path;
        if (!m_lastRenderedVml.empty()) {
            bridge::NodeId cursor = 1;
            const auto env = bridge::parseVmlEnvelope(m_lastRenderedVml, cursor);
            if (env.has_value() && !env->lifecycleTemplates.empty()) {
                m_engine->lifecycleStore().ingestParsedTemplates(
                    ev.url,
                    env->lifecycleTemplates,
                    true);
            }
        }
        if (m_onRouteChanged) {
            m_onRouteChanged(m_currentRoute);
        }
    });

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
}

void ShowcaseController::setTargetPreset(lvgl::LvglTargetPreset preset) {
    m_preset = preset;
    bridge::ClientProfile prof = lvgl::makeLvglProfile(preset);
    prof.setParam("color-scheme", m_darkMode ? "dark" : "light");
    prof.setParam("reduced-motion", m_reducedMotion ? "true" : "false");
    m_engine->setClientProfile(std::move(prof));
    if (m_currentRoute == "/device-native") {
        navigateTo("/device-native");
    }
}

void ShowcaseController::setDarkMode(bool darkMode) {
    if (m_darkMode == darkMode) {
        return;
    }
    m_darkMode = darkMode;
    bridge::ClientProfile prof = m_engine->clientProfile();
    prof.setParam("color-scheme", m_darkMode ? "dark" : "light");
    m_engine->setClientProfile(std::move(prof));
    if (m_onThemeChanged) {
        m_onThemeChanged(m_darkMode);
    }
    if (m_session != nullptr) {
        m_session->reload();
    }
}

void ShowcaseController::toggleColorScheme() {
    setDarkMode(!m_darkMode);
}

void ShowcaseController::toggleReducedMotion() {
    m_reducedMotion = !m_reducedMotion;
    bridge::UserPreferences prefs = m_engine->preferences();
    prefs.reducedMotion = m_reducedMotion;
    m_engine->setPreferences(prefs);
    if (m_currentRoute == "/animations") {
        updateElementTextById(
            "motion-status",
            m_reducedMotion ? "Motion: REDUCED (Paused)" : "Motion: ACTIVE");
    }
}

void ShowcaseController::incrementCounter(int delta) {
    m_counter += delta;
    if (m_session == nullptr || m_currentRoute != "/counter") {
        return;
    }
    updateElementTextById("counter-value", "Count: " + std::to_string(m_counter));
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
        std::vector<const bridge::SubtreeNode*> stack{&*tree};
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
    (void)enc.writeSubtreeNode(deep);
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

    // Live incremental update of p50 / p95 / total badges right on /benchmark!
    updateElementTextById("bench-p50", "p50: " + formatDecimal1(metrics.p50Us) + " us");
    updateElementTextById("bench-p95", "p95: " + formatDecimal1(metrics.p95Us) + " us");
    updateElementTextById("bench-total", "total: " + formatDecimal1(metrics.totalUs) + " us");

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
    std::string payload;
    if (tabIndex == 0) payload = currentVmlSource();
    else if (tabIndex == 1) payload = lvglVssSource();
    else payload = tokensVssSource();

    std::string escaped;
    escaped.reserve(payload.size() + 32);
    escaped += R"({"text":")";
    for (unsigned char c : payload) {
        switch (c) {
        case '"': escaped += "\\\""; break;
        case '\\': escaped += "\\\\"; break;
        case '\n': escaped += "\\n"; break;
        case '\r': escaped += "\\r"; break;
        case '\t': escaped += "\\t"; break;
        default:
            if (c >= 0x20u) escaped.push_back(static_cast<char>(c));
            break;
        }
    }
    escaped += "\"}";

    std::string result;
    return m_engine->host().invokeCapability("fyre.clipboard", "write", escaped, result)
        == bridge::Status::Ok;
}

} // namespace fyre::showcase
