#pragma once
#include "engine/resources/glb_reader.hpp"
#include "engine/resources/gltf_scene.hpp"

namespace omg::glb {
struct Decoder : Accessors {
    template<class Write>
    void overrides(Json sparse, unsigned n, unsigned count, unsigned components, unsigned type, Write write) const {
        auto indices = field(sparse, "indices");
        auto indexType = number(field(indices, "componentType"));
        require(indexType == u8 || indexType == u16 || indexType == u32, "invalid sparse index type");
        auto ids = stream(indices, n, 1, indexType, true);
        auto values = stream(field(sparse, "values"), n, components, type, true);
        unsigned previous{};
        for (unsigned i = 0; i < n; ++i) {
            auto id = ids.raw(i);
            require(id < count && (!i || id > previous), "invalid sparse index order or range");
            previous = id;
            write(id, values, i);
        }
    }
    // Decoded accessors expand once, including glTF zero bases and sparse overrides.
    template<class T, class Decode>
    unsigned keys(Json obj, unsigned count, unsigned components, Encoding encoding,
                  std::vector<T>& out, Decode decode, bool packed = true) {
        auto type = layout(obj, count, components, encoding);
        charge(count, sizeof(T));
        if (member(obj, "bufferView")) {
            auto source = stream(obj, count, components, type, packed);
            out.reserve(count);
            for (unsigned i = 0; i < count; ++i) out.push_back(decode(source, i));
        } else {
            require(!integer(obj, "byteOffset"), "accessor offset without bufferView");
            out.assign(count, T(0));
        }
        if (auto sparse = member(obj, "sparse")) {
            auto n = number(field(sparse, "count"));
            require(n && n <= count, "invalid sparse key count");
            overrides(sparse, n, count, components, type, [&](unsigned id, Stream values, unsigned i) {
                out[id] = decode(values, i);
            });
        }
        return type;
    }
    void animations(animation::Library&);
};
animation::Transform restPose(Json);
void decodeImage(Accessors&, Bytes, TextureImage&);
bool decodeLinearOrBlocks(Accessors&, Bytes, TextureImage&);
} // namespace omg::glb
