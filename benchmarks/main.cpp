#include "stats.hpp"
#include <engine/memory/counting_resource.hpp>
#include <engine/physics/rigid_world.hpp>
#include <engine/scene/scene.hpp>
#include <engine/threading/task_system.hpp>
#include <engine/world/coordinates.hpp>
#include "../engine/platform/process_memory.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string_view>

namespace bench {
namespace {
constexpr double dt = 1. / 60.;

void frames(const Suite &suite, unsigned entities, glm::dvec3 origin = {}) {
    auto row = suite.start(origin.x ? "large_world" : "entities");
    count(row, "entities", entities);
    number(row, "origin_x_m", origin.x);
    omg::Scene scene;
    std::vector<omg::Entity> moving;
    moving.reserve(entities);
    for (unsigned i = 0; i < entities; ++i) {
        const auto id = scene.create({origin + glm::dvec3(i % 100, i / 100, 0)});
        scene.entities().add<omg::Velocity>(id, omg::Velocity{{15, 0, 0}});
        moving.push_back(id);
    }
    const unsigned n = suite.full ? 300 : 12;
    Samples samples(n);
    double sum{};
    for (unsigned frame = 0; frame <= n; ++frame) {
        const auto begin = Clock::now();
        scene.step(dt);
        sum = 0;
        for (auto id : moving)
            sum += scene.worldMatrix(id, origin)[3].x;
        if (frame)
            samples.record(begin);
        // The origin must be subtracted before the conversion to float.
        check(sum == entities * (49.5 + (frame + 1) * .25), "incorrect camera-relative transform");
    }
    number(row, "last_x_sum_m", sum);
    samples.emit(row, "cpu_frame_ms");
}

void tasks(const Suite &suite) {
    constexpr unsigned batches = 32, items = 512;
    std::uint64_t reference{};
    for (unsigned workers : {1u, 4u}) {
        auto row = suite.start("tasks");
        count(row, "workers", workers);
        count(row, "tasks_per_batch", batches);
        count(row, "positions_per_task", items);
        const unsigned n = suite.full ? 100 : 8;
        Samples samples(n);
        std::array<std::uint64_t, batches> results{};
        std::vector<omg::Task> jobs;
        jobs.reserve(batches);
        omg::TaskSystem pool(workers);
        std::uint64_t checksum{};
        for (unsigned frame = 0; frame <= n; ++frame) {
            const auto begin = Clock::now();
            jobs.clear();
            for (unsigned i = 0; i < batches; ++i) {
                jobs.push_back(pool.submit([i, frame, &results] {
                    std::uint64_t sum{};
                    for (unsigned j = 0; j < items; ++j) {
                        const double d = double(i * items + j) + frame * .25;
                        const auto p = omg::splitPosition({1.e12 + d, -1.e12 - d, d * 3}, 256.);
                        sum += std::uint64_t(p.region.x + p.region.y + p.region.z + 2)
                             + std::uint64_t(4 * (p.offset.x + p.offset.y + p.offset.z));
                    }
                    results[i] = sum;
                }));
            }
            for (const auto &job : jobs)
                job.get();
            if (frame)
                samples.record(begin);
            checksum += std::accumulate(results.begin(), results.end(), std::uint64_t{});
        }
        if (workers == 1)
            reference = checksum;
        check(checksum && checksum == reference, "worker result mismatch");
        count(row, "checksum", checksum);
        samples.emit(row, "batch_ms");
    }
}

void simulation(const Suite &suite, bool endurance) {
    using namespace omg::physics;
    using namespace omg::physics::rigid;
    const unsigned dynamic = endurance ? 16 : 256;
    const unsigned steps = endurance ? (suite.full ? 216000 : 600) : (suite.full ? 600 : 60);
    auto row = suite.start(endurance ? "long_simulation" : "rigid_bodies");
    count(row, "dynamic_bodies", dynamic);
    count(row, "fixed_bodies", 1);
    number(row, "fixed_delta_s", dt);
    number(row, "simulated_s", steps * dt);
    Samples samples(steps);
    omg::CountingResource memory;
    std::uint64_t contacts{};
    {
        World world(dynamic + 1, Budget{8 * dynamic, 8 * dynamic, 24 * dynamic, dynamic}, {}, memory);
        world.configure(Schedule{dt, 1, 8, 4});
        const Gravity gravity(glm::vec3{0, -9.81f, 0});
        const CoverageQuery covered = [](const Sweep &) { return Coverage::ready; };
        Body floor{1, {{Box{{32, .5f, 32}}}}, {{0, -.5, 0}}};
        floor.motion = Motion::fixed;
        const auto ground = world.create(std::move(floor));
        std::vector<BodyHandle> handles;
        handles.reserve(dynamic);
        for (unsigned i = 0; i < dynamic; ++i) {
            const glm::dvec3 p{(i % 16) * 2. - 15., .5 + (i % 4) * .125, (i / 16) * 2. - 15.};
            handles.push_back(world.create({i + 2, {{Ball{.5f}}}, {p}}));
        }
        for (unsigned i = 0; i < steps; ++i) {
            if (i % 60 == 0)
                world.setVelocity(handles[(i / 60) % dynamic], {0, 3, 0});
            const auto begin = Clock::now();
            const auto result = world.step(gravity, covered);
            samples.record(begin);
            check(result.status == Status::advanced, "physics step rejected");
            contacts += result.contacts;
            const auto states = world.snapshot().bodies;
            check(states.size() == dynamic + 1, "lost rigid body");
            for (const auto &state : states) {
                const auto p = state.current.center;
                check(std::isfinite(glm::length(p)) && std::isfinite(glm::length(state.velocity)) &&
                      (state.id == 1 || (p.y > .4 && p.y < 2)), "unstable body or missed floor");
            }
        }
        check(contacts != 0, "no rigid contacts");
        for (auto h : handles) {
            world.destroy(h);
            check(!world.alive(h), "rigid handle retained");
        }
        world.destroy(ground);
        check(world.snapshot().bodies.empty(), "physics snapshot not cleared");
    }
    count(row, "contacts_sum", contacts);
    count(row, "world_pmr_peak_bytes", memory.peakBytes());
    count(row, "world_pmr_live_bytes_after_destroy", memory.liveBytes());
    check(memory.peakBytes() && !memory.liveBytes() && memory.allocations() == memory.deallocations(),
          "physics PMR release mismatch");
    text(row, "release", "passed");
    samples.emit(row, "physics_step_ms");
}
} // namespace

void run(Json report, bool full) {
    text(report, "schema", "strataweave.benchmarks.v1");
    text(report, "mode", full ? "full" : "quick");
    text(report, "sdk", SW_BENCH_SDK);
    text(report, "system", SW_BENCH_SYSTEM);
    text(report, "compiler", SW_BENCH_COMPILER);
    text(report, "config", SW_BENCH_CONFIG);
    count(report, "hardware_concurrency", std::thread::hardware_concurrency());
    for (auto metric : {"gpu_frame_ms", "draw_calls", "peak_vram_bytes", "shader_compile_ms"})
        text(report, metric, "not_verified");
    Suite suite{full, json_object_new_array()};
    json_object_object_add(report, "results", suite.rows);
    for (auto n : {100u, 1000u, 10000u})
        frames(suite, n);
    frames(suite, 10000, {1.e12, -1.e12, 1.e12});
    tasks(suite);
    simulation(suite, false);
    simulation(suite, true);
    count(report, "core_process_peak_kib", omg::peakKiB());
#ifdef SW_BENCH_BASELINE
    text(report, "asset_benchmarks", "not_available_in_baseline");
#else
    assets(suite);
#endif
    count(report, "process_peak_kib", omg::peakKiB());
}
} // namespace bench

int main(int argc, char **argv) {
    bool full = false, modeSet = false;
    std::filesystem::path output;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (!modeSet && (arg == "--quick" || arg == "--full")) {
            full = arg == "--full";
            modeSet = true;
        } else if (arg == "--output" && output.empty() && i + 1 < argc && *argv[i + 1]) {
            output = argv[++i];
        } else {
            std::cerr << "Usage: sw-benchmark [--quick|--full] [--output file.json]\n";
            return 2;
        }
    }
    std::unique_ptr<json_object, decltype(&json_object_put)> root(json_object_new_object(), json_object_put);
    int status = 0;
    try {
        bench::run(root.get(), full);
        bench::text(root.get(), "status", "passed");
    } catch (const std::exception &e) {
        bench::text(root.get(), "status", "failed");
        bench::text(root.get(), "error", e.what());
        status = 1;
    }
    const auto json = json_object_to_json_string_ext(root.get(), JSON_C_TO_STRING_PRETTY);
    if (output.empty()) {
        if (!(std::cout << json << std::endl))
            return 2;
    } else {
        std::ofstream stream(output, std::ios::binary);
        stream << json << '\n';
        stream.close();
        if (!stream) {
            std::cerr << "Cannot write report: " << output << '\n';
            return 2;
        }
    }
    return status;
}
