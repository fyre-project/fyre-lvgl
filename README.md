<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-light.svg" />
    <img alt="fyre" src="https://raw.githubusercontent.com/fyre-project/fyre-brand/main/svg/fyre-lockup-dark.svg" height="64" />
  </picture>
</p>

# Fyre LVGL

Spec-conformant native **LVGL 9 (`v9.6.0`)** client and 16-screen showcase for **Fyre** (`client-spec v1.2.0`, VML `2.1.0`, VSS `1.1.0`, `text/lvgl+vml` & `text/lvgl+vss`), built in C++20 + C17 for **Embedded Linux / MPU devices (`>= 64 MB RAM`)**, **Touch Kiosks**, **Automotive Instrument Clusters**, **Smartwatches**, and **SDL2 Desktop Simulators**.

> **Target Hardware Scope:** `fyre-lvgl` targets **Embedded Linux / MPU** systems (ARM64/ARMv7 SoCs, kiosks, automotive clusters, Linux-class wearables, and host `desktop-sim` with **>= 64 MB RAM** and POSIX/C++20 runtime support). It uses `std::thread`, `std::filesystem`, and `fyre-bridge-cpp` over `crane-mock` / Crane — it is **not** intended for bare-metal KB-class microcontrollers (e.g., 64–512 KB SRAM Cortex-M / ESP32 MCUs without an MPU/OS heap).

---

## Highlights

- **Strict `lvgl` Dialect & Unidirectional Flow (`SPEC.md` §2 & §4):** `<!doctype lvgl+vml>`, `text/lvgl+vml` (legacy `application/lvgl+vml` parse alias accepted), `text/lvgl+vss`, shared `text/vss`, `dialect = "lvgl"`, and 100% unidirectional data flow (`EditControl` with monotonic `editRevision` + `CustomEvent` — zero two-way `$` bindings or local DOM attribute writebacks).
- **Powered by Shared `fyre-bridge-cpp` (`v0.3.0`) & `crane-mock` (`v0.3.0`):** Consumes the hardened shared Layer-1 `fyre::bridge` library with `noexcept` C-ABI trampolines, bounded `DecodeBudget`, iterative 2,000-depth `FYRE_WIRE_V1` codec, atomic sequence/batch rollback with `UINT64_MAX -> 1` wraparound, origin-keyed 4-tier lifecycle cache, and canonical URL sanitization.
- **55 Native LVGL 9 Widgets & Truthful Dialect Manifest:** Every advertised element, observed attribute, template slot, and control schema in `DialectManifest` maps 1:1 to real LVGL 9 rendering behavior.
- **Hardened Media & Font Pipeline:** Pure C++20 thread-safe PNG & overflow-safe BMP decoder running off-thread without touching LVGL's `LV_OS_NONE` allocator, pre-decode header dimension caps (`1024×1024` embedded/watch, `4096×4096` desktop/kiosk/automotive), jailed bundled asset root (no arbitrary filesystem reads), and UAF-safe deferred `lv_tiny_ttf_destroy` font reclamation.
- **Embedded-First RFC 9110 `Accept` Negotiation:** Live device switching across `kiosk` (`1024×600`), `automotive` (`1280×480`), `watch` (`360×360` round), `iot-tft` (`480×320`), and `desktop-sim` (`1280×800`).
- **Strict 4-Layer Architecture & Privacy Isolation:** Opt-in Layer-3 modules (`fyre_location`, `fyre_motion`, `fyre_notifications`) are never linked into `fyre_lvgl`, `FyreLvglShowcase`, or `Example/FyreStarter`.
- **Zero Warnings, CMake Install Packaging & TCK Verified:** 0 compiler/linker warnings (`-Wall -Wextra -Wpedantic`) in Debug, Release, and `Example/FyreStarter`, full `fyre-lvglConfig.cmake` install/export support, debug-only DevTools stripping under `NDEBUG`, and 100% `fyre-tck` pass rate.

---

## Architecture

```text
fyre-lvgl/
├── cmake/
│   └── fyre-lvglConfig.cmake.in  # CMake package config for find_package(fyre-lvgl CONFIG)
├── third_party/
│   ├── crane-mock/               # SHA-256 verified crane-mock v0.3.0 headers & native archives
│   └── lvgl_conf/lv_conf.h       # LVGL v9.6.0 config (SDL2, Flex/Grid, TinyTTF, SW draw)
├── libs/
│   ├── fyre-lvgl/                # Layer 2: FyreEngine, Reconciler, ModifierParser, Media, Fonts, A11y
│   ├── fyre-location/            # Layer 3 (Opt-in): fyre.geolocation
│   ├── fyre-motion/              # Layer 3 (Opt-in): fyre.motion
│   ├── fyre-notifications/       # Layer 3 (Opt-in): fyre.notifications
│   └── fyre-showcase-kit/        # Layer 4: 16 canonical VML 2.1 / VSS 1.1 screens & controller
├── app/                          # Layer 4: FyreLvglShowcase (SDL2 simulator + headless PNG renderer)
├── Example/FyreStarter/          # Layer 4: Minimal standalone Layer-2-only starter app
└── scripts/
    ├── sync-crane-mock.sh        # Syncs & SHA-256 verifies crane-mock v0.3.0 native libraries
    ├── run-tck-adapter.sh        # Runs fyre-tck golden wire/store/security/capability suite
    ├── run-showcase.sh           # One-command build, test, run, and headless screenshot launcher
    └── benchmark.sh              # Release 0-warning build, CTest, 200-op burst, privacy & nm audit
```

Layer 1 (`fyre::bridge`) is provided by the shared sibling/fetched [`fyre-bridge-cpp`](https://github.com/fyre-project/fyre-bridge-cpp) (`v0.3.0`) package.

---

## 16-Route Canonical Showcase

| # | Route | Screen | Highlights |
| :-: | :--- | :--- | :--- |
| 01 | `/counter` | **Counter & Overview** | Incremental `SetText` `RenderOp` diffs (zero local style reset), `crane-mock` `v0.3.0` |
| 02 | `/device-native` | **Device-Native (`Accept`)** | Live RFC 9110 `Accept` switching (`kiosk`, `automotive`, `watch`, `iot-tft`, `desktop-sim`) |
| 03 | `/vss` | **View Style Sheets (VSS 1.1)** | External `/styles/lvgl.vss` + `@import /styles/tokens.vss` + inline `<style>`, `@layer`, `@media`, `@supports`, `&`, `var()`, `attr()`, `reset;` |
| 04 | `/typography` | **Typography & Fonts** | Montserrat scale (`10..36px`), `<Heading>`, `<Title>`, TinyTTF SFNT `<FontFace>` registry |
| 05 | `/buttons` | **Buttons, Menus & Actions** | `lv_button` variants/roles, `<Dropdown>`, PascalCase `<Link>`, `<Badge>` |
| 06 | `/forms` | **Forms & Controls** | Unidirectional `<TextField>`, `<TextArea>`, `<Switch>`, `<Checkbox>`, `<Slider>`, `<Arc>`, `<Spinbox>`, `<Roller>`, `<Calendar>` |
| 07 | `/indicators` | **Indicators & Feedback** | `<Bar>`, `<ProgressView>`, `<Spinner>`, `<Arc>` gauge, `<Led>`, ARIA `status`/`alert` |
| 08 | `/layout` | **Layout & Grids** | `<VStack>`, `<HStack>`, `<ZStack>`, `<Grid>`, `<Card>`, `<GroupBox>`, `<Section>`, `<Spacer>`, `<Divider>` |
| 09 | `/collections` | **Lists, Tables & Collections** | `<Table>`, `<List>` / `<ListItem>`, `<TabView>` / `<Tab>` |
| 10 | `/graphics` | **Graphics, Shapes & Charts** | `<Rectangle>`, `<RoundedRectangle>`, `<Circle>`, `<Capsule>`, `<Line>`, `<Chart>`, `<Scale>`, `<Canvas>` |
| 11 | `/animations` | **Motion & Animations** | `anim_time(...)`, `<Spinner>`, and `reduced-motion` synchronization |
| 12 | `/media` | **Images & Symbols** | `<Image>` + `<AsyncImage>` `phase.empty` / `phase.success` / `phase.failure` slots |
| 13 | `/navigation` | **Navigation, Sheets & Dialogs** | Push/pop stack, 16-entry frozen snapshot LRU, `sheet` vs `fullScreenCover`, `lv_msgbox` dialogs |
| 14 | `/lifecycle` | **Lifecycle & Offline** | Origin-keyed 4-tier `<head>` cascade, SHA-256 disk JSON cache, `overlay`/`replace`, zero-JS `retry`/`reload`/`back` |
| 15 | `/resiliency` | **Resiliency & Diagnostics Lab** | Fault-isolated unknown tags, casing typos, broken modifiers, `NaN`/unsafe URLs, throwing custom view |
| 16 | `/benchmark` | **Benchmark & Diff Stress** | 200-op live `RenderCommit` burst across 20 LVGL rows with `p50`/`p95` microsecond telemetry |

---

## Build, Test, TCK, Install & Benchmark

Requires **CMake 3.24+**, **Ninja**, a **C++20 / C17** compiler, and **SDL2** (for desktop simulator windowing; headless software mode works without a window).

```bash
# Build all libraries, tests, and FyreLvglShowcase
./scripts/run-showcase.sh build

# Run full CTest conformance suite (including Category 11 interactive & TCK tests)
./scripts/run-showcase.sh test

# Run the fyre-tck golden fixture adapter
./scripts/run-tck-adapter.sh

# Launch interactive SDL2 showcase on any route and device preset
./scripts/run-showcase.sh run --route /vss --target desktop-sim
./scripts/run-showcase.sh run --route /device-native --target automotive

# Render any route headlessly to a real PNG framebuffer screenshot
./scripts/run-showcase.sh screenshot --route /vss --out /tmp/fyre-lvgl-vss.png

# Install CMake package (fyre-lvglConfig.cmake + fyre-bridgeConfig.cmake + lvglConfig.cmake)
cmake --install build --prefix /path/to/prefix

# Run Release 0-warning build, CTest, 200-op burst, privacy audit, and DEBUG symbol audit
./scripts/benchmark.sh
```

---

## Companion Specifications

- [Fyre Native Client Specification (`SPEC.md` v1.2.0)](https://github.com/fyre-project/client-spec/blob/main/SPEC.md)
- [View Markup Language (VML) 2.1.0](https://github.com/fyre-project/vml-spec/blob/main/SPEC.md)
- [View Style Sheets (VSS) 1.1.0](https://github.com/fyre-project/vss-spec/blob/main/SPEC.md)
- [Shared C++20 Wire Bridge (`fyre-bridge-cpp` `v0.3.0`)](https://github.com/fyre-project/fyre-bridge-cpp)
- [Shared Zig Mock Engine (`crane-mock` `v0.3.0`)](https://github.com/fyre-project/crane-mock)
- [Crane Web Engine](https://github.com/crana-casa/crane)

---

## License

Licensed under the [MIT License](LICENSE).
