# Fyre LVGL Starter (`Example/FyreStarter`)

Minimal, self-contained CMake starter proving clean **Layer-2-only** linkage (`fyre::lvgl` -> `fyre::bridge` + LVGL 9.6.0) with:

- Boot-time custom view registration (`<StatusPill>`) before `FyreEngine::start()`
- Boot-time custom LVGL modifier registration (`.glow_accent(...)`)
- Live VML 2.0 + VSS 1.0 rendering onto a real LVGL 9 display
- **Zero** showcase kit bloat and **zero** opt-in privacy module linkage

## Build & Run

```bash
cmake -S Example/FyreStarter -B build-starter -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-starter -j
./build-starter/FyreStarter
```
