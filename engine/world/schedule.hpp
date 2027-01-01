#pragma once
#include <array>
#include <cstdint>

namespace omg::world {
enum class Fidelity { Local, Street, District, Region, Distant };
// A single owner holds the authoritative state. Different detail levels
// change the batching cadence, never copy a simulation into another owner.
struct Schedule {
  Fidelity tier{Fidelity::Local};
  std::uint64_t through{};
  template <class Run>
  void update(std::uint64_t now, Fidelity next, Run run, bool flush = false) {
    constexpr std::array<unsigned, 5> batch{1, 2, 5, 15, 60};
    auto stride = batch[unsigned(next)];
    if (flush || next != tier || now - through >= stride) {
      while (through < now) {
        run(++through);
      }
    }
    tier = next;
  }
};
} // namespace omg::world
