#pragma once
#include "ui_origin.hpp"
#include <bitset>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>
namespace omg::ui {
struct SurfaceHandle {
    uint64_t owner, generation;
    size_t slot;
    bool operator==(const SurfaceHandle &) const = default;
};
enum class UiSurfaceKind { Overlay2D, WorldScreen3D };
enum class SurfaceState { Active, Throttled, Hidden, Closed };
enum class HitTestResult { Captured, PassThrough };
enum class SurfaceError {
    InvalidSize,
    InvalidScale,
    InvalidRate,
    MissingMount,
    InvalidFrame,
    InvalidRect,
    OriginDenied
};
struct UiSurfaceConfig {
    UiSurfaceKind kind;
    unsigned width, height;
    float devicePixelRatio = 1;
    unsigned targetFps = 60;
    std::string mount;
    uint8_t alphaThreshold = 16;
};
struct Rect {
    unsigned x, y, width, height;
};
struct SharedTexture {
    uintptr_t handle;
    uint64_t readyFence;
    // Full-size R8 plane for overlay hit testing, empty for world screens.
    std::span<const uint8_t> alpha;
};
struct CpuPixels {
    std::span<const uint8_t> bgra;
};
struct SurfaceFrame {
    std::span<const Rect> dirty;
    std::variant<CpuPixels, SharedTexture> pixels;
};
struct Mouse {
    enum Action { Move, Down, Up, Wheel } action;
    unsigned x, y;
    int button, dx, dy;
};
struct Key {
    unsigned code, modifiers;
    bool down;
};
struct Ime {
    enum Action { Compose, Commit, Cancel } action;
    std::u16string text;
};
using Input = std::variant<Mouse, Key, Ime>;
enum class InputResult { Routed, PassThrough, Suspended };
class IUiSurface {
  public:
    virtual ~IUiSurface() = default;
    virtual SurfaceHandle handle() const = 0;
    virtual const UiSurfaceConfig &config() const = 0;
    virtual SurfaceState state() const = 0;
    virtual unsigned frameRate() const = 0;
    virtual void setHidden(bool) = 0;
    virtual void setThrottled(bool) = 0;
    virtual void close() = 0;
    [[nodiscard]] virtual std::expected<OriginPolicy, SurfaceError> navigate(std::string_view) = 0;
    [[nodiscard]] virtual std::expected<void, SurfaceError> submit(SurfaceFrame) = 0;
    virtual HitTestResult hitTest(unsigned x, unsigned y) const = 0;
    [[nodiscard]] virtual InputResult route(const Input &) = 0;
};
struct FrameRecord {
    std::vector<Rect> dirty;
    std::optional<uintptr_t> texture;
    uint64_t readyFence;
};
class NullUiSurface final : public IUiSurface {
    friend class NullSurfaceStore;
    template <class> friend class CefSurfaceFor;
    bool record_ = true;
    NullUiSurface(SurfaceHandle, UiSurfaceConfig);

  public:
    NullUiSurface(const NullUiSurface &) = delete;
    NullUiSurface &operator=(const NullUiSurface &) = delete;
    SurfaceHandle handle() const override { return id_; }
    const UiSurfaceConfig &config() const override { return config_; }
    SurfaceState state() const override { return transitions_.back(); }
    unsigned frameRate() const override;
    void setHidden(bool) override;
    void setThrottled(bool) override;
    void close() override;
    std::expected<OriginPolicy, SurfaceError> navigate(std::string_view) override;
    std::expected<void, SurfaceError> submit(SurfaceFrame) override;
    HitTestResult hitTest(unsigned, unsigned) const override;
    InputResult route(const Input &) override;
    const auto &transitions() const { return transitions_; }
    const auto &inputs() const { return inputs_; }
    const auto &frames() const { return frames_; }
    const auto &navigations() const { return urls_; }

  private:
    void transition(SurfaceState);
    void beginDocument(std::string_view url);
    SurfaceHandle id_;
    UiSurfaceConfig config_;
    bool throttled_{};
    std::bitset<8> captured_;
    std::vector<uint8_t> alpha_;
    std::vector<SurfaceState> transitions_{SurfaceState::Active};
    std::vector<Input> inputs_;
    std::vector<FrameRecord> frames_;
    std::vector<std::string> urls_;
};
// Single UI thread. Borrowed references expire on destroy.
class NullSurfaceStore {
  public:
    NullSurfaceStore();
    NullSurfaceStore(const NullSurfaceStore &) = delete;
    NullSurfaceStore &operator=(const NullSurfaceStore &) = delete;
    [[nodiscard]] std::expected<SurfaceHandle, SurfaceError> create(UiSurfaceConfig);
    NullUiSurface &get(SurfaceHandle);
    void destroy(SurfaceHandle);

  private:
    struct Slot {
        uint64_t generation = 1;
        std::unique_ptr<NullUiSurface> surface;
    };
    uint64_t owner_;
    std::vector<Slot> slots_;
    std::vector<size_t> free_;
};
} // namespace omg::ui
