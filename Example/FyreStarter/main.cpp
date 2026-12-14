#include "fyre/lvgl/runtime.h"

#include <lvgl.h>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

void noopFlush(lv_display_t* disp, const lv_area_t*, uint8_t*) {
    lv_display_flush_ready(disp);
}

} // namespace

int main() {
    lv_init();
    constexpr int kW = 480;
    constexpr int kH = 320;
    lv_display_t* disp = lv_display_create(kW, kH);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    std::vector<uint8_t> fb(static_cast<size_t>(kW) * kH * 4u, 0u);
    lv_display_set_buffers(disp, fb.data(), nullptr, static_cast<uint32_t>(fb.size()), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(disp, noopFlush);

    auto host = std::make_unique<fyre::bridge::LocalVmlMockHost>("lvgl");
    auto* hostPtr = host.get();

    // Register a clean VML 2.1 + VSS 1.1 route on crane-mock
    (void)hostPtr->registerRoute("/home", R"VML(<!doctype lvgl+vml>
<vml>
  <head>
    <title>Fyre LVGL Starter</title>
    <style type="text/lvgl+vss">
      Card.starter-card {
        .bg_color(#161f30);
        .border_width(2);
        .border_color(#38bdf8);
        .radius(12);
        .pad_all(16);
      }
    </style>
  </head>
  <body>
    <VStack spacing="10" style=".pad_all(16)">
      <Card class="starter-card">
        <Heading level="1">Hello Fyre LVGL</Heading>
        <Text>Minimal Layer-2 starter with zero privacy frameworks.</Text>
        <StatusPill label="Embedded Ready"/>
        <Button id="ping-btn" style=".glow_accent(#22c55e)">Ping Native</Button>
      </Card>
    </VStack>
  </body>
</vml>)VML", true);

    fyre::lvgl::FyreEngine engine(
        std::move(host),
        fyre::lvgl::makeLvglProfile(fyre::lvgl::LvglTargetPreset::IotTft));

    // Register a custom view & custom modifier BEFORE engine.start() (`SPEC.md` §3.5 & §7)
    fyre::bridge::ElementDefinitionSpec pillSpec;
    pillSpec.tagName = "StatusPill";
    pillSpec.observedAttributes = {"label"};
    pillSpec.defaultAriaRole = "status";
    engine.registerView("StatusPill", std::move(pillSpec), [](const fyre::lvgl::ViewBuildContext& ctx) {
        lv_obj_t* lbl = lv_label_create(ctx.parentObj);
        const std::string text(ctx.node->attribute("label").value_or("OK"));
        lv_label_set_text(lbl, text.c_str());
        lv_obj_set_style_text_color(lbl, lv_color_hex(0x22C55E), LV_PART_MAIN);
        return lbl;
    });

    engine.registerModifier("glow_accent", [](const fyre::lvgl::ParsedModifierCall& call, const fyre::lvgl::FyreNode&, lv_obj_t* obj) {
        if (!call.args.empty() && call.args[0].kind == fyre::lvgl::ModifierArg::Kind::Color) {
            const uint32_t argb = call.args[0].colorArgb;
            lv_obj_set_style_border_color(
                obj,
                lv_color_make((argb >> 16u) & 0xFFu, (argb >> 8u) & 0xFFu, argb & 0xFFu),
                LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 2, LV_PART_MAIN);
            return true;
        }
        return false;
    });

    if (engine.start() != fyre::bridge::Status::Ok) {
        std::cerr << "FyreEngine::start() failed\n";
        return EXIT_FAILURE;
    }

    auto* tab = engine.createTab("https://fyre.local/home");
    if (tab == nullptr) {
        std::cerr << "createTab failed\n";
        return EXIT_FAILURE;
    }
    tab->mount(lv_display_get_screen_active(disp));
    tab->syncGeometry();

    const auto geom = engine.host().geometrySnapshot(tab->tabId());
    std::cout << "FyreStarter mounted " << tab->reconciler().mountedWidgetCount()
              << " LVGL widgets cleanly (tracked geometry: "
              << (geom ? geom->trackedCount() : 0) << ").\n";
    return EXIT_SUCCESS;
}
