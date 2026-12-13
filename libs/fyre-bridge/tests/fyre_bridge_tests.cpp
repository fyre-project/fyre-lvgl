#include "fyre/bridge/bridge.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

using namespace fyre::bridge;

struct RecordingDelegate final : public FyreEngineHostDelegate {
    std::vector<RenderCommit> commits;
    std::vector<NavigationEvent> navs;
    std::vector<DialogRequest> dialogs;
    std::vector<ConsoleMessage> consoles;
    std::vector<NavigationFailure> failures;
    std::vector<ConnectionState> connStates;
    std::vector<FontFacePayload> fontFaces;

    void onRenderCommit(TabId, const RenderCommit& commit) override { commits.push_back(commit); }
    void onNavigation(TabId, const NavigationEvent& event) override { navs.push_back(event); }
    void onDialogRequest(TabId, const DialogRequest& request) override { dialogs.push_back(request); }
    void onConsole(TabId, const ConsoleMessage& message) override { consoles.push_back(message); }
    void onNavigationFailure(TabId, const NavigationFailure& failure) override { failures.push_back(failure); }
    void onConnectionState(TabId, const ConnectionState& state) override { connStates.push_back(state); }
    void onFontFace(TabId, const FontFacePayload& fontFace) override { fontFaces.push_back(fontFace); }
};

void testVersionAndWireControlStates() {
    EXPECT(craneMockVersion() == "0.2.0");

    const std::vector<ControlState> states = {
        ControlState::none(),
        ControlState::text("hello LVGL", 1, 5),
        ControlState::checked(true),
        ControlState::selection({"kiosk", "automotive"}),
        ControlState::numeric(42.5, 0.0, 100.0, 0.5),
        ControlState::date("2026-12-13"),
        ControlState::multiDate({"2026-12-13", "2026-12-14"}),
        ControlState::color("#38bdf8"),
    };

    for (const ControlState& s : states) {
        WireEncoder enc;
        enc.writeControlState(s);
        WireDecoder dec(enc.bytes());
        ControlState out;
        EXPECT(dec.readControlState(out));
        EXPECT(dec.remaining() == 0);
        EXPECT(out == s);
    }
}

void testWireAllRenderOpsAndInputEvents() {
    SubtreeNode root;
    root.id = std::numeric_limits<NodeId>::max();
    root.kind = NodeKind::Element;
    root.tagName = "VStack";
    root.attributes = {{"id", "root"}, {"class", "shell"}};

    SubtreeNode child;
    child.id = 2;
    child.kind = NodeKind::Text;
    child.textValue = "Embedded UI";
    root.children.push_back(std::move(child));

    RenderCommit commit;
    commit.tabId = 7;
    commit.sequence = 1;
    commit.timestampNs = 123456789ull;
    commit.styleTable = {".bg_color(#0f172a)", ".pad_all(12)"};
    commit.ops = {
        RenderOp::resetDocument(root),
        RenderOp::insertSubtree(root.id, std::nullopt, SubtreeNode{}),
        RenderOp::removeNode(99),
        RenderOp::setAttribute(2, "aria-label", "Status"),
        RenderOp::removeAttribute(2, "aria-label"),
        RenderOp::setText(2, "Updated"),
        RenderOp::setControlState(2, ControlState::numeric(77.25, 0.0, 100.0, 1.0)),
        RenderOp::setFocus(2),
        RenderOp::setInteractionStates(2, InteractionBits::kFocus | InteractionBits::kHover),
        RenderOp::scrollTo(2, 12.5, 64.0, true),
        RenderOp::scrollIntoView(2, ScrollAnchor::Center, false),
        RenderOp::setResolvedStyles(2, std::vector<std::string>{".radius(8)"}),
        RenderOp::setInternedStyles(2, {0u, 1u}),
    };
    commit.ops[1].subtree.id = 3;
    commit.ops[1].subtree.tagName = "Label";

    WireEncoder enc;
    enc.writeRenderCommit(commit);
    WireDecoder dec(enc.bytes());
    RenderCommit decoded;
    EXPECT(dec.readRenderCommit(decoded));
    EXPECT(dec.remaining() == 0);
    EXPECT(decoded.tabId == 7);
    EXPECT(decoded.ops.size() == 13);
    EXPECT(decoded.ops[0].subtree.id == std::numeric_limits<NodeId>::max());
    EXPECT(decoded.ops[9].scrollX == 12.5 && decoded.ops[9].scrollY == 64.0);
    EXPECT(decoded.ops[12].styleIndices.size() == 2);

    const auto json = wireToJson(WireKind::RenderCommit, enc.bytes());
    EXPECT(json.has_value());
    EXPECT(json->find("\"sequence\":1") != std::string::npos);

    const std::vector<InputEvent> inputs = {
        InputEvent::activate(42),
        InputEvent::editControl(43, ControlState::checked(true)),
        InputEvent::keyEvent(44, "Enter", "Enter", true, 0),
        InputEvent::ime(45, ImePhase::Update, "kanji"),
        InputEvent::focus(46),
        InputEvent::hover(47, true),
        InputEvent::customEvent(48, "dialRotate", R"({"delta":1})"),
        InputEvent::attributeMutation(49, "open", "false", "openChanged", R"({"value":false})"),
    };
    for (const InputEvent& ev : inputs) {
        WireEncoder ie;
        ie.writeInputEvent(ev);
        WireDecoder id(ie.bytes());
        InputEvent out;
        EXPECT(id.readInputEvent(out));
        EXPECT(id.remaining() == 0);
        EXPECT(out == ev);
    }
}

void test2000DepthStackSafetyAndDagRejection() {
    constexpr size_t kDepth = 2050;
    SubtreeNode leaf;
    leaf.id = kDepth;
    leaf.kind = NodeKind::Text;
    leaf.textValue = "deep-leaf";

    SubtreeNode current = std::move(leaf);
    for (size_t i = kDepth - 1; i >= 1; --i) {
        SubtreeNode parent;
        parent.id = i;
        parent.kind = NodeKind::Element;
        parent.tagName = "VStack";
        parent.children.push_back(std::move(current));
        current = std::move(parent);
    }

    EXPECT(current.maxDepth() == kDepth);
    EXPECT(current.nodeCount() == kDepth);
    EXPECT(!current.hasDuplicateOrInvalidIds());

    WireEncoder enc;
    EXPECT(enc.writeSubtreeNodeChecked(current));

    WireDecoder dec(enc.bytes());
    SubtreeNode roundTrip;
    EXPECT(dec.readSubtreeNode(roundTrip, true));
    EXPECT(roundTrip.maxDepth() == kDepth);
    EXPECT(roundTrip.findById(kDepth) != nullptr);

    // Duplicate ID / DAG check
    SubtreeNode dupRoot;
    dupRoot.id = 10;
    dupRoot.tagName = "VStack";
    SubtreeNode c1;
    c1.id = 20;
    c1.tagName = "Label";
    SubtreeNode c2;
    c2.id = 20;
    c2.tagName = "Label";
    dupRoot.children.push_back(std::move(c1));
    dupRoot.children.push_back(std::move(c2));

    EXPECT(dupRoot.hasDuplicateOrInvalidIds());
    WireEncoder dupEnc;
    EXPECT(!dupEnc.writeSubtreeNodeChecked(dupRoot));

    WireEncoder rawDupEnc;
    rawDupEnc.writeSubtreeNode(dupRoot);
    WireDecoder dupDec(rawDupEnc.bytes());
    SubtreeNode rejected;
    EXPECT(!dupDec.readSubtreeNode(rejected, true));
}

void testAcceptHeaderAndLegacyAlias() {
    const ClientProfile autoProf = makeLvglProfile(LvglTargetPreset::Automotive);
    const auto header = formatAcceptHeader(autoProf);
    EXPECT(header.has_value());
    EXPECT(header->find("text/lvgl+vml") != std::string::npos);
    EXPECT(header->find("target=automotive") != std::string::npos);
    EXPECT(header->find("encoder=true") != std::string::npos);

    const auto parsed = parseAcceptHeader(*header, "lvgl");
    EXPECT(parsed.has_value());
    EXPECT(parsed->profile.dialect == "lvgl");
    EXPECT(parsed->profile.param("target") == "automotive");
    EXPECT(parsed->profile.param("width") == "1280");
    EXPECT(parsed->profile.param("height") == "480");

    // Legacy alias `application/lvgl+vml` must be accepted on parse
    const auto legacy = parseAcceptHeader(
        "text/html; q=0.5, application/lvgl+vml; target=watch; screen-shape=round; q=0.9",
        "lvgl");
    EXPECT(legacy.has_value());
    EXPECT(std::abs(legacy->quality - 0.9) < 1e-9);
    EXPECT(legacy->profile.param("target") == "watch");
    EXPECT(legacy->profile.param("screen-shape") == "round");
}

void testGeometryAll14Apis() {
    GeometrySnapshot g;
    g.updateViewport(ViewportMetrics{1024.0, 600.0, 1.0, 60.0});
    const auto vp = g.viewport();
    EXPECT(vp.width == 1024.0 && vp.height == 600.0);

    g.updateNode(
        10,
        Rect{20.0, 30.0, 200.0, 80.0},
        true,
        5,
        ScrollMetrics{0.0, 12.0, 200.0, 400.0, 200.0, 80.0},
        "Button Title");
    EXPECT(g.trackedCount() == 1);
    EXPECT(g.isRendered(10));
    const auto box = g.layoutBox(10);
    EXPECT(box.has_value() && box->x == 20.0 && box->width == 200.0);
    const auto hit = g.hitTest(50.0, 50.0);
    EXPECT(hit.has_value() && *hit == 10);
    const auto txt = g.renderedText(10);
    EXPECT(txt.has_value() && *txt == "Button Title");
    g.updateScroll(10, ScrollMetrics{0.0, 48.0, 200.0, 400.0, 200.0, 80.0});
    const auto sc = g.scrollPosition(10);
    EXPECT(sc.has_value() && sc->offsetY == 48.0);
    g.removeNode(10);
    EXPECT(g.trackedCount() == 0);
    g.reset();
    EXPECT(g.trackedCount() == 0);
}

void testDialectManifestAndHooks() {
    LocalVmlMockHost host("lvgl");
    RecordingDelegate delegate;
    host.setDelegate(&delegate);

    DialectManifest manifest;
    manifest.dialect = "lvgl";
    manifest.contentType = "text/lvgl+vml";
    manifest.vssMediaType = "text/lvgl+vss";
    manifest.elements = {
        ElementDefinitionSpec{"VStack", {"spacing"}, false, ControlStateSchema::None, "group", {}, false, {}, {}, {}},
        ElementDefinitionSpec{"Link", {"href"}, false, ControlStateSchema::None, "link", {}, false, {}, {}, {"activate"}},
        ElementDefinitionSpec{"Title", {}, false, ControlStateSchema::None, "heading", {}, false, {}, {}, {}},
        ElementDefinitionSpec{"Slider", {"value", "min", "max"}, true, ControlStateSchema::Numeric, "slider", {}, false, {"value"}, {}, {"change"}},
    };
    manifest.modifiers = {"bg_color", "pad_all", "radius"};
    manifest.nativeFunctions = {"ping"};
    manifest.capabilityIds = {"fyre.clipboard"};

    EXPECT(host.registerDialectManifest(manifest) == Status::Ok);
    const auto queried = host.queryDialectManifest();
    EXPECT(queried.has_value());
    EXPECT(queried->dialect == "lvgl");
    EXPECT(queried->elements.size() == 4);

    // Reject all 8 exact lowercase reserved envelope tags
    const std::vector<std::string> reserved = {
        "vml", "head", "body", "script", "style", "link", "title", "meta"
    };
    for (const std::string& badTag : reserved) {
        DialectManifest bad = manifest;
        bad.elements.push_back(ElementDefinitionSpec{badTag, {}, false, ControlStateSchema::None, "", {}, false, {}, {}, {}});
        EXPECT(host.registerDialectManifest(bad) == Status::InvalidArgument);
    }

    // Capability & NativeFunction hooks
    host.registerCapabilityId("fyre.clipboard");
    host.setCapabilityHook([](std::string_view cid, std::string_view meth, std::string_view payload) {
        return std::string("{\"cap\":\"") + std::string(cid) + "\",\"m\":\"" + std::string(meth)
            + "\",\"p\":" + (payload.empty() ? "null" : std::string(payload)) + "}";
    });
    host.setNativeFunctionHook([](TabId, NodeId nid, std::string_view fn, std::string_view arg) {
        return std::string("{\"node\":") + std::to_string(nid) + ",\"fn\":\"" + std::string(fn)
            + "\",\"arg\":" + (arg.empty() ? "null" : std::string(arg)) + "}";
    });

    EXPECT(host.start() == Status::Ok);
    TabId hostTab = 0;
    EXPECT(host.createTab("", hostTab) == Status::Ok);

    std::string capOut;
    EXPECT(host.invokeCapability("fyre.clipboard", "read", "{}", capOut) == Status::Ok);
    EXPECT(capOut.find("\"cap\":\"fyre.clipboard\"") != std::string::npos);

    std::string fnOut;
    EXPECT(host.invokeNativeFunction(hostTab, 99, "ping", R"({"n":1})", fnOut) == Status::Ok);
    EXPECT(fnOut.find("\"fn\":\"ping\"") != std::string::npos);

    // DevTools lifecycle
    DevToolsInfo info;
    EXPECT(host.startDevTools(DevToolsOptions{true, "127.0.0.1", 0, true, 0}, info) == Status::Ok);
    EXPECT(info.active);
    const auto queriedDt = host.queryDevToolsInfo();
    EXPECT(queriedDt.has_value() && queriedDt->active);
    host.stopDevTools();

    // All 7 Host Events via ProgrammaticMockHost
    ProgrammaticMockHost prog("lvgl");
    RecordingDelegate progDel;
    prog.setDelegate(&progDel);
    EXPECT(prog.start() == Status::Ok);
    TabId tid = 0;
    EXPECT(prog.createTab("", tid) == Status::Ok);
    EXPECT(prog.loadVml(tid, "https://fyre.local/test", "<!doctype lvgl+vml><vml><body><VStack><Label>Hi</Label></VStack></body></vml>") == Status::Ok);
    prog.emitDialog(DialogRequest{1, tid, DialogKind::Confirm, "Continue?", ""});
    prog.emitConsole(ConsoleLevel::Warning, "hello console");
    prog.emitNavigationFailure(tid, NavigationFailure{tid, "https://fyre.local/fail", "offline", 503, true});
    prog.simulateConnectionState(tid, ConnectionState::disconnected("link down"));
    prog.emitFontFace(FontFacePayload{"Inter", "https://fyre.local/inter.ttf", 400, FontStyle::Normal, FontDisplay::Swap, std::nullopt, "ttf"});

    EXPECT(!progDel.commits.empty());
    EXPECT(!progDel.navs.empty());
    EXPECT(progDel.dialogs.size() == 1);
    EXPECT(progDel.consoles.size() == 1);
    EXPECT(progDel.failures.size() == 1);
    EXPECT(!progDel.connStates.empty());
    EXPECT(progDel.fontFaces.size() == 1);
}

} // namespace

int main() {
    testVersionAndWireControlStates();
    testWireAllRenderOpsAndInputEvents();
    test2000DepthStackSafetyAndDagRejection();
    testAcceptHeaderAndLegacyAlias();
    testGeometryAll14Apis();
    testDialectManifestAndHooks();

    std::cout << "fyre_bridge_tests: " << g_passed << " assertions passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
