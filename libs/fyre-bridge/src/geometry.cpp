#include "fyre/bridge/geometry.h"

#include "crane_mock.h"

namespace fyre::bridge {

GeometrySnapshot::GeometrySnapshot()
    : m_handle(crane_geometry_create()) {}

GeometrySnapshot::~GeometrySnapshot() {
    if (m_handle != nullptr) {
        crane_geometry_destroy(m_handle);
        m_handle = nullptr;
    }
}

GeometrySnapshot::GeometrySnapshot(GeometrySnapshot&& other) noexcept
    : m_handle(other.m_handle) {
    other.m_handle = nullptr;
}

GeometrySnapshot& GeometrySnapshot::operator=(GeometrySnapshot&& other) noexcept {
    if (this != &other) {
        if (m_handle != nullptr) {
            crane_geometry_destroy(m_handle);
        }
        m_handle = other.m_handle;
        other.m_handle = nullptr;
    }
    return *this;
}

void GeometrySnapshot::reset() {
    if (m_handle != nullptr) {
        crane_geometry_reset(m_handle);
    }
}

void GeometrySnapshot::updateNode(
    NodeId nodeId,
    Rect frame,
    bool isRendered,
    int64_t zOrder,
    std::optional<ScrollMetrics> scroll,
    std::optional<std::string_view> renderedText) {
    if (m_handle == nullptr) {
        return;
    }
    crane_rect_t cRect{frame.x, frame.y, frame.width, frame.height};
    crane_scroll_metrics_t cScroll{};
    if (scroll.has_value()) {
        cScroll.offset_x = scroll->offsetX;
        cScroll.offset_y = scroll->offsetY;
        cScroll.content_width = scroll->contentWidth;
        cScroll.content_height = scroll->contentHeight;
        cScroll.viewport_width = scroll->viewportWidth;
        cScroll.viewport_height = scroll->viewportHeight;
    }
    crane_bytes_t cText{nullptr, 0};
    if (renderedText.has_value()) {
        cText.ptr = reinterpret_cast<const uint8_t*>(renderedText->data());
        cText.len = renderedText->size();
    }
    crane_geometry_update_node(
        m_handle,
        nodeId,
        cRect,
        isRendered,
        zOrder,
        scroll.has_value(),
        cScroll,
        renderedText.has_value(),
        cText);
}

void GeometrySnapshot::updateScroll(NodeId nodeId, ScrollMetrics metrics) {
    if (m_handle == nullptr) {
        return;
    }
    crane_scroll_metrics_t cScroll{
        metrics.offsetX,
        metrics.offsetY,
        metrics.contentWidth,
        metrics.contentHeight,
        metrics.viewportWidth,
        metrics.viewportHeight,
    };
    crane_geometry_update_scroll(m_handle, nodeId, cScroll);
}

void GeometrySnapshot::removeNode(NodeId nodeId) {
    if (m_handle != nullptr) {
        crane_geometry_remove_node(m_handle, nodeId);
    }
}

void GeometrySnapshot::updateViewport(ViewportMetrics vp) {
    if (m_handle == nullptr) {
        return;
    }
    crane_viewport_metrics_t cVp{vp.width, vp.height, vp.scaleFactor, vp.refreshRateHz};
    crane_geometry_update_viewport(m_handle, cVp);
}

ViewportMetrics GeometrySnapshot::viewport() const {
    if (m_handle == nullptr) {
        return {};
    }
    const crane_viewport_metrics_t cVp = crane_geometry_get_viewport(m_handle);
    return ViewportMetrics{cVp.width, cVp.height, cVp.scale_factor, cVp.refresh_rate_hz};
}

std::optional<NodeId> GeometrySnapshot::hitTest(double x, double y) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_node_id hit = kInvalidNodeId;
    if (crane_geometry_hit_test(m_handle, x, y, &hit)) {
        return hit;
    }
    return std::nullopt;
}

std::optional<Rect> GeometrySnapshot::layoutBox(NodeId nodeId) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_rect_t cRect{};
    if (crane_geometry_get_layout_box(m_handle, nodeId, &cRect)) {
        return Rect{cRect.x, cRect.y, cRect.width, cRect.height};
    }
    return std::nullopt;
}

bool GeometrySnapshot::isRendered(NodeId nodeId) const {
    if (m_handle == nullptr) {
        return false;
    }
    return crane_geometry_is_rendered(m_handle, nodeId);
}

std::optional<ScrollMetrics> GeometrySnapshot::scrollPosition(NodeId nodeId) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_scroll_metrics_t cScroll{};
    if (crane_geometry_get_scroll(m_handle, nodeId, &cScroll)) {
        return ScrollMetrics{
            cScroll.offset_x,
            cScroll.offset_y,
            cScroll.content_width,
            cScroll.content_height,
            cScroll.viewport_width,
            cScroll.viewport_height,
        };
    }
    return std::nullopt;
}

std::optional<std::string> GeometrySnapshot::renderedText(NodeId nodeId) const {
    if (m_handle == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (!crane_geometry_get_rendered_text(m_handle, nodeId, &out)) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    std::string text;
    if (out.ptr != nullptr && out.len > 0) {
        text.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return text;
}

size_t GeometrySnapshot::trackedCount() const {
    if (m_handle == nullptr) {
        return 0;
    }
    return crane_geometry_tracked_count(m_handle);
}

} // namespace fyre::bridge
