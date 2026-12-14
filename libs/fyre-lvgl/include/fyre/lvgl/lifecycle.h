#pragma once

#include "fyre/bridge/lifecycle_store.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/bridge/url_sanitizer.hpp"

#include <functional>
#include <mutex>

namespace fyre::lvgl {

using LifecycleTemplateTier = bridge::LifecycleTier;
using ResolvedLifecycleTemplate = bridge::ResolvedLifecycleTemplate;
using LifecycleContextValues = bridge::LifecycleContextValues;
using FyreLifecycleTemplateStore = bridge::LifecycleTemplateStore;

using bridge::normalizeOrigin;
using bridge::sha256Hex;

// OS reachability monitor forwarding `ReachabilityState` to host (`SPEC.md` §9.4).
class FyreReachabilityMonitor {
public:
    using ChangeCallback = std::function<void(const bridge::ReachabilityState&, bool reconnected)>;

    void setCallback(ChangeCallback cb);
    void updateReachability(bridge::ReachabilityState next);
    [[nodiscard]] bridge::ReachabilityState current() const;

private:
    mutable std::mutex m_mutex;
    bridge::ReachabilityState m_state;
    ChangeCallback m_callback;
};

} // namespace fyre::lvgl
