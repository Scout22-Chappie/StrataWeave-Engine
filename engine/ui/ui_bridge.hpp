#pragma once
#include "ui_origin.hpp"
#include <array>
#include <atomic>
#include <cstddef>
#include <expected>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace omg::ui {
inline constexpr size_t maxCommandBytes = 1024;
using Permissions = unsigned;
enum class BridgeError {
    OriginDenied,
    PermissionDenied,
    FrameTooLarge,
    MalformedJson,
    VersionMismatch,
    UnknownMethod,
    InvalidParams,
    QueueFull
};
// One instance per document. No callbacks or process-local pointers in shared storage.
// The host supplies origin and grants. Only the bridge thread runs the application codec.
template <class Protocol> class DocumentBridge {
  public:
    using Command = typename Protocol::Command;
    using Snapshot = typename Protocol::Snapshot;
    static_assert(std::is_trivially_copyable_v<Command> && std::is_trivially_copyable_v<Snapshot>);

    // SPSC. Only authorized messages can enter; the simulation alone consumes.
    class Queue {
      public:
        static constexpr size_t capacity = 64;
        [[nodiscard]] std::optional<Command> pop() noexcept {
            const auto r = read_.load(std::memory_order_relaxed);
            if (r == write_.load(std::memory_order_acquire))
                return {};
            auto c = items_[r % capacity];
            read_.store(r + 1, std::memory_order_release);
            return c;
        }

      private:
        friend class DocumentBridge;
        std::expected<void, BridgeError> push(const Command &c) noexcept {
            const auto w = write_.load(std::memory_order_relaxed);
            if (w - read_.load(std::memory_order_acquire) == capacity)
                return std::unexpected(BridgeError::QueueFull);
            items_[w % capacity] = c;
            write_.store(w + 1, std::memory_order_release);
            return {};
        }
        std::array<Command, capacity> items_{};
        std::atomic<size_t> read_{}, write_{};
    };

    DocumentBridge(OriginPolicy origin, Permissions grants) : origin_(origin), permissions_(grants) {
        if (grants & ~Protocol::known)
            throw std::invalid_argument("unknown UI permission bits");
    }
    bool canInject() const { return origin_ == OriginPolicy::GameVirtual && permissions_ != 0; }
    bool canReadSnapshot() const { return canInject() && (permissions_ & Protocol::snapshotGrant); }
    [[nodiscard]] std::expected<void, BridgeError> receive(std::string_view frame) {
        if (origin_ != OriginPolicy::GameVirtual)
            return std::unexpected(BridgeError::OriginDenied);
        if (frame.size() > maxCommandBytes)
            return std::unexpected(BridgeError::FrameTooLarge);
        const auto command = Protocol::decode(frame, permissions_);
        if (!command)
            return std::unexpected(command.error());
        return commands_.push(*command);
    }
    [[nodiscard]] std::expected<std::optional<std::string>, BridgeError> takeSnapshot() {
        if (origin_ != OriginPolicy::GameVirtual)
            return std::unexpected(BridgeError::OriginDenied);
        if (!(permissions_ & Protocol::snapshotGrant))
            return std::unexpected(BridgeError::PermissionDenied);
        if (!(middle_.load(std::memory_order_relaxed) & dirty))
            return std::nullopt;
        front_ = middle_.exchange(front_, std::memory_order_acq_rel) & ~dirty;
        return Protocol::encode(slots_[front_]);
    }
    Queue &commands() { return commands_; }
    void publish(const Snapshot &snapshot) noexcept {
        slots_[back_] = snapshot;
        back_ = middle_.exchange(back_ | dirty, std::memory_order_acq_rel) & ~dirty;
    }

  private:
    const OriginPolicy origin_;
    const Permissions permissions_;
    Queue commands_;
    // Triple buffer. The middle slot's high bit marks unread data.
    std::array<Snapshot, 3> slots_{};
    static constexpr unsigned dirty = 4;
    std::atomic<unsigned> middle_{1};
    unsigned back_ = 2, front_ = 0;
};
} // namespace omg::ui
