#include "engine/scene/scene.hpp"
#include "engine/persistence/slot_io.hpp"

#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace omg {
namespace {
// SWSC v1: little endian numeric fields, length-prefixed byte strings and
// explicit presence bytes. Never serialize GLM padding, pointers or handles.
constexpr std::string_view signature = "SWSC\x01";
constexpr std::size_t byteLimit = 64 * 1024 * 1024;
constexpr std::size_t nodeLimit = 262144;
constexpr std::size_t minimumRecord = 4 + 3 * 8 + 7 * 4 + 9;
constexpr std::uint32_t root = std::numeric_limits<std::uint32_t>::max();

template <class T> T littleEndian(T value) {
    if constexpr (std::endian::native == std::endian::big) {
        using Bits = std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>;
        return std::bit_cast<T>(std::byteswap(std::bit_cast<Bits>(value)));
    }
    return value;
}

struct Writer {
    std::string bytes{signature};

    void append(std::string_view data) {
        if (data.size() > byteLimit - bytes.size())
            throw std::length_error("scene exceeds byte limit");
        bytes.append(data);
    }
    template <class T> void field(T value) {
        if constexpr (std::is_enum_v<T>) {
            field(static_cast<std::uint32_t>(value));
        } else if constexpr (std::is_same_v<T, bool>) {
            const char flag = value ? 1 : 0;
            append({&flag, 1});
        } else {
            static_assert(std::is_same_v<T, float> || std::is_same_v<T, double> ||
                          std::is_same_v<T, std::uint32_t>);
            value = littleEndian(value);
            append({reinterpret_cast<const char *>(&value), sizeof(value)});
        }
    }
    void size(std::size_t n) {
        if (n > byteLimit)
            throw std::length_error("scene field exceeds byte limit");
        field(static_cast<std::uint32_t>(n));
    }
    void field(const std::string &s) {
        size(s.size());
        append(s);
    }
    template <class T> void field(const std::vector<T> &v) {
        size(v.size());
        for (const auto &element : v)
            field(element);
    }
    template <class T> bool present(const std::optional<T> &v) {
        field(v.has_value());
        return v.has_value();
    }
    void parent(const std::optional<std::size_t> &index) {
        field(index ? static_cast<std::uint32_t>(*index) : root);
    }
};

struct Reader {
    std::string_view bytes;

    std::string_view take(std::size_t n) {
        if (n > bytes.size())
            throw std::invalid_argument("truncated scene");
        const auto data = bytes.substr(0, n);
        bytes.remove_prefix(n);
        return data;
    }
    template <class T> void field(T &value) {
        if constexpr (std::is_enum_v<T>) {
            std::uint32_t raw;
            field(raw);
            if (raw > std::uint32_t(std::numeric_limits<std::underlying_type_t<T>>::max()))
                throw std::invalid_argument("invalid scene enum");
            value = static_cast<T>(raw);
        } else if constexpr (std::is_same_v<T, bool>) {
            const auto flag = take(1).front();
            if (flag != 0 && flag != 1)
                throw std::invalid_argument("invalid scene flag");
            value = flag == 1;
        } else {
            static_assert(std::is_same_v<T, float> || std::is_same_v<T, double> ||
                          std::is_same_v<T, std::uint32_t>);
            std::memcpy(&value, take(sizeof(T)).data(), sizeof(T));
            value = littleEndian(value);
        }
    }
    std::size_t size(std::size_t minimumBytes) {
        std::uint32_t n;
        field(n);
        if (n > bytes.size() / minimumBytes)
            throw std::invalid_argument("invalid scene field size");
        return n;
    }
    void field(std::string &s) { s.assign(take(size(1))); }
    template <class T> void field(std::vector<T> &v) {
        v.resize(size(4)); // Both a string length and a morph weight occupy at least four bytes.
        for (auto &element : v)
            field(element);
    }
    template <class T> bool present(std::optional<T> &v) {
        bool flag;
        field(flag);
        if (flag)
            v.emplace();
        return flag;
    }
    void parent(std::optional<std::size_t> &index) {
        std::uint32_t value;
        field(value);
        if (value != root)
            index = value;
    }
};

template <class Archive, class Node> void record(Archive &io, Node &n) {
    auto fields = [&](auto &...values) { (io.field(values), ...); };
    auto xyz = [&](auto &v) { fields(v.x, v.y, v.z); };
    io.parent(n.parent);
    xyz(n.transform.position);
    auto &q = n.transform.rotation;
    fields(q.x, q.y, q.z, q.w);
    xyz(n.transform.scale);
    if (io.present(n.name)) fields(n.name->value);
    if (io.present(n.velocity)) xyz(n.velocity->metersPerSecond);
    if (io.present(n.camera)) {
        auto &c = *n.camera;
        fields(c.verticalFov, c.nearPlane, c.farPlane, c.mode, c.orthographicHeight);
    }
    if (io.present(n.mesh)) fields(n.mesh->mesh, n.mesh->materials, n.mesh->weights);
    if (io.present(n.skin)) fields(n.skin->skin);
    if (io.present(n.light)) {
        auto &l = *n.light;
        fields(l.kind);
        xyz(l.color);
        fields(l.intensity, l.range, l.innerCone, l.outerCone);
    }
    if (io.present(n.collider)) {
        auto &c = *n.collider;
        fields(c.shape, c.trigger, c.layer, c.mask);
    }
    if (io.present(n.body)) fields(n.body->motion, n.body->mass);
    if (io.present(n.animation)) {
        auto &a = *n.animation;
        fields(a.clip, a.seconds, a.speed, a.playing);
    }
}

ScenePrefab readPrefab(const std::filesystem::path &path) {
    auto bytes = [&] {
        const auto lock = slot_io::lock(path, false);
        return slot_io::readFile(path, byteLimit);
    }();
    if (!bytes)
        throw std::runtime_error("scene file not found");
    Reader reader{*bytes};
    if (reader.take(signature.size()) != signature)
        throw std::invalid_argument("unsupported scene format");
    const auto count = reader.size(minimumRecord);
    if (count > nodeLimit)
        throw std::length_error("scene exceeds node limit");
    ScenePrefab result;
    result.nodes.resize(count);
    for (auto &n : result.nodes)
        record(reader, n);
    if (!reader.bytes.empty())
        throw std::invalid_argument("trailing scene data");
    return result;
}
} // namespace

void ScenePrefab::save(const std::filesystem::path &path) const {
    if (nodes.size() > nodeLimit)
        throw std::length_error("scene exceeds node limit");
    validate();
    Writer writer;
    writer.size(nodes.size());
    for (const auto &n : nodes)
        record(writer, n);
    const auto lock = slot_io::lock(path, true);
    slot_io::publish(path, lock, writer.bytes);
}

ScenePrefab ScenePrefab::load(const std::filesystem::path &path) {
    auto prefab = readPrefab(path);
    prefab.validate();
    return prefab;
}

void Scene::save(const std::filesystem::path &path) const { capture().save(path); }

std::unique_ptr<Scene> Scene::load(const std::filesystem::path &path) {
    auto scene = std::make_unique<Scene>();
    scene->instantiate(readPrefab(path));
    return scene;
}
} // namespace omg
