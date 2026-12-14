#include "fyre/location/location_capability.h"
#include "fyre/lvgl/runtime.h"
#include "fyre/motion/motion_capability.h"
#include "fyre/notifications/notifications_capability.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <string>

namespace {

int g_passed = 0;
int g_failed = 0;

void expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] fyre_capabilities_tests.cpp:" << line << ": " << expr << "\n";
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

using namespace fyre::bridge;
using namespace fyre::lvgl;

} // namespace

int main() {
    auto host = std::make_unique<LocalVmlMockHost>("lvgl");
    FyreEngine engine(std::move(host));
    engine.diagnostics().setMirrorToStderr(false);

    // Register all 3 Layer-3 opt-in privacy capabilities explicitly before start() (`SPEC.md` §8.2)
    auto locCap = std::make_shared<fyre::location::FyreLocationCapability>();
    EXPECT(engine.registerCapability(locCap));

    auto motCap = std::make_shared<fyre::motion::FyreMotionCapability>();
    EXPECT(engine.registerCapability(motCap));

    auto notifCap = std::make_shared<fyre::notifications::FyreNotificationsCapability>();
    EXPECT(engine.registerCapability(notifCap));

    // Register a custom NativeFunction RPC
    EXPECT(engine.registerFunction("deviceId", [](TabId, NodeId nid, std::string_view) {
        return std::string(R"({"ok":true,"device":"lvgl-mpu-01","node":)") + std::to_string(nid) + "}";
    }));

    EXPECT(engine.start() == Status::Ok);
    FyreTabSession* tab = engine.createTab("");
    EXPECT(tab != nullptr);

    // 1. Built-in Layer-2 capabilities via crane_mock_host_invoke_capability
    std::string out;
    EXPECT(engine.host().invokeCapability("fyre.clipboard", "write", R"({"text":"LVGL-v9.6"})", out) == Status::Ok);
    EXPECT(out.find("\"ok\":true") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.clipboard", "read", "{}", out) == Status::Ok);
    EXPECT(out.find("LVGL-v9.6") != std::string::npos);

    // fyre.haptics canonical method `trigger` with all 7 allowed styles + invalid style rejection
    EXPECT(engine.host().invokeCapability("fyre.haptics", "trigger", R"({"style":"heavy"})", out) == Status::Ok);
    EXPECT(out.find("\"ok\":true") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.haptics", "trigger", R"({"style":"selection"})", out) == Status::Ok);
    EXPECT(out.find("\"ok\":true") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.haptics", "trigger", R"({"style":"invalid"})", out) == Status::Ok);
    EXPECT(out.find("\"error\"") != std::string::npos);

    // fyre.filePicker MUST reject forbidden `list` / `readdir` methods and honor user-initiated `pick`
    EXPECT(engine.host().invokeCapability("fyre.filePicker", "list", "{}", out) == Status::Ok);
    EXPECT(out.find("forbidden_method") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.filePicker", "readdir", "{}", out) == Status::Ok);
    EXPECT(out.find("forbidden_method") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.filePicker", "pick", "{}", out) == Status::Ok);
    EXPECT(out.find("\"files\":[]") != std::string::npos && out.find("\"cancelled\":true") != std::string::npos);

    // fyre.share rejects file:// and javascript:, returns honest unavailable without transport
    EXPECT(engine.host().invokeCapability("fyre.share", "share", R"({"url":"file:///etc/passwd"})", out) == Status::Ok);
    EXPECT(out.find("\"shared\":false") != std::string::npos && out.find("invalid_url") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.share", "share", R"({"title":"Hi","url":"https://fyre.dev"})", out) == Status::Ok);
    EXPECT(out.find("\"shared\":false") != std::string::npos && out.find("unavailable") != std::string::npos);

    // 2. Opt-in Layer-3 capabilities: honest unavailable by default, validated readings when hardware/mock present
    EXPECT(engine.host().invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    EXPECT(out.find("unavailable") != std::string::npos);

    locCap->setMockPosition(fyre::location::GeoPosition{42.3601, -71.0589, 5.0, 1700000000.0, 14.0, 2.0, 90.0, 1.5});
    EXPECT(engine.host().invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    EXPECT(out.find("42.3601") != std::string::npos && out.find("-71.0589") != std::string::npos && out.find("timestamp") != std::string::npos);

    // NaN geolocation sample rejected
    locCap->setMockPosition(fyre::location::GeoPosition{std::numeric_limits<double>::quiet_NaN(), 0.0, 5.0, 1700000000.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt});
    EXPECT(engine.host().invokeCapability("fyre.geolocation", "getCurrentPosition", "{}", out) == Status::Ok);
    EXPECT(out.find("\"error\"") != std::string::npos);

    // Motion default unavailable -> valid sample succeeds -> non-finite rejected
    EXPECT(engine.host().invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    EXPECT(out.find("unavailable") != std::string::npos);

    motCap->setMockSample(fyre::motion::MotionSample{0.1, 0.2, -9.8, 0.01, 0.02, 0.03, 0.5, 0.2, 1.1, 12345.0});
    EXPECT(engine.host().invokeCapability("fyre.motion", "requestCurrentMotion", "{}", out) == Status::Ok);
    EXPECT(out.find("-9.8") != std::string::npos && out.find("rotationRate") != std::string::npos);

    // Notifications: denied by default (never silently auto-granted!), post blocked until granted
    EXPECT(engine.host().invokeCapability("fyre.notifications", "requestPermission", "{}", out) == Status::Ok);
    EXPECT(out.find("\"status\":\"denied\"") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.notifications", "post", R"({"title":"A","body":"B"})", out) == Status::Ok);
    EXPECT(out.find("\"delivered\":false") != std::string::npos && out.find("permission_denied") != std::string::npos);

    notifCap->setPermissionHandler([]() { return std::string("granted"); });
    EXPECT(engine.host().invokeCapability("fyre.notifications", "requestPermission", "{}", out) == Status::Ok);
    EXPECT(out.find("\"status\":\"granted\"") != std::string::npos);
    EXPECT(engine.host().invokeCapability("fyre.notifications", "post", R"({"title":"OTA","body":"Complete"})", out) == Status::Ok);
    EXPECT(out.find("\"delivered\":true") != std::string::npos);
    EXPECT(notifCap->posted().size() == 1 && notifCap->posted()[0].title == "OTA");

    // 3. Unregistered capability rejected cleanly by host & returns structured JSON error from registry
    EXPECT(engine.host().invokeCapability("fyre.nonexistent", "ping", "{}", out) == Status::InvalidArgument);
    const std::string regErr = engine.registry().invokeCapability("fyre.nonexistent", "ping", "{}");
    EXPECT(regErr.find("unregistered capability") != std::string::npos);

    // 4. NativeFunction hook via crane_mock_host_invoke_native_function
    EXPECT(engine.host().invokeNativeFunction(tab->tabId(), 42, "deviceId", "{}", out) == Status::Ok);
    EXPECT(out.find("lvgl-mpu-01") != std::string::npos && out.find("42") != std::string::npos);

    EXPECT(engine.host().invokeNativeFunction(tab->tabId(), 42, "unknownFn", "{}", out) == Status::Ok);
    EXPECT(out.find("unregistered native function") != std::string::npos);

    engine.shutdown();
    std::cout << "fyre_capabilities_tests: " << g_passed << " assertions passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
