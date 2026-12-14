#include "fyre/lvgl/lifecycle.h"

namespace fyre::lvgl {

void FyreReachabilityMonitor::setCallback(ChangeCallback cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callback = std::move(cb);
}

void FyreReachabilityMonitor::updateReachability(bridge::ReachabilityState next) {
    ChangeCallback cbCopy;
    bool reconnected = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        reconnected = (!m_state.isConnected && next.isConnected);
        m_state = next;
        cbCopy = m_callback;
    }
    if (cbCopy) {
        cbCopy(next, reconnected);
    }
}

bridge::ReachabilityState FyreReachabilityMonitor::current() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state;
}

} // namespace fyre::lvgl
