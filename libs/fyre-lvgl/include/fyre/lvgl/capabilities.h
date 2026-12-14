#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fyre::lvgl {

// Capability provider protocol (`SPEC.md` §8.1).
class FyreCapabilityProvider {
public:
    virtual ~FyreCapabilityProvider() = default;
    [[nodiscard]] virtual std::string_view capabilityId() const = 0;
    [[nodiscard]] virtual std::string invoke(
        std::string_view method,
        std::string_view payloadJson) = 0;
};

// Pluggable authenticated resource fetchers (`SPEC.md` §8.2).
struct FetchedResource {
    std::vector<uint8_t> data;
    std::optional<std::string> mimeType;
    std::optional<int32_t> statusCode;
    std::optional<std::string> eTag;
    bool ok = false;
};

class FyreImageResourceFetcher {
public:
    virtual ~FyreImageResourceFetcher() = default;
    [[nodiscard]] virtual FetchedResource fetchImageData(
        std::string_view url,
        size_t maxBytes) = 0;
};

class FyreFontResourceFetcher {
public:
    virtual ~FyreFontResourceFetcher() = default;
    [[nodiscard]] virtual FetchedResource fetchFontData(
        std::string_view url,
        size_t maxBytes) = 0;
};

// Tier A Built-In Privacy-Safe Capabilities (Layer 2 Core — ZERO OS privacy frameworks!).

class LvglClipboardCapability final : public FyreCapabilityProvider {
public:
    using ReadBackend = std::function<std::optional<std::string>()>;
    using WriteBackend = std::function<bool(std::string_view)>;

    LvglClipboardCapability(ReadBackend readBackend = {}, WriteBackend writeBackend = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.clipboard"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    [[nodiscard]] std::string readText() const;
    bool writeText(std::string_view text);

private:
    ReadBackend m_readBackend;
    WriteBackend m_writeBackend;
    std::string m_fallbackBuffer;
};

struct PickedFileInfo {
    std::string name;
    std::string uri;
    std::optional<std::string> mimeType;
    std::optional<uint64_t> size;
};

class LvglFilePickerCapability final : public FyreCapabilityProvider {
public:
    using PickHandler = std::function<std::vector<PickedFileInfo>(
        const std::vector<std::string>& accept,
        bool multiple)>;

    explicit LvglFilePickerCapability(PickHandler handler = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.filePicker"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setPickHandler(PickHandler handler);

private:
    PickHandler m_handler;
};

class LvglHapticsCapability final : public FyreCapabilityProvider {
public:
    using PulseHook = std::function<void(std::string_view style)>;

    explicit LvglHapticsCapability(PulseHook hook = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.haptics"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setPulseHook(PulseHook hook);
    [[nodiscard]] uint64_t triggerCount() const noexcept { return m_triggerCount; }
    [[nodiscard]] const std::string& lastStyle() const noexcept { return m_lastStyle; }

private:
    PulseHook m_hook;
    uint64_t m_triggerCount = 0;
    std::string m_lastStyle;
};

class LvglShareCapability final : public FyreCapabilityProvider {
public:
    using ShareTransport = std::function<bool(std::string_view title, std::string_view text, std::string_view url)>;

    explicit LvglShareCapability(ShareTransport transport = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.share"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setTransport(ShareTransport transport);

private:
    ShareTransport m_transport;
};

} // namespace fyre::lvgl
