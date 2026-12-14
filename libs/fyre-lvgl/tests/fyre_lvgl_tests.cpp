#include "fyre/lvgl/runtime.h"

#include <lvgl.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] fyre_lvgl_tests.cpp:" << line << ": " << expr << "\n";
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

using namespace fyre::bridge;
using namespace fyre::lvgl;

void noopFlush(lv_display_t* disp, const lv_area_t*, uint8_t*) {
    lv_display_flush_ready(disp);
}

struct HeadlessLvglFixture {
    lv_display_t* disp = nullptr;
    std::vector<uint8_t> fb;
    lv_group_t* group = nullptr;

    HeadlessLvglFixture(int w = 800, int h = 600) {
        if (!lv_is_initialized()) {
            lv_init();
        }
        disp = lv_display_create(w, h);
        lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
        fb.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 0u);
        lv_display_set_buffers(disp, fb.data(), nullptr, static_cast<uint32_t>(fb.size()), LV_DISPLAY_RENDER_MODE_DIRECT);
        lv_display_set_flush_cb(disp, noopFlush);
        group = lv_group_create();
    }

    ~HeadlessLvglFixture() {
        if (group != nullptr) {
            lv_group_delete(group);
        }
        if (disp != nullptr) {
            lv_display_delete(disp);
        }
    }

    lv_obj_t* screen() const { return lv_display_get_screen_active(disp); }
};

void testDialectManifestAndBootImmutability() {
    auto host = std::make_unique<LocalVmlMockHost>("lvgl");
    auto* rawHost = host.get();
    FyreEngine engine(std::move(host));
    engine.diagnostics().setMirrorToStderr(false);

    // Register custom view, throwing view, custom modifier, and native function BEFORE start()
    ElementDefinitionSpec badgeSpec;
    badgeSpec.tagName = "CustomTelemetryCard";
    badgeSpec.observedAttributes = {"metric"};
    badgeSpec.defaultAriaRole = "region";
    EXPECT(engine.registerView("CustomTelemetryCard", badgeSpec, [](const ViewBuildContext& ctx) {
        return lv_obj_create(ctx.parentObj);
    }));

    EXPECT(engine.registerModifier("neonGlow", [](const ParsedModifierCall&, const FyreNode&, lv_obj_t* obj) {
        lv_obj_set_style_border_width(obj, 3, LV_PART_MAIN);
        return true;
    }));

    EXPECT(engine.registerFunction("echoFn", [](TabId, NodeId, std::string_view arg) {
        return std::string(arg);
    }));

    // Reject all 9 exact lowercase reserved envelope tags
    const std::vector<std::string> reserved = {
        "vml", "head", "body", "script", "style", "link", "title", "meta", "template"
    };
    for (const std::string& bad : reserved) {
        ElementDefinitionSpec s;
        s.tagName = bad;
        EXPECT(!engine.registerView(bad, s, [](const ViewBuildContext& ctx) { return lv_obj_create(ctx.parentObj); }));
    }

    // PascalCase <Link> and <Title> MUST be accepted as built-in dialect elements
    EXPECT(engine.registry().lookupView("Link") != nullptr);
    EXPECT(engine.registry().lookupView("Title") != nullptr);
    EXPECT(engine.registry().lookupView("link") == nullptr);
    EXPECT(engine.registry().suggestTagName("link") == "Link");
    EXPECT(engine.registry().suggestTagName("vstack") == "VStack");

    EXPECT(engine.start() == Status::Ok);
    EXPECT(engine.registry().isFrozen());

    // Post-start registration MUST be rejected (boot-time immutability SPEC.md §3.5)
    ElementDefinitionSpec lateSpec;
    lateSpec.tagName = "LateWidget";
    EXPECT(!engine.registerView("LateWidget", lateSpec, [](const ViewBuildContext& ctx) { return lv_obj_create(ctx.parentObj); }));
    EXPECT(!engine.registerModifier("lateMod", [](const ParsedModifierCall&, const FyreNode&, lv_obj_t*) { return true; }));

    // Verify queried manifest from crane-mock (CRANE_QUERY_DIALECT_MANIFEST=14) & wireToJson(6)
    const auto queried = rawHost->queryDialectManifest();
    EXPECT(queried.has_value());
    EXPECT(queried->dialect == "lvgl");
    EXPECT(queried->contentType == "text/lvgl+vml");
    EXPECT(queried->vssMediaType == "text/lvgl+vss");
    EXPECT(queried->elements.size() >= 54);

    bool foundCustom = false;
    bool foundLink = false;
    bool foundTitle = false;
    for (const auto& el : queried->elements) {
        if (el.tagName == "CustomTelemetryCard") foundCustom = true;
        if (el.tagName == "Link") foundLink = true;
        if (el.tagName == "Title") foundTitle = true;
    }
    EXPECT(foundCustom && foundLink && foundTitle);

    WireEncoder enc;
    enc.writeDialectManifest(*queried);
    const auto json = wireToJson(WireJsonKind::DialectManifest, enc.bytes());
    EXPECT(json.has_value());
    EXPECT(json->find("CustomTelemetryCard") != std::string::npos);
}

void testCommitSequencing2000DepthAndDag() {
    FyreNodeStore store;

    // 1. Sequence == 0 rejected
    RenderCommit zeroSeq;
    zeroSeq.sequence = 0;
    const auto rZero = store.applyCommit(zeroSeq);
    EXPECT(!rZero.applied && rZero.needsResync && rZero.diagnosticCode == "FYRE-BRIDGE-001");

    // 2. 2,000-depth iterative ResetDocument, snapshot, and teardown
    constexpr uint64_t kDepth = 2020;
    SubtreeNode leaf;
    leaf.id = kDepth;
    leaf.kind = NodeKind::Text;
    leaf.textValue = "bottom";
    SubtreeNode root = std::move(leaf);
    for (uint64_t i = kDepth - 1; i >= 1; --i) {
        SubtreeNode p;
        p.id = i;
        p.kind = NodeKind::Element;
        p.tagName = "VStack";
        p.children.push_back(std::move(root));
        root = std::move(p);
    }

    RenderCommit c1;
    c1.sequence = std::numeric_limits<uint64_t>::max();
    c1.ops.push_back(RenderOp::resetDocument(std::move(root)));
    const auto r1 = store.applyCommit(c1);
    EXPECT(r1.applied && r1.documentReset);
    EXPECT(store.nodeCount() == kDepth);

    // Snapshot depth 2,020 iteratively
    const FyreNodeSnapshot snap = store.captureSnapshot("k-deep", "https://fyre.local/deep", "Deep");
    EXPECT(snap.nodes.size() == kDepth);

    // 3. u64::MAX -> 1 wraparound MUST succeed!
    RenderCommit cWrap;
    cWrap.sequence = 1;
    cWrap.ops.push_back(RenderOp::setText(kDepth, "bottom-updated"));
    const auto rWrap = store.applyCommit(cWrap);
    EXPECT(rWrap.applied && !rWrap.needsResync);
    EXPECT(store.findNode(kDepth)->textValue == "bottom-updated");

    // 4. Sequence gap MUST reject & trigger resync with FYRE-BRIDGE-001
    RenderCommit cGap;
    cGap.sequence = 5;
    cGap.ops.push_back(RenderOp::setText(kDepth, "stale"));
    const auto rGap = store.applyCommit(cGap);
    EXPECT(!rGap.applied && rGap.needsResync && rGap.diagnosticCode == "FYRE-BRIDGE-001");

    // 5. Intra-subtree duplicate ID / DAG rejection
    SubtreeNode dupRoot;
    dupRoot.id = 100;
    dupRoot.tagName = "VStack";
    SubtreeNode d1;
    d1.id = 200;
    d1.tagName = "Label";
    SubtreeNode d2;
    d2.id = 200;
    d2.tagName = "Label";
    dupRoot.children.push_back(std::move(d1));
    dupRoot.children.push_back(std::move(d2));

    RenderCommit cDup;
    cDup.sequence = 2;
    cDup.ops.push_back(RenderOp::resetDocument(std::move(dupRoot)));
    const auto rDup = store.applyCommit(cDup);
    EXPECT(!rDup.applied && rDup.needsResync && rDup.diagnosticCode == "FYRE-BRIDGE-001");

    // 6. Out-of-bounds style_table index emits FYRE-BRIDGE-001 safely without crash
    RenderCommit cOob;
    cOob.sequence = 2;
    cOob.styleTable = {".pad_all(8)"};
    cOob.ops.push_back(RenderOp::setInternedStyles(1, {0u, 99u}));
    const auto rOob = store.applyCommit(cOob);
    EXPECT(rOob.applied && rOob.diagnosticCode == "FYRE-BRIDGE-001");
    EXPECT(store.findNode(1)->resolvedStyleStatements->size() == 1);

    store.clear();
    store.shrinkIfNeeded();
    EXPECT(store.nodeCount() == 0);
}

void testAdversarialModifierFuzzAndLru() {
    FyreDiagnostics diag;
    diag.setMirrorToStderr(false);
    ModifierParser parser;

    // 1. > 32 KiB rejected immediately & bypasses LRU cache
    const std::string huge(ModifierParser::kMaxInputBytes + 64, 'a');
    const auto rHuge = parser.parse(huge, 1, &diag, "<Box#1>");
    EXPECT(rHuge.hadBudgetOrSyntaxError);
    EXPECT(parser.cacheSize() == 0);

    // 2. > 128 modifiers capped with FYRE-MOD-004
    std::string manyMods;
    for (int i = 0; i < 150; ++i) {
        manyMods += ".pad_all(4)";
    }
    const auto rMany = parser.parse(manyMods, 1, &diag, "<Box#2>");
    EXPECT(rMany.hadBudgetOrSyntaxError);
    EXPECT(rMany.calls.size() == ModifierParser::kMaxModifiersPerStyle);

    // 3. > 64 nesting depth aborted cleanly
    std::string deepParens = ".bg_color(";
    for (int i = 0; i < 80; ++i) deepParens += "(";
    deepParens += "#fff";
    for (int i = 0; i < 80; ++i) deepParens += ")";
    deepParens += ")";
    const auto rDepth = parser.parse(deepParens, 1, &diag, "<Box#3>");
    EXPECT(rDepth.hadBudgetOrSyntaxError);

    // 4. Disallowed host-language constructs, trailing closures, and forbidden $ syntax rejected
    EXPECT(parser.parse("struct Evil { let x = 1; }", 1, &diag).hadBudgetOrSyntaxError);
    EXPECT(parser.parse("func hack() { }", 1, &diag).hadBudgetOrSyntaxError);
    EXPECT(parser.parse(".on_click() { doBad(); }", 1, &diag).hadBudgetOrSyntaxError);
    EXPECT(parser.parse(".text_font(\"unterminated", 1, &diag).hadBudgetOrSyntaxError);
    EXPECT(parser.parse(".sheet(isPresented: $openModal)", 1, &diag).hadBudgetOrSyntaxError);

    // 5. 512-entry LRU cache + modifierGeneration invalidation + attr() bypass
    parser.clearCache();
    const auto miss = parser.parse(".bg_color(#1e293b).pad_all(12)", 1, &diag);
    EXPECT(!miss.fromCache && miss.calls.size() == 2);
    const auto hit = parser.parse(".bg_color(#1e293b).pad_all(12)", 1, &diag);
    EXPECT(hit.fromCache);
    const auto genMiss = parser.parse(".bg_color(#1e293b).pad_all(12)", 2, &diag);
    EXPECT(!genMiss.fromCache);

    const auto attrCall = parser.parse(".bg_color(attr(data-bg, #000))", 2, &diag);
    EXPECT(attrCall.hasDynamicAttr && !attrCall.fromCache);

    for (int i = 0; i < 600; ++i) {
        (void)parser.parse(".pad_all(" + std::to_string(i) + ")", 3, nullptr);
    }
    EXPECT(parser.cacheSize() == ModifierParser::kLruCapacity);

    // 6. VSS §11 context partitioning & intra-statement barrier (FYRE-MOD-003)
    diag.resetDeduplication();
    diag.clearHistory();
    // Cross-statement: generic stmt + text stmt -> partitioned cleanly without violation!
    const auto cross = parser.parseAndPartitionStatements(
        {".pad_all(8)", ".text_color(#38bdf8)"}, "Label", {}, 1, &diag, "<Label#1>");
    EXPECT(cross.size() == 2);
    EXPECT(cross[0].name == "text_color"); // context-specific moved ahead of generic
    EXPECT(cross[1].name == "pad_all");

    // Intra-statement barrier violation: generic THEN context-specific in ONE statement -> FYRE-MOD-003!
    const auto intra = parser.parseAndPartitionStatements(
        {".pad_all(8).text_color(#38bdf8)"}, "Label", {}, 1, &diag, "<Label#2>");
    EXPECT(intra.size() == 1 && intra[0].name == "pad_all");

    // Incompatible element context: arc_color on VStack -> FYRE-MOD-003!
    const auto wrongTag = parser.parseAndPartitionStatements(
        {".arc_color(#38bdf8)"}, "VStack", {}, 1, &diag, "<VStack#3>");
    EXPECT(wrongTag.empty());

    bool sawMod003 = false;
    for (const auto& ev : diag.recentEvents()) {
        if (ev.code == DiagCode::kModContextViolation) sawMod003 = true;
    }
    EXPECT(sawMod003);

    // 7. SafeAttributes adversarial fuzzing
    EXPECT(SafeAttributes::parseFiniteDouble("NaN", 5.0, &diag) == 5.0);
    EXPECT(SafeAttributes::parseFiniteDouble("Infinity", 5.0, &diag) == 5.0);
    EXPECT(SafeAttributes::parseFiniteDouble("-Inf", 5.0, &diag) == 5.0);
    EXPECT(SafeAttributes::parseNonNegativeExtent("-20", 8.0, &diag) == 8.0);
    const SafeRange rng = SafeAttributes::parseRange("100", "10", std::nullopt, 0.0, 100.0, &diag);
    EXPECT(rng.min == 10.0 && rng.max == 100.0);
    EXPECT(!SafeAttributes::sanitizeUrl("javascript:alert(1)", UrlContext::Navigation, &diag).has_value());
    EXPECT(!SafeAttributes::sanitizeUrl("vbscript:msgbox(1)", UrlContext::Navigation, &diag).has_value());
    EXPECT(!SafeAttributes::sanitizeUrl("https://evil.com/../secret", UrlContext::Navigation, &diag).has_value());
    EXPECT(!SafeAttributes::sanitizeUrl("fyre://../admin", UrlContext::DeepLink, &diag).has_value());
    EXPECT(!SafeAttributes::validateCustomEventJson(R"({"x":NaN})", &diag));
    EXPECT(!SafeAttributes::validateCustomEventJson("{broken", &diag));
    EXPECT(SafeAttributes::validateCustomEventJson(R"({"value":42,"ok":true})", &diag));
}

void testVssCascadeAndSupportsProbe(HeadlessLvglFixture& fx) {
    auto host = std::make_unique<LocalVmlMockHost>("lvgl");
    auto* rawHost = host.get();

    (void)rawHost->registerStylesheet("/styles/tokens.vss", "text/vss", R"VSS(
@layer tokens { :root { --brand: #38bdf8; } }
)VSS", true);
    (void)rawHost->registerStylesheet("/styles/lvgl.vss", "text/lvgl+vss", R"VSS(
@import url("/styles/tokens.vss") layer(tokens);
@layer base {
  Card.box {
    .bg_color(var(--brand, #111111));
    .pad_all(12);
    & Label { .text_color(#ffffff); }
  }
}
@supports (bg_color(#38bdf8)) {
  Card.box { .radius(14); }
}
@supports (imaginaryLvglOp(123)) {
  Card.box { .radius(99); }
}
)VSS", true);
    (void)rawHost->registerRoute("/vss-test", R"VML(<!doctype lvgl+vml>
<vml>
  <head><link rel="stylesheet" type="text/lvgl+vss" href="/styles/lvgl.vss"/></head>
  <body><Card class="box" id="c1"><Label id="l1">Styled</Label></Card></body>
</vml>)VML", true);

    FyreEngine engine(std::move(host));
    engine.diagnostics().setMirrorToStderr(false);
    EXPECT(engine.start() == Status::Ok);

    FyreTabSession* tab = engine.createTab("https://fyre.local/vss-test");
    EXPECT(tab != nullptr);
    tab->mount(fx.screen(), fx.group);
    tab->syncGeometry();

    EXPECT(tab->reconciler().mountedWidgetCount() >= 2);
    const auto geomSnap = engine.host().geometrySnapshot(tab->tabId());
    EXPECT(geomSnap != nullptr && geomSnap->trackedCount() >= 2);

    // Confirm @supports (.bg_color(#38bdf8)) matched (radius 14) and imaginaryLvglOp did NOT (99)
    bool foundRadius14 = false;
    bool foundRadius99 = false;
    const auto tree = rawHost->queryTabTree(tab->tabId());
    EXPECT(tree.has_value());
    if (tree.has_value()) {
        std::vector<const SubtreeNode*> stack{&*tree};
        while (!stack.empty()) {
            const SubtreeNode* cur = stack.back();
            stack.pop_back();
            if (cur->attribute("id") == "c1") {
                const FyreNode* fn = tab->nodeStore().findNode(cur->id);
                if (fn != nullptr && fn->resolvedStyleStatements.has_value()) {
                    for (const std::string& st : *fn->resolvedStyleStatements) {
                        if (st.find("radius(14)") != std::string::npos) foundRadius14 = true;
                        if (st.find("radius(99)") != std::string::npos) foundRadius99 = true;
                    }
                }
            }
            for (const auto& ch : cur->children) stack.push_back(&ch);
        }
    }
    EXPECT(foundRadius14 && !foundRadius99);
    engine.shutdown();
}

void test4TierLifecycleAndDiskCache() {
    const std::filesystem::path tmpDir =
        std::filesystem::temp_directory_path() / "fyre_lvgl_lifecycle_test_cache";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    FyreDiagnostics diag;
    diag.setMirrorToStderr(false);
    auto diagCb = [&diag](std::string_view code, std::string_view msg) {
        diag.emit(DiagnosticSeverity::Warning, DiagnosticCategory::Navigation, code, msg);
    };
    FyreLifecycleTemplateStore store(tmpDir, diagCb);

    // Tier 4 Built-in fallback when nothing registered
    const auto t4 = store.resolve(LifecycleKind::Disconnected, "https://example.org/a");
    EXPECT(t4.tier == LifecycleTemplateTier::BuiltIn);

    // Tier 3 Bundled
    EXPECT(store.registerBundledVml(R"VML(<!doctype lvgl+vml>
<vml><head><VStack template="disconnected" presentation="overlay"><Label>Bundled Offline</Label></VStack></head><body/></vml>)VML"));
    const auto t3 = store.resolve(LifecycleKind::Disconnected, "https://example.org/a");
    EXPECT(t3.tier == LifecycleTemplateTier::Bundled);

    // Tier 1 Live head + Tier 2 persisted disk cache (strictly origin-partitioned!)
    NodeId cursor = 1;
    const auto env = parseVmlEnvelope(R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <VStack template="disconnected" presentation="replace">
      <Text context="errorMessage">Default Err</Text>
      <Button action="retry">Retry</Button>
    </VStack>
  </head>
  <body><VStack/></body>
</vml>)VML", cursor);
    EXPECT(env.has_value() && env->lifecycleTemplates.size() == 1);

    store.ingestParsedTemplates("https://example.org/page1", env->lifecycleTemplates);
    const auto t1 = store.resolve(LifecycleKind::Disconnected, "https://example.org/page2");
    EXPECT(t1.tier == LifecycleTemplateTier::LiveRemoteHead);
    EXPECT(t1.presentation == LifecyclePresentation::Replace);

    // Origin isolation: another origin MUST NOT inherit example.org's live template!
    const auto otherOrigin = store.resolve(LifecycleKind::Disconnected, "https://other.example.net/page1");
    EXPECT(otherOrigin.tier == LifecycleTemplateTier::Bundled);

    // Non-destructive merge: empty templates MUST NOT wipe persisted Tier 2
    store.ingestParsedTemplates("https://example.org/page2", {});

    // Cold restart simulation: fresh store over same disk cache resolves Tier 2 from SHA-256 JSON
    EXPECT(std::filesystem::exists(store.diskPathForOrigin("https://example.org")));
    {
        FyreLifecycleTemplateStore coldStore(tmpDir, diagCb);
        EXPECT(coldStore.registerBundledVml(R"VML(<!doctype lvgl+vml>
<vml><head><VStack template="disconnected" presentation="overlay"><Label>Bundled Offline</Label></VStack></head><body/></vml>)VML"));
        const auto t2 = coldStore.resolve(LifecycleKind::Disconnected, "https://example.org/page3");
        EXPECT(t2.tier == LifecycleTemplateTier::PersistedRemoteHead);
    }

    // Corrupt disk cache recovery -> FYRE-LIFECYCLE-001 & fallback to Tier 3!
    {
        std::ofstream corrupt(store.diskPathForOrigin("https://example.org"), std::ios::trunc);
        corrupt << "{corrupt schemaVersion: 999";
    }
    diag.resetDeduplication();
    diag.clearHistory();
    {
        FyreLifecycleTemplateStore corruptStore(tmpDir, diagCb);
        EXPECT(corruptStore.registerBundledVml(R"VML(<!doctype lvgl+vml>
<vml><head><VStack template="disconnected" presentation="overlay"><Label>Bundled Offline</Label></VStack></head><body/></vml>)VML"));
        const auto recovered = corruptStore.resolve(LifecycleKind::Disconnected, "https://example.org/page4");
        EXPECT(recovered.tier == LifecycleTemplateTier::Bundled);
    }
    bool sawLifecycleDiag = false;
    for (const auto& ev : diag.recentEvents()) {
        if (ev.code == DiagCode::kLifecycleCache) sawLifecycleDiag = true;
    }
    EXPECT(sawLifecycleDiag);

    // <= 32 origins LRU eviction test
    for (int i = 0; i < 36; ++i) {
        store.ingestParsedTemplates(
            "https://origin" + std::to_string(i) + ".example.org/",
            env->lifecycleTemplates);
    }
    size_t fileCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(tmpDir, ec)) {
        if (entry.path().extension() == ".json") ++fileCount;
    }
    EXPECT(fileCount <= FyreLifecycleTemplateStore::kMaxCachedOrigins);

    // Context text substitution
    LifecycleContextValues ctx{"HTTP 503", 503, "https://example.org/api"};
    EXPECT(FyreLifecycleTemplateStore::resolveContextText("errorMessage", "fb", ctx) == "HTTP 503");
    EXPECT(FyreLifecycleTemplateStore::resolveContextText("statusCode", "fb", ctx) == "503");
    EXPECT(FyreLifecycleTemplateStore::resolveContextText("failedURL", "fb", ctx) == "https://example.org/api");

    std::filesystem::remove_all(tmpDir, ec);
}

void testNavigationDialogsDeepLinksAndRestorableState(HeadlessLvglFixture& fx) {
    // History clamping +-1024
    EXPECT(!NavigationCoordinator::clampHistoryDelta(0).has_value());
    EXPECT(*NavigationCoordinator::clampHistoryDelta(5000) == 1024);
    EXPECT(*NavigationCoordinator::clampHistoryDelta(-9999) == -1024);

    // 16-entry LRU frozen snapshot cache
    NavigationCoordinator nav;
    for (int i = 0; i < 20; ++i) {
        FyreNodeSnapshot snap;
        snap.rootId = static_cast<NodeId>(i + 1);
        nav.captureFrozenSnapshot("key-" + std::to_string(i), std::move(snap));
    }
    EXPECT(nav.frozenSnapshotCount() == 16);
    EXPECT(!nav.lookupFrozenSnapshot("key-0").has_value());
    EXPECT(nav.lookupFrozenSnapshot("key-19").has_value());

    // Sheet vs FullScreenCover distinctness
    nav.applyNavigationEvent(NavigationEvent{1, NavigationKind::Committed, "https://fyre.local/a", "A", 0, "k0", PresentationHint::Push});
    nav.applyNavigationEvent(NavigationEvent{1, NavigationKind::Committed, "https://fyre.local/sheet", "S", 1, "k1", PresentationHint::Sheet});
    nav.applyNavigationEvent(NavigationEvent{1, NavigationKind::Committed, "https://fyre.local/cover", "C", 2, "k2", PresentationHint::FullScreenCover});
    EXPECT(nav.activeSheet().has_value() && nav.activeSheet()->kind == PresentationHint::Sheet);
    EXPECT(nav.activeFullScreenCover().has_value() && nav.activeFullScreenCover()->kind == PresentationHint::FullScreenCover);
    EXPECT(nav.popToRootDelta().value_or(0) == -2);

    // Deep link sanitization (`SPEC.md` §4.4)
    FyreDiagnostics diag;
    diag.setMirrorToStderr(false);
    FyreDeepLinkConfiguration cfg;
    cfg.allowedHosts = {"fyre.local"};
    cfg.customSchemeToOrigin["fyre"] = "https://fyre.local";
    FyreDeepLinkRouter router(cfg);

    EXPECT(router.route("https://fyre.local/vss", &diag) == "https://fyre.local/vss");
    EXPECT(router.route("fyre://counter", &diag) == "https://fyre.local/counter");
    EXPECT(!router.route("javascript://alert(1)", &diag).has_value());
    EXPECT(!router.route("https://fyre.local/../etc/passwd", &diag).has_value());
    EXPECT(!router.route("fyre://../admin", &diag).has_value());
    EXPECT(!router.route("https://user:pass@fyre.local/vss", &diag).has_value());
    EXPECT(!router.route("fyre://counter:8080/x", &diag).has_value());
    EXPECT(!router.route("https://evil.org/vss", &diag).has_value());

    // 64 KiB FyreRestorableSessionState round-trip & oversized rejection
    FyreRestorableSessionState st;
    st.url = "https://fyre.local/forms";
    st.title = "Forms";
    st.scrollOffsets[1] = {0.0, 120.5};
    const auto enc = st.encodeJson(&diag);
    EXPECT(enc.has_value());
    const auto dec = FyreRestorableSessionState::decodeJson(*enc, &diag);
    EXPECT(dec.has_value() && dec->url == "https://fyre.local/forms" && dec->title == "Forms");
    EXPECT(!FyreRestorableSessionState::decodeJson(std::string(70000, ' '), &diag).has_value());

    // FIFO Dialogs + Frozen snapshot FYRE-EVT-002 + Strictly Unidirectional EditControl
    auto host = std::make_unique<ProgrammaticMockHost>("lvgl");
    auto* rawHost = host.get();
    FyreEngine engine(std::move(host));
    engine.diagnostics().setMirrorToStderr(false);
    EXPECT(engine.start() == Status::Ok);
    FyreTabSession* tab = engine.createTab("");
    tab->mount(fx.screen(), fx.group);

    EXPECT(rawHost->loadVml(tab->tabId(), "https://fyre.local/nav", "<!doctype lvgl+vml><vml><body><VStack><TextField id=\"tf1\" value=\"init\"/><Button id=\"b1\">Tap</Button></VStack></body></vml>") == Status::Ok);

    rawHost->emitDialog(DialogRequest{10, tab->tabId(), DialogKind::Alert, "First", ""});
    rawHost->emitDialog(DialogRequest{11, tab->tabId(), DialogKind::Prompt, "Second", "default"});
    EXPECT(tab->pendingDialogs().size() == 2);
    EXPECT(tab->activeDialog()->id == 10);
    EXPECT(!tab->respondToDialog(11, true)); // out-of-order rejected
    EXPECT(tab->respondToDialog(10, true));
    EXPECT(tab->activeDialog()->id == 11);
    EXPECT(tab->respondToDialog(11, true, "ok-val"));
    EXPECT(tab->pendingDialogs().empty());

    // Strict unidirectional EditControl with monotonic editRevision (NEVER mutates DOM attributes!)
    const auto* tfNode = tab->nodeStore().findByAttrId("tf1");
    EXPECT(tfNode != nullptr);
    if (tfNode != nullptr) {
        const NodeId tfId = tfNode->id;
        tab->dispatchEditControl(tfId, ControlState::text("H", 1, 1));
        tab->dispatchEditControl(tfId, ControlState::text("Hi", 2, 2));
        const auto inputs = rawHost->queryRecordedInputs();
        EXPECT(inputs.size() >= 2);
        EXPECT(inputs[inputs.size() - 2].event.tag == InputEventTag::EditControl);
        EXPECT(inputs[inputs.size() - 2].event.editRevision == 1);
        EXPECT(inputs.back().event.tag == InputEventTag::EditControl);
        EXPECT(inputs.back().event.editRevision == 2);
        EXPECT(tab->nodeStore().findNode(tfId)->attribute("value") == std::string_view("init"));
    }

    // Frozen snapshot suppresses events with FYRE-EVT-002
    const size_t beforeFrozen = rawHost->queryRecordedInputs().size();
    tab->setFrozenSnapshotPreview(tab->nodeStore().captureSnapshot("k-nav", "https://fyre.local/nav", "Nav"));
    tab->dispatchActivate(1);
    EXPECT(rawHost->queryRecordedInputs().size() == beforeFrozen);
    bool sawEvt002 = false;
    for (const auto& ev : engine.diagnostics().recentEvents()) {
        if (ev.code == DiagCode::kEvtSuppressed) sawEvt002 = true;
    }
    EXPECT(sawEvt002);

    engine.shutdown();
}

void testFontsAriaFocusDedupAndDevTools(HeadlessLvglFixture& fx) {
    FyreDiagnostics diag;
    diag.setMirrorToStderr(false);

    // 1. Font registry: 16 MiB cap (FYRE-FONT-001) & WOFF/WOFF2 rejection (FYRE-FONT-002)
    FyreFontRegistry fonts;
    std::vector<uint8_t> woff2 = {'w', 'O', 'F', '2', 0, 1, 2, 3, 4, 5, 6, 7};
    EXPECT(!fonts.registerFontBytes("BadWoff2", 400, FontStyle::Normal, FontDisplay::Swap, woff2, 14, &diag));
    std::vector<uint8_t> hugeFont(FyreFontRegistry::kMaxFontBytes + 16, 0x00);
    EXPECT(!fonts.registerFontBytes("HugeFont", 400, FontStyle::Normal, FontDisplay::Swap, hugeFont, 14, &diag));
    bool sawFont001 = false;
    bool sawFont002 = false;
    for (const auto& ev : diag.recentEvents()) {
        if (ev.code == DiagCode::kFontFailed) sawFont001 = true;
        if (ev.code == DiagCode::kFontWoffUnsupported) sawFont002 = true;
    }
    EXPECT(sawFont001 && sawFont002);

    // 2. 1,024-key diagnostic deduplication ring
    diag.resetDeduplication();
    EXPECT(diag.emit(DiagnosticSeverity::Warning, DiagnosticCategory::Tag, DiagCode::kTagUnknown, "dup-msg", "<X#1>"));
    EXPECT(!diag.emit(DiagnosticSeverity::Warning, DiagnosticCategory::Tag, DiagCode::kTagUnknown, "dup-msg", "<X#1>"));
    for (int i = 0; i < 1100; ++i) {
        (void)diag.emit(DiagnosticSeverity::Info, DiagnosticCategory::General, DiagCode::kConsole, "msg-" + std::to_string(i));
    }
    EXPECT(diag.dedupCount() == FyreDiagnostics::kDedupRingCapacity);

    // 3. All 13 WAI-ARIA attributes + aria-live
    FyreNode n;
    n.id = 77;
    n.tagName = "Slider";
    n.attributes = {
        {"role", "slider"}, {"aria-label", "Volume"}, {"aria-hint", "Adjust volume"},
        {"aria-hidden", "false"}, {"aria-level", "2"}, {"aria-checked", "mixed"},
        {"aria-selected", "true"}, {"aria-expanded", "false"}, {"aria-disabled", "true"},
        {"aria-valuenow", "75"}, {"aria-valuemin", "0"}, {"aria-valuemax", "100"},
        {"aria-valuetext", "75 percent"}, {"aria-live", "polite"},
    };
    const AriaMetadata aria = AriaMetadata::fromNode(n, "slider", &diag);
    EXPECT(aria.role == "slider" && aria.label == "Volume" && aria.hint == "Adjust volume");
    EXPECT(!aria.hidden && aria.level == 2 && aria.checked == "mixed");
    EXPECT(aria.selected == true && aria.expanded == false && aria.disabled);
    EXPECT(aria.valueNow == 75.0 && aria.valueMin == 0.0 && aria.valueMax == 100.0);
    EXPECT(aria.valueText == "75 percent" && aria.live == "polite");

    // Image `alt` fallback into `aria.label`
    FyreNode imgNode;
    imgNode.id = 78;
    imgNode.tagName = "Image";
    imgNode.attributes = {{"alt", "Fyre emblem"}};
    const AriaMetadata imgAria = AriaMetadata::fromNode(imgNode, "img", &diag);
    EXPECT(imgAria.label == "Fyre emblem");

    // Binary FontFacePayload with nodeId != 0 dispatches "error" on bad bytes and
    // font retirement scrubs live LVGL widgets safely before destruction (zero UAF!).
    {
        auto ffHost = std::make_unique<ProgrammaticMockHost>("lvgl");
        auto* rawFfHost = ffHost.get();
        FyreEngine ffEngine(std::move(ffHost));
        ffEngine.diagnostics().setMirrorToStderr(false);
        EXPECT(ffEngine.start() == Status::Ok);
        FyreTabSession* ffTab = ffEngine.createTab("");
        ffTab->mount(fx.screen(), fx.group);
        EXPECT(rawFfHost->loadVml(ffTab->tabId(), "https://fyre.local/fonts",
            "<!doctype lvgl+vml><vml><body><VStack><Label id=\"fl\">Font Test</Label></VStack></body></vml>") == Status::Ok);

        FontFacePayload badFf;
        badFf.nodeId = 9001;
        badFf.family = "BadBinary";
        badFf.weight = 400;
        badFf.fontBytes = std::vector<uint8_t>{'w', 'O', 'F', '2', 0xFF, 0xFE, 0x01, 0x02};
        rawFfHost->emitFontFace(badFf);
        const auto ffInputs = rawFfHost->queryRecordedInputs();
        bool sawFontErrorEvt = false;
        for (const auto& rec : ffInputs) {
            if (rec.event.tag == InputEventTag::CustomEvent &&
                rec.event.nodeId == 9001 && rec.event.name == "error") {
                sawFontErrorEvt = true;
            }
        }
        EXPECT(sawFontErrorEvt);

        // If a system TTF exists on the host OS, verify real TinyTTF replacement retires safely & scrubs active labels!
        const std::vector<std::string> sysTtfCandidates = {
            "/System/Library/Fonts/Supplemental/Arial.ttf",
            "/System/Library/Fonts/Supplemental/Courier New.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        };
        for (const auto& path : sysTtfCandidates) {
            std::ifstream ifs(path, std::ios::binary | std::ios::ate);
            if (!ifs.is_open()) continue;
            const auto sz = ifs.tellg();
            if (sz <= 0 || static_cast<size_t>(sz) > FyreFontRegistry::kMaxFontBytes) continue;
            ifs.seekg(0, std::ios::beg);
            std::vector<uint8_t> ttfBytes(static_cast<size_t>(sz));
            ifs.read(reinterpret_cast<char*>(ttfBytes.data()), sz);

            FyreFontRegistry uafReg;
            EXPECT(uafReg.registerFontBytes("LiveSafeFont", 400, FontStyle::Normal, FontDisplay::Swap, ttfBytes, 16, &diag));
            const lv_font_t* f1 = uafReg.resolveFont("LiveSafeFont", 400, FontStyle::Normal, 16);
            EXPECT(f1 != nullptr);

            lv_obj_t* lbl = lv_label_create(fx.screen());
            lv_label_set_text(lbl, "Zero Font UAF");
            lv_obj_set_style_text_font(lbl, f1, LV_PART_MAIN);

            // Replace same family/weight/style: old face is retired, NOT freed while lbl holds f1!
            EXPECT(uafReg.registerFontBytes("LiveSafeFont", 400, FontStyle::Normal, FontDisplay::Swap, ttfBytes, 16, &diag));
            EXPECT(uafReg.retiredCount() == 1);
            // Reclaiming scrubs lbl's style safely before calling lv_tiny_ttf_destroy()
            uafReg.reclaimRetiredFonts();
            EXPECT(uafReg.retiredCount() == 0);
            EXPECT(lv_obj_get_style_text_font(lbl, LV_PART_MAIN) != f1);
            lv_tick_inc(16);
            lv_timer_handler();
            lv_obj_delete(lbl);
            break;
        }
        ffEngine.shutdown();
    }

    // 4. Thread-safety stress across ModifierParser & FyreDiagnostics
    ModifierParser sharedParser;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t]() {
            for (int i = 0; i < 100; ++i) {
                const auto res = sharedParser.parse(
                    ".bg_color(#1e293b).pad_all(" + std::to_string((t * 10 + i) % 32) + ")", 1, nullptr);
                EXPECT(res.calls.size() == 2);
            }
        });
    }
    for (auto& th : threads) th.join();

#ifndef NDEBUG
    // 5. Debug-only DevTools & overlays exercise
    auto host = std::make_unique<LocalVmlMockHost>("lvgl");
    FyreEngine engine(std::move(host));
    engine.diagnostics().setMirrorToStderr(false);
    EXPECT(engine.start() == Status::Ok);
    DevToolsServer dt(engine);
    EXPECT(dt.start(DevToolsOptions{true, "127.0.0.1", 0, true, 0}));
    EXPECT(dt.handleMcpToolCall("fyre.getManifest", "{}").find("lvgl") != std::string::npos);
    FyreDiagnosticsOverlay overlay(engine.diagnostics(), fx.screen());
    overlay.setVisible(true);
    EXPECT(overlay.isVisible());
    FyreNodeHighlightOverlay hi(fx.screen());
    hi.highlightNode(1, Rect{10, 10, 100, 40}, "Card");
    EXPECT(hi.highlightedNodeId() == 1);
    hi.clearHighlight();
    dt.stop();
    engine.shutdown();
#else
    (void)fx;
#endif
}

// Helper: iteratively locate a node ID in FyreNodeStore by `id="..."` attribute.
NodeId findNodeIdByAttrId(const FyreNodeStore& store, std::string_view attrId) {
    if (!store.rootId().has_value()) return kInvalidNodeId;
    std::vector<NodeId> stack{*store.rootId()};
    while (!stack.empty()) {
        const NodeId cur = stack.back();
        stack.pop_back();
        const FyreNode* fn = store.findNode(cur);
        if (fn == nullptr) continue;
        if (fn->attribute("id") == attrId) return cur;
        for (NodeId cid : fn->childIds) stack.push_back(cid);
    }
    return kInvalidNodeId;
}

// Helper: locate first descendant LVGL button whose label text matches `labelText`.
lv_obj_t* findButtonByLabelText(lv_obj_t* root, std::string_view labelText) {
    if (root == nullptr) return nullptr;
    std::vector<lv_obj_t*> stack{root};
    while (!stack.empty()) {
        lv_obj_t* cur = stack.back();
        stack.pop_back();
        if (lv_obj_has_class(cur, &lv_button_class)) {
            const uint32_t c = lv_obj_get_child_count(cur);
            for (uint32_t i = 0; i < c; ++i) {
                lv_obj_t* ch = lv_obj_get_child(cur, static_cast<int32_t>(i));
                if (ch != nullptr && lv_obj_check_type(ch, &lv_label_class)) {
                    const char* txt = lv_label_get_text(ch);
                    if (txt != nullptr && std::string_view(txt) == labelText) {
                        return cur;
                    }
                }
            }
        }
        const uint32_t cnt = lv_obj_get_child_count(cur);
        for (uint32_t i = 0; i < cnt; ++i) {
            lv_obj_t* ch = lv_obj_get_child(cur, static_cast<int32_t>(i));
            if (ch != nullptr) stack.push_back(ch);
        }
    }
    return nullptr;
}

// Category 11 (`SPEC.md` §12.1): Real multi-frame interactive LVGL event dispatch, incremental
// widget identity & sibling ordering, style reset, Chart leak guard, Link security, Prompt modal.
void testInteractiveLvglEventsAndIncrementalReconcile(HeadlessLvglFixture& fx) {
    auto host = std::make_unique<ProgrammaticMockHost>("lvgl");
    auto* rawHost = host.get();
    FyreEngine engine(std::move(host));
    engine.diagnostics().setMirrorToStderr(false);
    EXPECT(engine.start() == Status::Ok);

    FyreTabSession* tab = engine.createTab("");
    EXPECT(tab != nullptr);
    tab->mount(fx.screen(), fx.group);

    // 1. Mount initial VML with styled card, Chart, nested-child Button, Spinner, and malicious Link
    EXPECT(rawHost->loadVml(tab->tabId(), "https://fyre.local/cat11", R"VML(<!doctype lvgl+vml>
<vml>
  <body>
    <VStack id="root-stack" spacing="8">
      <Label id="lbl-first">First</Label>
      <Label id="lbl-third">Third</Label>
      <Card id="styled-card" style=".border_width(4).radius(20)">
        <Label id="card-text">Card Body</Label>
      </Card>
      <Button id="rich-btn">
        <HStack spacing="6"><Label id="btn-inner-a">Icon</Label><Label id="btn-inner-b">Launch</Label></HStack>
      </Button>
      <Chart id="live-chart" type="line" points="10,20,30,40"/>
      <Spinner id="live-spinner" animTime="900"/>
      <Link id="evil-link" href="javascript:alert(1)">XSS Link</Link>
    </VStack>
  </body>
</vml>)VML") == Status::Ok);

    const NodeId stackId = findNodeIdByAttrId(tab->nodeStore(), "root-stack");
    const NodeId firstId = findNodeIdByAttrId(tab->nodeStore(), "lbl-first");
    const NodeId thirdId = findNodeIdByAttrId(tab->nodeStore(), "lbl-third");
    const NodeId cardId = findNodeIdByAttrId(tab->nodeStore(), "styled-card");
    const NodeId richBtnId = findNodeIdByAttrId(tab->nodeStore(), "rich-btn");
    const NodeId chartId = findNodeIdByAttrId(tab->nodeStore(), "live-chart");
    const NodeId evilLinkId = findNodeIdByAttrId(tab->nodeStore(), "evil-link");
    EXPECT(stackId != kInvalidNodeId && firstId != kInvalidNodeId && thirdId != kInvalidNodeId);
    EXPECT(cardId != kInvalidNodeId && richBtnId != kInvalidNodeId && chartId != kInvalidNodeId && evilLinkId != kInvalidNodeId);

    lv_obj_t* const firstObjBefore = tab->reconciler().widgetForNode(firstId);
    lv_obj_t* const thirdObjBefore = tab->reconciler().widgetForNode(thirdId);
    lv_obj_t* const cardObj = tab->reconciler().widgetForNode(cardId);
    lv_obj_t* const richBtnObj = tab->reconciler().widgetForNode(richBtnId);
    lv_obj_t* const chartObj = tab->reconciler().widgetForNode(chartId);
    lv_obj_t* const evilLinkObj = tab->reconciler().widgetForNode(evilLinkId);
    EXPECT(firstObjBefore != nullptr && thirdObjBefore != nullptr && cardObj != nullptr);
    EXPECT(richBtnObj != nullptr && chartObj != nullptr && evilLinkObj != nullptr);

    // Verify <Button> preserved nested child elements (not dropped!)
    EXPECT(findNodeIdByAttrId(tab->nodeStore(), "btn-inner-a") != kInvalidNodeId);
    EXPECT(tab->reconciler().widgetForNode(findNodeIdByAttrId(tab->nodeStore(), "btn-inner-a")) != nullptr);
    EXPECT(lv_obj_get_child_count(richBtnObj) >= 1);

    // Verify initial style was applied on cardObj (border_width=4, radius=20)
    EXPECT(lv_obj_get_style_border_width(cardObj, LV_PART_MAIN) == 4);
    EXPECT(lv_obj_get_style_radius(cardObj, LV_PART_MAIN) == 20);

    // 2. Incremental InsertNode between lbl-first and lbl-third + RemoveAttribute("style") + Chart update
    SubtreeNode middle;
    middle.id = 90001;
    middle.kind = NodeKind::Element;
    middle.tagName = "Label";
    middle.attributes.push_back(KeyValue{"id", "lbl-second"});
    SubtreeNode midTxt;
    midTxt.id = 90002;
    midTxt.kind = NodeKind::Text;
    midTxt.textValue = "Second";
    middle.children.push_back(std::move(midTxt));

    RenderCommit inc;
    inc.tabId = tab->tabId();
    inc.sequence = tab->nodeStore().lastAppliedSequence() + 1;
    inc.ops.push_back(RenderOp::insertSubtree(stackId, firstId, std::move(middle)));
    inc.ops.push_back(RenderOp::removeAttribute(cardId, "style"));
    inc.ops.push_back(RenderOp::setAttribute(chartId, "points", "15,25,35,45,55"));
    rawHost->emitCommit(inc);

    // Verify sibling pointer identity preserved (true incremental reconcile, NOT full teardown!)
    EXPECT(tab->reconciler().widgetForNode(firstId) == firstObjBefore);
    EXPECT(tab->reconciler().widgetForNode(thirdId) == thirdObjBefore);
    lv_obj_t* const secondObj = tab->reconciler().widgetForNode(90001);
    EXPECT(secondObj != nullptr);
    EXPECT(std::string_view(lv_label_get_text(secondObj)) == "Second");
    // Verify exact sibling visual ordering: first < second < third
    EXPECT(lv_obj_get_index(firstObjBefore) < lv_obj_get_index(secondObj));
    EXPECT(lv_obj_get_index(secondObj) < lv_obj_get_index(thirdObjBefore));

    // Verify removing `style` reset local border_width(4) & radius(20) back to Card theme defaults!
    EXPECT(lv_obj_get_style_border_width(cardObj, LV_PART_MAIN) != 4);
    EXPECT(lv_obj_get_style_radius(cardObj, LV_PART_MAIN) != 20);

    // Verify <Chart> did NOT leak duplicate series across updates (must have exactly 1 series)
    int seriesCount = 0;
    for (lv_chart_series_t* s = lv_chart_get_series_next(chartObj, nullptr);
         s != nullptr;
         s = lv_chart_get_series_next(chartObj, s)) {
        ++seriesCount;
    }
    EXPECT(seriesCount == 1);

    // 3. Real LVGL LV_EVENT_CLICKED on malicious <Link href="javascript:alert(1)"> MUST be blocked!
    engine.diagnostics().resetDeduplication();
    engine.diagnostics().clearHistory();
    lv_obj_send_event(evilLinkObj, LV_EVENT_CLICKED, nullptr);
    bool sawAttrBlocked = false;
    for (const auto& ev : engine.diagnostics().recentEvents()) {
        if (ev.code == DiagCode::kAttrInvalid) sawAttrBlocked = true;
    }
    EXPECT(sawAttrBlocked);

    // 4. Real LVGL Prompt lv_msgbox modal with editable lv_textarea + async OK close
    std::optional<DialogResponse> receivedPromptResp;
    rawHost->setDialogHook([&](uint64_t, const DialogResponse& r) { receivedPromptResp = r; });
    rawHost->emitDialog(DialogRequest{701, tab->tabId(), DialogKind::Prompt, "Hostname?", "old-host"});
    EXPECT(tab->dialogObject() != nullptr);
    EXPECT(tab->dialogPromptInput() != nullptr);
    lv_textarea_set_text(tab->dialogPromptInput(), "new-kiosk-42");
    lv_obj_t* footer = lv_msgbox_get_footer(tab->dialogObject());
    lv_obj_t* okBtn = (footer != nullptr && lv_obj_get_child_count(footer) > 0)
        ? lv_obj_get_child(footer, 0)
        : findButtonByLabelText(tab->dialogObject(), "OK");
    EXPECT(okBtn != nullptr);
    lv_obj_send_event(okBtn, LV_EVENT_CLICKED, nullptr);
    lv_tick_inc(16);
    lv_timer_handler();
    EXPECT(receivedPromptResp.has_value() && receivedPromptResp->accepted);
    EXPECT(receivedPromptResp->text.value_or("") == "new-kiosk-42");
    EXPECT(tab->dialogObject() == nullptr);

    // 5. Real GeometrySnapshot reports non-zero measured layout bounds
    lv_tick_inc(16);
    lv_timer_handler();
    tab->syncGeometry();
    const auto geom = engine.host().geometrySnapshot(tab->tabId());
    EXPECT(geom != nullptr);
    const auto cardBox = geom ? geom->layoutBox(cardId) : std::optional<Rect>{};
    EXPECT(cardBox.has_value() && cardBox->width > 0.0 && cardBox->height > 0.0);

    // 6. Reduced-motion toggle updates reconciler state & pauses spinner animations cleanly
    tab->reconciler().setReducedMotion(true);
    EXPECT(tab->reconciler().isReducedMotion());
    tab->reconciler().setReducedMotion(false);
    EXPECT(!tab->reconciler().isReducedMotion());

    // 7. Perf regression check: SetText-only commit MUST NOT call resetTrackedLocalStyles!
    {
        const NodeId cardTextNodeId = findNodeIdByAttrId(tab->nodeStore(), "card-text");
        const auto* cardTextNode = tab->nodeStore().findNode(cardTextNodeId);
        EXPECT(cardTextNode != nullptr && !cardTextNode->childIds.empty());
        if (cardTextNode != nullptr && !cardTextNode->childIds.empty()) {
            const NodeId rawTextId = cardTextNode->childIds.front();
            const uint64_t resetsBefore = tab->reconciler().styleResetCount();
            RenderCommit txtOnly;
            txtOnly.tabId = tab->tabId();
            txtOnly.sequence = tab->nodeStore().lastAppliedSequence() + 1;
            txtOnly.ops.push_back(RenderOp::setText(rawTextId, "Card Body Updated"));
            rawHost->emitCommit(txtOnly);
            EXPECT(tab->reconciler().styleResetCount() == resetsBefore);
            lv_obj_t* lblObj = tab->reconciler().widgetForNode(cardTextNodeId);
            EXPECT(lblObj != nullptr && std::string_view(lv_label_get_text(lblObj)) == "Card Body Updated");
        }
    }

    // 8. Physical TRBL CSSEnv push
    {
        const CSSEnv insets{59.0, 0.0, 34.0, 12.5, 336.25};
        tab->setSafeAreaInsets(insets);
        EXPECT(tab->cssEnv() == insets);
    }

    // 9. Async delete teardown safety: destroy tab while error banner async-delete is pending!
    {
        rawHost->emitNavigationFailure(tab->tabId(), NavigationFailure{tab->tabId(), "https://fyre.local/fail", "502", 502, false});
        EXPECT(tab->errorBannerObject() != nullptr);
        tab->dismissErrorBanner(true); // queues lv_obj_delete_async
        const TabId closingId = tab->tabId();
        engine.closeTab(closingId);    // MUST flush pending async deletes synchronously without UAF!
        lv_tick_inc(16);
        lv_timer_handler();
    }

    engine.shutdown();
}

void testImageDecoderSecurityAndThreading() {
    FyreDiagnostics diag;
    diag.setMirrorToStderr(false);

    // 1. Arbitrary local filesystem reads & /dev/zero MUST be blocked!
    FyreImageLoader loader(FyreImageLoader::kDefaultMaxDimension);
    EXPECT(loader.load("/etc/passwd", &diag) == nullptr);
    EXPECT(loader.load("/dev/zero", &diag) == nullptr);
    EXPECT(loader.load("file:///etc/passwd", &diag) == nullptr);
    EXPECT(loader.load("../CMakeLists.txt", &diag) == nullptr);

    // 2. Oversized PNG IHDR (8192x8192) MUST be rejected BEFORE decoding pixels!
    {
        std::vector<uint8_t> bigPng = {
            0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
            0x00, 0x00, 0x00, 0x0D, 'I', 'H', 'D', 'R',
            0x00, 0x00, 0x20, 0x00, // width = 8192
            0x00, 0x00, 0x20, 0x00, // height = 8192
            8, 6, 0, 0, 0,
            0, 0, 0, 0,
        };
        EXPECT(!FyreImageLoader::decodeImageBytes(bigPng.data(), bigPng.size(), 1024).has_value());
        EXPECT(!FyreImageLoader::decodeImageBytes(bigPng.data(), bigPng.size(), 4096).has_value());
    }

    // 3. BMP INT32_MIN height signed-overflow UB & valid 2x2 BMP decode
    {
        std::vector<uint8_t> badBmp(54, 0);
        badBmp[0] = 'B';
        badBmp[1] = 'M';
        badBmp[10] = 54; // pixel offset
        badBmp[14] = 40; // DIB header size
        badBmp[18] = 2;  // width = 2
        // height = INT32_MIN (0x80000000 LE)
        badBmp[22] = 0x00;
        badBmp[23] = 0x00;
        badBmp[24] = 0x00;
        badBmp[25] = 0x80;
        badBmp[26] = 1;  // planes
        badBmp[28] = 32; // bpp
        EXPECT(!FyreImageLoader::decodeImageBytes(badBmp.data(), badBmp.size(), 1024).has_value());

        // Valid 2x2 top-down 32-bit BMP (height = -2 => 0xFFFFFFFE LE)
        std::vector<uint8_t> okBmp(54 + 16, 0);
        okBmp[0] = 'B';
        okBmp[1] = 'M';
        okBmp[10] = 54;
        okBmp[14] = 40;
        okBmp[18] = 2;
        okBmp[22] = 0xFE;
        okBmp[23] = 0xFF;
        okBmp[24] = 0xFF;
        okBmp[25] = 0xFF;
        okBmp[26] = 1;
        okBmp[28] = 32;
        okBmp[54] = 0x11; okBmp[55] = 0x22; okBmp[56] = 0x33; okBmp[57] = 0xFF;
        const auto decoded = FyreImageLoader::decodeImageBytes(okBmp.data(), okBmp.size(), 1024);
        EXPECT(decoded.has_value() && decoded->width == 2 && decoded->height == 2 && decoded->argb8888.size() == 16);
        if (decoded.has_value()) {
            EXPECT(decoded->argb8888[0] == 0x11 && decoded->argb8888[1] == 0x22 && decoded->argb8888[2] == 0x33);
        }
    }

    // 4. Sandboxed bundled asset loading & concurrent multi-thread pure-C++20 PNG decode (ZERO LVGL allocator!)
#ifdef FYRE_LVGL_ASSET_DIR
    loader.setAssetBaseDir(FYRE_LVGL_ASSET_DIR);
    EXPECT(loader.loadBundledAsset("../CMakeLists.txt", &diag) == nullptr);
    const auto emblem = loader.loadBundledAsset("fyre-mark-128.png", &diag);
    EXPECT(emblem != nullptr && emblem->width == 128 && emblem->height == 128);

    std::ifstream ifs(std::filesystem::path(FYRE_LVGL_ASSET_DIR) / "fyre-mark-128.png", std::ios::binary | std::ios::ate);
    EXPECT(ifs.is_open());
    if (ifs.is_open()) {
        const auto sz = ifs.tellg();
        ifs.seekg(0, std::ios::beg);
        std::vector<uint8_t> pngBytes(static_cast<size_t>(sz));
        ifs.read(reinterpret_cast<char*>(pngBytes.data()), sz);

        std::atomic<int> okDecodes{0};
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t) {
            workers.emplace_back([&]() {
                for (int i = 0; i < 8; ++i) {
                    const auto res = FyreImageLoader::decodeImageBytes(pngBytes.data(), pngBytes.size(), 1024);
                    if (res.has_value() && res->width == 128 && res->height == 128 && res->argb8888.size() == 128u * 128u * 4u) {
                        okDecodes.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
        }
        for (auto& w : workers) w.join();
        EXPECT(okDecodes.load() == 32);
    }
#endif
}

} // namespace

int main() {
    HeadlessLvglFixture fx(800, 600);

    testDialectManifestAndBootImmutability();
    testCommitSequencing2000DepthAndDag();
    testAdversarialModifierFuzzAndLru();
    testVssCascadeAndSupportsProbe(fx);
    test4TierLifecycleAndDiskCache();
    testNavigationDialogsDeepLinksAndRestorableState(fx);
    testFontsAriaFocusDedupAndDevTools(fx);
    testInteractiveLvglEventsAndIncrementalReconcile(fx);
    testImageDecoderSecurityAndThreading();

    std::cout << "fyre_lvgl_tests: " << g_passed << " assertions passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
