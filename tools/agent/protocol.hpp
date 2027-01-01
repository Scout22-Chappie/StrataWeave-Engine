#pragma once

#include "engine/resources/glb_reader.hpp"
#include <glm/gtc/quaternion.hpp>
#include <concepts>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>

namespace agent {
using namespace omg::glb;
using Text = std::string_view;

struct Error : std::runtime_error {
    const char *code;
    Error(const char *category, const std::string &reason) : std::runtime_error(reason), code(category) {}
};
inline void check(bool condition, const char *reason, const char *code = "invalid_params") {
    if (!condition) throw Error(code, reason);
}

// Ownership transfers to the containing object or array. Input Json pointers stay borrowed.
class Value {
    std::unique_ptr<json_object, decltype(&json_object_put)> data;

  public:
    explicit Value(Json v) : data(v, json_object_put) {}
    Value(const std::string &s) : Value(Text(s)) {}
    Value(const char *s) : Value(Text(s)) {}
    Value(Text s) : Value(json_object_new_string_len(s.data(), static_cast<int>(s.size()))) {}
    Value(bool b) : Value(json_object_new_boolean(b)) {}
    template<std::unsigned_integral T> requires (!std::same_as<T, bool>)
    Value(T n) : Value(json_object_new_uint64(n)) {}
    Value(double f) : Value(json_object_new_double(f)) {
        check(std::isfinite(f), "non-finite engine result", "invalid_scene");
    }
    template<glm::length_t N, class T, glm::qualifier Q>
    Value(const glm::vec<N, T, Q> &v) : Value(json_object_new_array_ext(N)) {
        for (glm::length_t i = 0; i < N; ++i) append(v[i]);
    }
    Value(glm::quat q) : Value(glm::vec4(q.x, q.y, q.z, q.w)) {}
    void put(const char *name, Value v) { json_object_object_add(data.get(), name, v.data.release()); }
    void append(Value v) { json_object_array_add(data.get(), v.data.release()); }
    Text encode() const { return json_object_to_json_string_ext(data.get(), JSON_C_TO_STRING_PLAIN); }
};
inline Value object() { return Value(json_object_new_object()); }
inline Value array() { return Value(json_object_new_array()); }

inline void keys(Json v, std::initializer_list<Text> allowed) {
    check(json_object_is_type(v, json_type_object), "expected object");
    json_object_iter it;
    json_object_object_foreachC(v, it) {
        if (std::find(allowed.begin(), allowed.end(), Text(it.key)) == allowed.end())
            throw Error("invalid_params", std::string("unexpected field: ") + it.key);
        check(it.val != nullptr, "unexpected null");
    }
}
inline Text text(Json v, const char *key) {
    auto s = stringValue(field(v, key));
    check(!s.empty() && s.size() <= 1024 && s.find('\0') == Text::npos, "invalid string");
    return s;
}
inline bool flag(Json v, const char *name) {
    auto b = field(v, name);
    check(json_object_is_type(b, json_type_boolean), "expected boolean");
    return json_object_get_boolean(b) != 0;
}
inline glm::vec3 vector3(Json v, const char *name, glm::vec3 fallback = {}) {
    auto a = member(v, name);
    return a ? triple(a) : fallback;
}
inline glm::vec4 vector4(Json v) {
    check(length(v) == 4, "expected vec4");
    return {scalar(item(v, 0)), scalar(item(v, 1)), scalar(item(v, 2)), scalar(item(v, 3))};
}
inline glm::quat rotation(Json v, glm::quat fallback = {1, 0, 0, 0}) {
    auto a = member(v, "rotation");
    if (!a) return fallback;
    auto q = vector4(a);
    check(std::abs(glm::length(q) - 1.f) <= .0001f, "expected unit XYZW rotation");
    return glm::normalize(glm::quat(q.w, q.x, q.y, q.z));
}
inline auto parse(Text line) {
    check(line.find("\\u0000") == Text::npos, "NUL is not permitted", "invalid_json");
    try {
        return parseJson({reinterpret_cast<const std::uint8_t *>(line.data()), line.size()});
    } catch (const std::runtime_error &) {
        throw Error("invalid_json", "expected one UTF-8 JSON object");
    }
}
} // namespace agent
