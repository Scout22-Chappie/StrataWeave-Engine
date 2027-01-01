#include <engine/resources/glb_reader.hpp>
#include <engine/resources/gltf_character.hpp>

int main() {
    constexpr std::uint8_t gltf[] = R"({"meshes":[{},{}]})";
    auto doc = omg::glb::parseJson({gltf, sizeof(gltf) - 1});
    return omg::glb::length(omg::glb::field(doc.get(), "meshes")) == 2 ? 0 : 1;
}
