#pragma once

#include "engine/core/event_dispatcher.hpp"
#include "engine/core/events.hpp"
#include "engine/core/resource_store.hpp"
#include "engine/resources/paths.hpp"
#include "engine/threading/task_system.hpp"

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <memory_resource>
#include <span>
#include <string>
#include <type_traits>
#include <typeindex>
#include <vector>

namespace omg {
enum class ResourceType { shader, texture, mesh, material, audio, scene, prefab, animation, collider };
enum class ResourceState { unloaded, loading, ready, failed };
struct ResourceId {
    ResourceType type;
    std::string name;
    auto operator<=>(const ResourceId &) const = default;
};

struct CpuResourceTag;
struct ResourceNotification {
    ResourceEvent event;
    ResourceId asset;
    Handle<CpuResourceTag> handle;
};
template <class T> struct ResourceHandle {
    Handle<CpuResourceTag> id;
    bool operator==(const ResourceHandle &) const = default;
};

// Loaders for assets with separately allocated storage can supply the complete
// byte charge. Plain values cost sizeof(T); byte buffers cost their byte length.
template <class T> struct ResourcePayload {
    T value;
    std::size_t bytes;
};

// Owner-thread catalog. Workers only access captured publication slots;
// TaskSystem orders and synchronizes a producer with all its consumers.
class ResourceManager {
    using Id = Handle<CpuResourceTag>;
    struct Publication {
        std::shared_ptr<const void> data;
        std::size_t bytes{};
    };
    using Inputs = std::vector<std::shared_ptr<const Publication>>;
    using Build = std::function<void(Publication &, const Inputs &)>;
    struct Entry {
        ResourceId id;
        std::type_index representation;
        std::size_t order;
        std::shared_ptr<Build> build;
        std::vector<Id> inputs, outputs;
        std::shared_ptr<Publication> publication;
        mutable std::shared_ptr<const Publication> previous;
        std::optional<Task> task;
        std::size_t clients{1}, deferred{}, accounted{};
        Id older, newer;
        bool reported{};

        Entry(ResourceId key, std::type_index type, std::size_t sequence, std::shared_ptr<Build> loader,
              std::span<const Id> dependencies)
            : id(std::move(key)), representation(type), order(sequence), build(std::move(loader)),
              inputs(dependencies.begin(), dependencies.end()) {}

        std::size_t references() const { return clients + outputs.size(); }
        const Publication *available() const {
            if (task->state() == TaskState::completed) {
                previous.reset();
                return publication.get();
            }
            return previous.get();
        }
    };
    struct Deferred { Id id; Task fence; };

  public:
    using Bytes = std::vector<std::byte>;
    explicit ResourceManager(TaskSystem &workers,
                             std::pmr::memory_resource *memory = std::pmr::get_default_resource())
        : workers_(workers),
          index_(memory ? memory : throw std::invalid_argument("missing index allocator")) {}

    EventDispatcher<ResourceNotification> &events() { return events_; }

    void dispatchEvents() {
        if (events_.observed()) {
            entries_.each([this](Id handle, Entry &entry) {
                if (entry.reported || !entry.task->finished())
                    return;
                events_.post({entry.task->error() ? ResourceEvent::failed : ResourceEvent::loaded,
                              entry.id, handle});
                entry.reported = true;
            });
        }
        collect();
        events_.dispatch();
    }

    template <class T, class Loader>
    ResourceHandle<T> request(ResourceType type, std::string name, Loader load) {
        return requestAfter<T>(type, std::move(name), std::move(load));
    }

    // Edges always point to older requests. The worker receives const references
    // in argument order and is skipped if a prerequisite fails or is cancelled.
    template <class T, class Loader, class... D>
    ResourceHandle<T> requestAfter(ResourceType type, std::string name, Loader load,
                                   ResourceHandle<D>... dependencies) {
        if (name.empty())
            throw std::invalid_argument("empty resource name");
        if (!(held(dependencies) && ...))
            throw std::invalid_argument("unowned resource dependency");
        const std::array<Id, sizeof...(D)> inputs{dependencies.id...};
        ResourceId id{type, std::move(name)};
        if (auto it = index_.find(id); it != index_.end()) {
            auto &entry = *entries_.get(it->second);
            if (entry.representation != typeid(T) || !std::ranges::equal(entry.inputs, inputs))
                throw std::invalid_argument("conflicting resource representation or dependencies");
            checkReference(entry);
            if (!entry.references())
                unlinkIdle(entry);
            ++entry.clients;
            return {it->second};
        }
        auto build = std::make_shared<Build>([load = std::move(load)](Publication &out, const Inputs &sources) mutable {
            auto invoke = [&]<std::size_t... I>(std::index_sequence<I...>) -> decltype(auto) {
                return std::invoke(load, *static_cast<const D *>(sources[I]->data.get())...);
            };
            constexpr auto indices = std::index_sequence_for<D...>{};
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(invoke(indices))>, ResourcePayload<T>>) {
                auto result = invoke(indices);
                out.bytes = result.bytes;
                out.data = std::make_shared<const T>(std::move(result.value));
            } else {
                auto data = std::make_shared<const T>(invoke(indices));
                if constexpr (std::is_same_v<T, Bytes>)
                    out.bytes = data->size();
                else
                    out.bytes = sizeof(T);
                out.data = std::move(data);
            }
        });
        if (sequence_ == std::numeric_limits<std::size_t>::max())
            throw std::length_error("resource order exhausted");
        const auto handle = entries_.emplace(std::move(id), typeid(T), ++sequence_, std::move(build), inputs);
        auto &entry = *entries_.get(handle);
        try {
            index_.emplace(entry.id, handle);
            for (auto dependency : inputs) {
                auto &input = *entries_.get(dependency);
                checkReference(input);
                input.outputs.push_back(handle);
            }
            start(entry);
        } catch (...) {
            for (auto dependency : inputs)
                std::erase(entries_.get(dependency)->outputs, handle);
            index_.erase(entry.id);
            entries_.erase(handle);
            throw;
        }
        return {handle};
    }

    ResourceHandle<Bytes> requestFile(ResourceType type, const std::filesystem::path &path) {
        const auto absolute = resourcePath(path);
        return request<Bytes>(type, resourceName(absolute), [absolute] {
            std::ifstream file(absolute, std::ios::binary | std::ios::ate);
            const auto length = static_cast<std::streamoff>(file.tellg());
            if (length < 0 || !file.seekg(0))
                throw std::runtime_error("cannot open resource: " + resourceName(absolute));
            Bytes bytes(static_cast<std::size_t>(length));
            if (length && !file.read(reinterpret_cast<char *>(bytes.data()), length))
                throw std::runtime_error("cannot read resource: " + resourceName(absolute));
            return bytes;
        });
    }

    // One explicit hot reload schedules the affected DAG in creation order.
    // Refuse overlapping rebuilds instead of concurrently calling a stateful loader.
    template <class T> bool reload(ResourceHandle<T> handle) {
        if (!lookup(handle))
            return false;
        auto *entry = entries_.get(handle.id);
        std::map<std::size_t, Entry *> affected{{entry->order, entry}};
        for (const auto &[order, current] : affected) {
            if (!current->task->finished())
                return false;
            for (auto output : current->outputs) {
                auto *next = entries_.get(output);
                affected.emplace(next->order, next);
            }
        }
        for (const auto &[order, current] : affected)
            start(*current);
        return true;
    }

    template <class T> ResourceState state(ResourceHandle<T> handle) const {
        auto entry = lookup(handle);
        if (!entry)
            return ResourceState::unloaded;
        switch (entry->task->state()) {
        case TaskState::completed:
            return ResourceState::ready;
        case TaskState::cancelled:
        case TaskState::failed:
            return ResourceState::failed;
        default:
            return ResourceState::loading;
        }
    }
    template <class T> void wait(ResourceHandle<T> handle) const {
        auto entry = lookup(handle);
        if (!entry)
            throw std::out_of_range("expired resource handle");
        entry->task->get();
    }
    template <class T> std::exception_ptr error(ResourceHandle<T> handle) const {
        const auto *entry = lookup(handle);
        if (!entry)
            throw std::out_of_range("expired resource handle");
        return entry->task->error();
    }
    template <class T> std::shared_ptr<const T> get(ResourceHandle<T> handle) const {
        const auto *entry = lookup(handle);
        const auto *snapshot = entry ? entry->available() : nullptr;
        return snapshot ? std::static_pointer_cast<const T>(snapshot->data) : nullptr;
    }
    template <class T> std::size_t references(ResourceHandle<T> handle) const {
        const auto *entry = lookup(handle);
        return entry ? entry->references() : 0;
    }
    template <class T> std::span<const Id> dependencies(ResourceHandle<T> handle) const {
        const auto *entry = lookup(handle);
        if (!entry)
            throw std::out_of_range("expired resource handle");
        return entry->inputs;
    }
    template <class T> bool cancelIfExclusive(ResourceHandle<T> handle) {
        const auto *entry = lookup(handle);
        return entry && entry->clients == 1 && !entry->deferred && entry->outputs.empty() &&
               workers_.cancel(*entry->task);
    }
    template <class T> bool release(ResourceHandle<T> handle) {
        if (!held(handle))
            return false;
        dropClient(handle.id);
        if (!budget_)
            trim();
        return true;
    }
    template <class T> bool releaseAfter(ResourceHandle<T> handle, const Task &fence) {
        if (!held(handle))
            return false;
        if (fence.finished())
            return release(handle);
        deferred_.push_back({handle.id, fence});
        ++entries_.get(handle.id)->deferred;
        return true;
    }

    // A positive soft budget keeps unused resources in least-recently-released
    // order until collect(). Never evict a client, a fence or a dependency pin.
    void setBudget(std::size_t bytes) {
        budget_ = bytes;
        collect();
    }
    std::size_t residentBytes() {
        std::size_t total = 0;
        entries_.each([&](Id, Entry &entry) {
            const auto *data = entry.available();
            entry.accounted = data ? data->bytes : 0;
            if (entry.accounted > std::numeric_limits<std::size_t>::max() - total)
                throw std::overflow_error("resource byte count overflow");
            total += entry.accounted;
        });
        return total;
    }
    void collect() {
        std::erase_if(deferred_, [&](const Deferred &pending) {
            if (!pending.fence.finished())
                return false;
            --entries_.get(pending.id)->deferred;
            dropClient(pending.id);
            return true;
        });
        trim();
    }

  private:
    template <class T> const Entry *lookup(ResourceHandle<T> handle) const {
        const auto *entry = entries_.get(handle.id);
        return entry && entry->representation == typeid(T) ? entry : nullptr;
    }
    template <class T> bool held(ResourceHandle<T> handle) const {
        const auto *entry = lookup(handle);
        return entry && entry->clients > entry->deferred;
    }
    static void checkReference(const Entry &entry) {
        if (entry.references() == std::numeric_limits<std::size_t>::max())
            throw std::length_error("too many resource references");
    }
    void start(Entry &entry) {
        Inputs inputs;
        std::vector<Task> tasks;
        inputs.reserve(entry.inputs.size());
        tasks.reserve(entry.inputs.size());
        for (auto id : entry.inputs) {
            auto *input = entries_.get(id);
            inputs.push_back(input->publication);
            tasks.push_back(*input->task);
        }
        auto out = std::make_shared<Publication>();
        auto task = workers_.submitAfter(tasks, [build = entry.build, inputs = std::move(inputs), out] {
            (*build)(*out, inputs);
        });
        if (entry.task && entry.task->state() == TaskState::completed)
            entry.previous = std::move(entry.publication);
        entry.publication = std::move(out);
        entry.task = std::move(task);
        entry.reported = false;
    }
    void dropClient(Id id) {
        auto &entry = *entries_.get(id);
        --entry.clients;
        if (!entry.references())
            pushIdle(id, entry);
    }
    void pushIdle(Id id, Entry &entry) {
        entry.older = newest_;
        if (newest_ != Id{})
            entries_.get(newest_)->newer = id;
        else
            oldest_ = id;
        newest_ = id;
    }
    void unlinkIdle(Entry &entry) {
        if (entry.older != Id{})
            entries_.get(entry.older)->newer = entry.newer;
        else
            oldest_ = entry.newer;
        if (entry.newer != Id{})
            entries_.get(entry.newer)->older = entry.older;
        else
            newest_ = entry.older;
        entry.older = entry.newer = {};
    }
    void trim() {
        if (oldest_ == Id{})
            return;
        auto bytes = budget_ ? residentBytes() : 0;
        while (oldest_ != Id{} && (!budget_ || bytes > budget_)) {
            const auto id = oldest_;
            auto &entry = *entries_.get(id);
            if (events_.observed())
                events_.post({ResourceEvent::unloaded, entry.id, id});
            if (budget_)
                bytes -= entry.accounted;
            unlinkIdle(entry);
            for (auto input : entry.inputs) {
                auto &producer = *entries_.get(input);
                if (std::erase(producer.outputs, id) && !producer.references())
                    pushIdle(input, producer);
            }
            index_.erase(entry.id);
            entries_.erase(id);
        }
    }

    EventDispatcher<ResourceNotification> events_;
    TaskSystem &workers_;
    ResourceStore<Entry, CpuResourceTag> entries_;
    std::pmr::map<ResourceId, Id> index_;
    std::vector<Deferred> deferred_;
    std::size_t sequence_{}, budget_{};
    Id oldest_, newest_;
};
} // namespace omg
