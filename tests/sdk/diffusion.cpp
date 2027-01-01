#include <engine/diffusion/dit.hpp>
#include <cstring>
#include <stdexcept>

int main() {
    // Single slot, scalar feature, one block. Only the output bias is nonzero.
    constexpr std::array<unsigned, 20> counts{1, 1, 1, 17, 1, 1, 4, 4, 3, 3, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1};
    std::vector<std::byte> data(56 + 24 * counts.size());
    const auto put = [&](unsigned offset, unsigned value) {
        for (unsigned i = 0; i < 4; ++i) data[offset + i] = std::byte((value >> (8 * i)) & 255);
    };
    std::memcpy(data.data(), "OMGMIC03", 8);
    put(8, 3);
    put(12, 0x01020304);
    for (unsigned offset : {16u, 20u, 24u, 28u, 48u, 52u}) put(offset, 1);
    put(36, counts.size());
    for (unsigned id = 0; id < counts.size(); ++id) {
        const unsigned entry = 56 + id * 24;
        put(entry, id);
        put(entry + 4, 1);
        put(entry + 8, counts[id]);
        put(entry + 16, static_cast<unsigned>(data.size()));
        data.resize(data.size() + 4 * counts[id]);
    }
    const auto size = static_cast<unsigned>(data.size());
    put(40, size);
    put(size - 4, 0x3e800000); // 0.25f
    const auto model = omg::dit::Model::from_bytes(data);
    omg::dit::Arena arena(model);
    const float condition[]{1}, state[]{2};
    float output[1]{};
    model.forward(arena, condition, .5, state, output);
    if (output[0] != .25f) return 1;

    put(size - 4, 0x7f800000); // infinity must be rejected before inference
    try {
        (void)omg::dit::Model::from_bytes(data);
        return 2;
    } catch (const std::invalid_argument &) {
        return 0;
    }
}
