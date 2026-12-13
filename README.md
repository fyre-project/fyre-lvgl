<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-light.svg" />
    <img alt="fyre" src="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-dark.svg" height="64" />
  </picture>
</p>

# Fyre LVGL

Spec-conformant native **LVGL 9 (`v9.6.0`)** client and 16-screen showcase for **Fyre** (`text/lvgl+vml` & `text/lvgl+vss`), built in C++20 + C17 for **Embedded / IoT TFT Panels**, **Touch Kiosks**, **Automotive Instrument Clusters**, **Round Smartwatches**, and **SDL2 Desktop Simulators**.

---

## Highlights

- **Strict `lvgl` Dialect Normalization (`SPEC.md` §2):** `<!doctype lvgl+vml>`, `text/lvgl+vml` (legacy `application/lvgl+vml` parse alias accepted), `text/lvgl+vss`, shared `text/vss`, and `dialect = "lvgl"`.
- **Powered by `crane-mock` `v0.2.0` (`FYRE_WIRE_V1`):** Zero hand-written VML XML parsers, VSS Core cascades, or RFC 9110 `Accept` parsers — thin C++20 Layer-1 `fyre_bridge` wrapping `libcrane_mock.a`.
- **55 Native LVGL 9 Widgets & Imperative Reconciler:** `VStack`, `HStack`, `ZStack`, `Grid`, `ScrollView`, `Card`, `GroupBox`, `Section`, `List`, `ListItem`, `TabView`, `Tab`, `TileView`, `NavigationStack`, `NavigationLink`, `Spacer`, `Divider`, `Label`, `Text`, `Heading`, `Title`, `Button`, `ImageButton`, `Switch`, `Checkbox`, `Slider`, `Arc`, `Bar`, `ProgressView`, `Spinner`, `Roller`, `Dropdown`, `Spinbox`, `TextArea`, `TextField`, `Keyboard`, `Calendar`, `Chart`, `Table`, `Scale`, `Canvas`, `Line`, `Led`, `Badge`, `Image`, `AsyncImage`, `FontFace`, `Link`, `Modal`, `Dialog`, `ContentUnavailableView`, `Rectangle`, `RoundedRectangle`, `Circle`, `Capsule`.
- **Embedded-First RFC 9110 `Accept` Negotiation:** Live device switching across `kiosk` (`1024×600`), `automotive` (`1280×480`), `watch` (`360×360` round), `iot-tft` (`480×320`), and `desktop-sim` (`1280×800`) carrying `dpi`, `color-depth`, `touch`, `encoder`, `keypad`, `screen-shape`, `color-scheme`, and `reduced-motion`.
- **Strict 4-Layer Architecture & Privacy Isolation:** Opt-in Layer-3 modules (`fyre_location`, `fyre_motion`, `fyre_notifications`) are never linked into `fyre_lvgl`, `FyreLvglShowcase`, or `Example/FyreStarter`.
- **Headless Software Framebuffer PNG Capture:** Render any VML/VSS route offscreen via `--screenshot out.png` using LVGL 9's software draw unit + built-in LodePNG.
- **Zero Warnings & Release Stripping:** 0 compiler/linker warnings (`-Wall -Wextra -Wpedantic`) in Debug, Release, and `Example/FyreStarter`, with debug-only DevTools & overlays strictly compiled out under `NDEBUG`.

---

## Architecture

```text
fyre-lvgl/
├── third_party/
│   ├── crane-mock/            # Vendored crane-mock v0.2.0 headers & libcrane_mock.a
│   └── lvgl_conf/lv_conf.h    # LVGL v9.6.0 config (SDL2, Flex/Grid, TinyTTF, LodePNG, BMP, SW draw)
├── libs/
│   ├── fyre-bridge/           # Layer 1: C++20 FYRE_WIRE_V1 codec + CraneMockHost + GeometrySnapshot
│   ├── fyre-lvgl/             # Layer 2: FyreEngine, Reconciler, ModifierParser, Lifecycle, Nav, A11y
│   ├── fyre-location/         # Layer 3 (Opt-in): fyre.geolocation
│   ├── fyre-motion/           # Layer 3 (Opt-in): fyre.motion
│   ├── fyre-notifications/    # Layer 3 (Opt-in): fyre.notifications
│   └── fyre-showcase-kit/     # Layer 4: 16 canonical VML/VSS screens & ShowcaseController
├── app/                       # Layer 4: FyreLvglShowcase (SDL2 simulator + headless PNG renderer)
├── Example/FyreStarter/       # Layer 4: Minimal standalone Layer-2-only starter app
└── scripts/
    ├── sync-crane-mock.sh     # Syncs crane-mock v0.2.0 native libraries
    ├── run-showcase.sh        # One-command build, test, run, and headless screenshot launcher
    └── benchmark.sh           # Release 0-warning build, CTest, 200-op burst, privacy & nm audit
```

---

## 16-Route Canonical Showcase

| # | Route | Screen | Highlights |
| :-: | :--- | :--- | :--- |
| 01 | `/counter` | **Counter & Overview** | Incremental `SetText` `RenderOp` diffs, dialect & `crane-mock` `v0.2.0` badges |
| 02 | `/device-native` | **Device-Native (`Accept`)** | Live RFC 9110 `Accept` switching (`kiosk`, `automotive`, `watch`, `iot-tft`, `desktop-sim`) |
| 03 | `/vss` | **View Style Sheets (VSS 1.0)** | External `/styles/lvgl.vss` + `@import /styles/tokens.vss` + inline `<style>`, `@layer`, `@media`, `@supports`, `&`, `var()`, `attr()`, `reset;` |
| 04 | `/typography` | **Typography & Fonts** | Montserrat scale (`10..32px`), `<Heading>`, `<Title>`, TinyTTF SFNT `<FontFace>` registry |
| 05 | `/buttons` | **Buttons, Menus & Actions** | `lv_button` variants/roles, `<Dropdown>`, PascalCase `<Link>`, `<Badge>` |
| 06 | `/forms` | **Forms & Controls** | `<TextField>`, `<TextArea>`, `<Switch>`, `<Checkbox>`, `<Slider>`, `<Arc>`, `<Spinbox>`, `<Roller>`, `<Calendar>` |
| 07 | `/indicators` | **Indicators & Feedback** | `<Bar>`, `<ProgressView>`, `<Spinner>`, `<Arc>` gauge, `<Led>`, ARIA `status`/`alert` |
| 08 | `/layout` | **Layout & Grids** | `<VStack>`, `<HStack>`, `<ZStack>`, `<Grid>`, `<Card>`, `<GroupBox>`, `<Section>`, `<Spacer>`, `<Divider>` |
| 09 | `/collections` | **Lists, Tables & Collections** | `<Table>`, `<List>` / `<ListItem>`, `<TabView>` / `<Tab>` |
| 10 | `/graphics` | **Graphics, Shapes & Charts** | `<Rectangle>`, `<RoundedRectangle>`, `<Circle>`, `<Capsule>`, `<Line>`, `<Chart>`, `<Scale>`, `<Canvas>` |
| 11 | `/animations` | **Motion & Animations** | `anim_time(...)`, `<Spinner>`, and `reduced-motion` synchronization |
| 12 | `/media` | **Images & Symbols** | `<Image>` + `<AsyncImage>` `phase.empty` / `phase.success` / `phase.failure` slots |
| 13 | `/navigation` | **Navigation, Sheets & Dialogs** | Push/pop stack, 16-entry frozen snapshot LRU, `sheet` vs `fullScreenCover`, `lv_msgbox` dialogs |
| 14 | `/lifecycle` | **Lifecycle & Offline** | 4-tier `<head>` cascade, SHA-256 disk JSON cache, `overlay`/`replace`, zero-JS `retry`/`reload`/`back` |
| 15 | `/resiliency` | **Resiliency & Diagnostics Lab** | Fault-isolated unknown tags, casing typos, broken modifiers, `NaN`/unsafe URLs, throwing custom view |
| 16 | `/benchmark` | **Benchmark & Diff Stress** | 200-op live `RenderCommit` burst across 20 LVGL rows with `p50`/`p95` microsecond telemetry |

---

## Build, Test, Run & Benchmark

Requires **CMake 3.24+**, **Ninja**, a **C++20 / C17** compiler, and **SDL2** (for desktop simulator windowing; headless software mode works without a window).

```bash
# Build all libraries, tests, and FyreLvglShowcase
./scripts/run-showcase.sh build

# Run full 10-category CTest conformance suite
./scripts/run-showcase.sh test

# Launch interactive SDL2 showcase on any route and device preset
./scripts/run-showcase.sh run --route /vss --target desktop-sim
./scripts/run-showcase.sh run --route /device-native --target automotive

# Render any route headlessly to a real PNG framebuffer screenshot
./scripts/run-showcase.sh screenshot --route /vss --out /tmp/fyre-lvgl-vss.png

# Run Release 0-warning build, CTest, 200-op burst, privacy audit, and DEBUG symbol audit
./scripts/benchmark.sh
```

---

## Companion Specifications

- [Fyre Native Client Specification (`SPEC.md` v1.0.0)](https://github.com/fyre-project/client-spec/blob/main/SPEC.md)
- [View Markup Language (VML) 2.0](https://github.com/fyre-project/vml-spec/blob/main/SPEC.md)
- [View Style Sheets (VSS) 1.0](https://github.com/fyre-project/vss-spec/blob/main/SPEC.md)
- [Shared Zig Mock Engine (`crane-mock` `v0.2.0`)](https://github.com/fyre-project/crane-mock)
- [Crane Web Engine](https://github.com/fyre-project/crane)

---

## License

Licensed under the [MIT License](LICENSE).
