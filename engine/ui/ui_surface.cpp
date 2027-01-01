#include "ui_surface.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <stdexcept>
namespace omg::ui {
using enum SurfaceState;
NullSurfaceStore::NullSurfaceStore() {
    static std::atomic<uint64_t> next{1};
    owner_ = next.fetch_add(1);
    if (!owner_)
        std::terminate();
}
std::expected<SurfaceHandle, SurfaceError> NullSurfaceStore::create(UiSurfaceConfig c) {
    using enum SurfaceError;
    if (!c.width || !c.height || c.width > 8192 || c.height > 8192)
        return std::unexpected(InvalidSize);
    if (!std::isfinite(c.devicePixelRatio) || c.devicePixelRatio <= 0)
        return std::unexpected(InvalidScale);
    if (!c.targetFps || c.targetFps > 240)
        return std::unexpected(InvalidRate);
    if (c.kind == UiSurfaceKind::WorldScreen3D && c.mount.empty())
        return std::unexpected(MissingMount);
    const auto i = free_.empty() ? slots_.size() : free_.back();
    const SurfaceHandle id{owner_, i == slots_.size() ? 1 : slots_[i].generation, i};
    std::unique_ptr<NullUiSurface> surface(new NullUiSurface(id, std::move(c)));
    if (free_.empty())
        slots_.emplace_back();
    else
        free_.pop_back();
    slots_[i].surface = std::move(surface);
    return id;
}
NullUiSurface &NullSurfaceStore::get(SurfaceHandle id) {
    if (id.owner != owner_ || id.slot >= slots_.size() || slots_[id.slot].generation != id.generation ||
        !slots_[id.slot].surface)
        throw std::logic_error("stale or foreign UI handle");
    return *slots_[id.slot].surface;
}
void NullSurfaceStore::destroy(SurfaceHandle id) {
    auto &s = get(id);
    if (s.state() != Closed)
        s.close();
    auto &slot = slots_[id.slot];
    if (slot.generation != UINT64_MAX) {
        free_.push_back(id.slot);
        ++slot.generation;
    }
    slot.surface.reset();
}
NullUiSurface::NullUiSurface(SurfaceHandle id, UiSurfaceConfig c)
    : id_(id), config_(std::move(c)),
      alpha_(config_.kind == UiSurfaceKind::Overlay2D ? config_.width * config_.height : 0) {}
void NullUiSurface::transition(SurfaceState to) {
    if (state() == Closed)
        throw std::logic_error("surface closed");
    if (!record_)
        transitions_.back() = to;
    else if (state() != to)
        transitions_.push_back(to);
    if (to == Hidden || to == Closed)
        captured_.reset();
}
void NullUiSurface::close() { transition(Closed); }
void NullUiSurface::setHidden(bool hidden) { transition(hidden ? Hidden : throttled_ ? Throttled : Active); }
void NullUiSurface::setThrottled(bool slow) {
    transition(state() == Hidden ? Hidden : slow ? Throttled : Active);
    throttled_ = slow;
}
unsigned NullUiSurface::frameRate() const {
    if (state() == Active)
        return config_.targetFps;
    if (state() == Throttled)
        return std::min(5u, config_.targetFps);
    return 0;
}
std::expected<OriginPolicy, SurfaceError> NullUiSurface::navigate(std::string_view url) {
    if (state() == Closed)
        throw std::logic_error("surface closed");
    const auto policy = classifyOrigin(url);
    if (policy == OriginPolicy::Denied)
        return std::unexpected(SurfaceError::OriginDenied);
    beginDocument(url);
    return policy;
}
void NullUiSurface::beginDocument(std::string_view url) {
    if (record_)
        urls_.emplace_back(url);
    captured_.reset();
    std::ranges::fill(alpha_, 0);
}
std::expected<void, SurfaceError> NullUiSurface::submit(SurfaceFrame frame) {
    if (state() == Closed)
        throw std::logic_error("surface closed");
    const auto w = config_.width, h = config_.height;
    for (auto r : frame.dirty)
        if (!r.width || !r.height || r.x >= w || r.y >= h || r.width > w - r.x || r.height > h - r.y)
            return std::unexpected(SurfaceError::InvalidRect);
    const auto *texture = std::get_if<SharedTexture>(&frame.pixels);
    const auto bytes = texture ? texture->alpha : std::get<CpuPixels>(frame.pixels).bgra;
    if (frame.dirty.empty() ||
        (texture ? (!texture->handle || bytes.size() != alpha_.size()) : bytes.size() != 4 * w * h))
        return std::unexpected(SurfaceError::InvalidFrame);
    if (record_)
        frames_.push_back({{frame.dirty.begin(), frame.dirty.end()},
                           texture ? std::optional(texture->handle) : std::nullopt,
                           texture ? texture->readyFence : 0});
    if (!alpha_.empty()) {
        for (auto r : frame.dirty)
            for (unsigned y = r.y; y < r.y + r.height; ++y)
                for (unsigned x = r.x; x < r.x + r.width; ++x) {
                    const auto i = y * w + x;
                    alpha_[i] = bytes[texture ? i : i * 4 + 3];
                }
    }
    return {};
}
HitTestResult NullUiSurface::hitTest(unsigned x, unsigned y) const {
    if (state() == Closed)
        throw std::logic_error("surface closed");
    if (x >= config_.width || y >= config_.height)
        throw std::out_of_range("UI pixel");
    if (state() == Hidden || (!alpha_.empty() && alpha_[y * config_.width + x] < config_.alphaThreshold))
        return HitTestResult::PassThrough;
    return HitTestResult::Captured;
}
InputResult NullUiSurface::route(const Input &event) {
    if (const auto *m = std::get_if<Mouse>(&event)) {
        const auto hit = hitTest(m->x, m->y);
        if (state() == Hidden)
            return InputResult::Suspended;
        // The recipient of Down owns the matching Up, even across an alpha edge.
        if (m->action == Mouse::Up) {
            if (!captured_.test(m->button))
                return InputResult::PassThrough;
            captured_.reset(m->button);
        } else {
            if (hit == HitTestResult::PassThrough && !(m->action == Mouse::Move && captured_.any()))
                return InputResult::PassThrough;
            if (m->action == Mouse::Down)
                captured_.set(m->button);
        }
    } else {
        if (state() == Closed)
            throw std::logic_error("surface closed");
        if (state() == Hidden)
            return InputResult::Suspended;
    }
    if (record_)
        inputs_.push_back(event);
    return InputResult::Routed;
}
} // namespace omg::ui
