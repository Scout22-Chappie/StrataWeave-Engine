#pragma once

#include <json-c/json.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace bench {
using Clock = std::chrono::steady_clock;
using Json = json_object *; // Borrowed; the report root owns the tree.

inline void check(bool ok, const char *reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
inline void text(Json row, const char *name, const char *value) {
    json_object_object_add(row, name, json_object_new_string(value));
}
inline void count(Json row, const char *name, std::uint64_t value) {
    json_object_object_add(row, name, json_object_new_uint64(value));
}
inline void number(Json row, const char *name, double value) {
    check(std::isfinite(value), "non-finite benchmark result");
    json_object_object_add(row, name, json_object_new_double(value));
}
inline Json object(Json row, const char *name) {
    auto child = json_object_new_object();
    json_object_object_add(row, name, child);
    return child;
}

struct Suite {
    bool full;
    Json rows;

    Json start(const char *name) const {
        auto row = json_object_new_object();
        json_object_array_add(rows, row);
        text(row, "case", name);
        return row;
    }
};

class Samples {
    std::vector<double> ms;

  public:
    explicit Samples(unsigned n) { ms.reserve(n); }
    void record(Clock::time_point begin) {
        const auto elapsed = Clock::now() - begin;
        ms.push_back(std::chrono::duration<double, std::milli>(elapsed).count());
    }
    void emit(Json row, const char *metric) {
        check(!ms.empty(), "no samples");
        std::ranges::sort(ms);
        auto result = object(row, metric);
        count(result, "samples", ms.size());
        number(result, "mean", std::accumulate(ms.begin(), ms.end(), 0.) / double(ms.size()));
        number(result, "min", ms.front());
        number(result, "p50", ms[(ms.size() - 1) / 2]);
        number(result, "p95", ms[(95 * ms.size() - 1) / 100]);
        number(result, "max", ms.back());
    }
};

void assets(const Suite &suite);
} // namespace bench
