#include "engine/resources/gltf_data.hpp"
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <set>
#include <glm/gtc/matrix_inverse.hpp>

namespace omg::asset {
namespace {
using namespace glb;
using Storage = std::vector<std::uint8_t>;
namespace fs = std::filesystem;

std::string text(Json obj, const char* key, std::string_view fallback = {}) {
    auto v = member(obj, key);
    return std::string(v ? stringValue(v) : fallback);
}
std::string json(Json obj) { return obj ? json_object_to_json_string_ext(obj, JSON_C_TO_STRING_PLAIN) : ""; }
Metadata metadata(Json obj) { return {text(obj, "name"), json(member(obj, "extras")), json(member(obj, "extensions"))}; }
Json extension(Json obj, const char* key) {
    auto ex = member(obj, "extensions");
    return ex ? member(ex, key) : nullptr;
}
unsigned reference(Json obj, const char* key, std::size_t count) {
    auto v = member(obj, key);
    if (!v) return none;
    auto index = number(v);
    require(index < count, "reference out of range");
    return index;
}
template<class F> void each(Json obj, const char* key, F fn) {
    if (auto array = member(obj, key)) {
        auto size = length(array);
        for (unsigned i = 0; i < size; ++i) fn(item(array, i));
    }
}
template<class Vec> void readVector(Json obj, const char* key, Vec& dst) {
    if (auto a = member(obj, key)) {
        require(length(a) == std::size_t(dst.length()), "wrong vector dimension");
        for (int i = 0; i < dst.length(); ++i) dst[i] = scalar(item(a, i));
    }
}
void readWeights(Json obj, std::vector<float>& dst) {
    if (auto a = member(obj, "weights")) {
        require(!dst.empty() && length(a) == dst.size(), "invalid morph weights");
        for (unsigned i = 0; i < dst.size(); ++i) dst[i] = scalar(item(a, i));
    }
}
glm::mat4 matrix(const animation::Transform& t) {
    auto m = glm::mat4_cast(t.rotation);
    for (int i = 0; i < 3; ++i) m[i] *= t.scale[i];
    m[3] = glm::vec4(t.translation, 1);
    return m;
}
void updateWorld(SceneAsset& scene) {
    for (unsigned i : scene.library.order) {
        auto& n = scene.nodes.at(i);
        auto parent = scene.library.nodes[i].parent;
        n.world = parent < 0 ? n.local : scene.nodes.at(parent).world * n.local;
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
            require(std::isfinite(n.world[c][r]), "node hierarchy overflow");
    }
}
Storage embedded(std::string_view uri) {
    auto comma = uri.find(',');
    require(comma != uri.npos && uri.substr(0, comma).ends_with(";base64"), "expected base64 data URI");
    auto chars = uri.substr(comma + 1);
    require(!chars.empty() && chars.size() % 4 == 0, "invalid base64 length");
    constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    Storage result;
    result.reserve(chars.size() / 4 * 3);
    unsigned bits{}, available{}, padding{};
    for (char c : chars) {
        if (c == '=') { ++padding; continue; }
        auto value = alphabet.find(c);
        require(!padding && value != alphabet.npos, "invalid base64 character");
        bits = (bits << 6) | unsigned(value);
        available += 6;
        if (available >= 8) {
            available -= 8;
            result.push_back(std::uint8_t(bits >> available));
        }
    }
    require(padding <= 2 && !(bits & ((1u << available) - 1)), "invalid base64 padding");
    return result;
}
fs::path relativeFile(const fs::path& base, std::string_view uri) {
    std::u8string path;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        unsigned char c = uri[i];
        if (c == '%') {
            auto digit = [](char d) -> unsigned {
                if (d >= '0' && d <= '9') return d - '0';
                if (d >= 'A' && d <= 'F') return d - 'A' + 10;
                if (d >= 'a' && d <= 'f') return d - 'a' + 10;
                fail("invalid URI escape");
            };
            require(i + 2 < uri.size(), "truncated URI escape");
            c = static_cast<unsigned char>(digit(uri[i+1]) * 16 + digit(uri[i+2]));
            i += 2;
        }
        require(c >= 32 && c != ':' && c != '\\' && c != '?' && c != '#', "invalid file URI");
        path += char8_t(c);
    }
    fs::path name(path);
    require(!name.empty() && !name.has_root_path(), "expected relative file URI");
    auto resolved = fs::canonical(base / name);
    auto rel = resolved.lexically_relative(base);
    require(!rel.empty() && *rel.begin() != ".." && fs::is_regular_file(resolved), "external file outside asset directory");
    return resolved;
}

struct Import : Decoder {
    SceneAsset scene;
    std::vector<Storage> storage;
    std::vector<Bytes> spans;
    std::map<std::pair<unsigned, bool>, std::shared_ptr<TextureImage>> images;
    std::map<unsigned, Storage> imageData;
    std::set<std::string> warnings;

    explicit Import(Json doc, const fs::path& path) : Decoder{Accessors{doc, {}}} {
        scene.source = fs::canonical(path);
        static_cast<Metadata&>(scene) = metadata(doc);
    }
    void report(std::string name, std::string status, std::string detail) {
        if (warnings.insert(name).second) scene.report.push_back({std::move(name), std::move(status), std::move(detail)});
    }
    Storage external(Json value) {
        auto uri = stringValue(value);
        if (uri.starts_with("data:")) {
            auto data = embedded(uri);
            charge(data.size(), 1);
            return data;
        }
        auto path = relativeFile(scene.source.parent_path(), uri);
        auto size = fs::file_size(path);
        require(size && size <= 128u << 20, "invalid external file size");
        charge(size, 1);
        Storage bytes(size);
        std::ifstream f(path, std::ios::binary);
        require(bool(f.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(size))), "short external file");
        if (std::ranges::find(scene.dependencies, path) == scene.dependencies.end()) scene.dependencies.push_back(path);
        return bytes;
    }
    void sources(Bytes chunkBytes) {
        require(stringValue(field(field(root, "asset"), "version")) == "2.0", "expected glTF 2.0");
        auto support = [](std::string_view name) {
            return name == "KHR_lights_punctual" || name == "EXT_mesh_gpu_instancing" ||
                   name == "KHR_materials_unlit" || name == "KHR_materials_emissive_strength" || name == "KHR_texture_transform";
        };
        each(root, "extensionsRequired", [&](Json name) {
            if (!support(stringValue(name))) fail("unsupported required extension: " + std::string(stringValue(name)));
        });
        each(root, "extensionsUsed", [&](Json name) {
            bool decoded = support(stringValue(name));
            report(std::string(stringValue(name)), decoded ? "parsed" : "preserved",
                   decoded ? "scene data; see backend capability matrix" : "optional extension JSON only; using core fallback");
        });
        each(root, "buffers", [&](Json buffer) {
            auto size = number(field(buffer, "byteLength"));
            require(size > 0, "empty buffer");
            if (auto uri = member(buffer, "uri")) {
                auto& data = storage.emplace_back(external(uri));
                require(data.size() >= size, "short external buffer");
                spans.push_back(Bytes(data).first(size));
            } else {
                require(spans.empty() && size <= chunkBytes.size() && chunkBytes.size() - size < 4, "invalid BIN size");
                spans.push_back(chunkBytes.first(size));
                chunkBytes = {};
            }
        });
        require(chunkBytes.empty(), "unreferenced BIN chunk");
        buffers = spans;
    }
    std::shared_ptr<TextureImage> image(unsigned id, bool srgb) {
        auto [it, fresh] = images.try_emplace({id, srgb});
        if (!fresh) return it->second;
        auto obj = item(field(root, "images"), id);
        Bytes bytes;
        if (auto uri = member(obj, "uri")) {
            require(!member(obj, "bufferView"), "ambiguous image source");
            auto [entry, first] = imageData.try_emplace(id);
            if (first) entry->second = external(uri);
            bytes = entry->second;
        } else {
            auto data = view(field(obj, "bufferView"));
            require(!data.stride && member(obj, "mimeType"), "invalid image bufferView");
            bytes = data.bytes;
        }
        bool png = bytes.size() >= 8 && bytes[0] == 137 && bytes[1] == 'P';
        bool jpeg = bytes.size() >= 2 && bytes[0] == 255 && bytes[1] == 216;
        auto mime = text(obj, "mimeType");
        require((mime != "image/png" || png) && (mime != "image/jpeg" || jpeg), "image MIME mismatch");
        auto result = std::make_shared<TextureImage>();
        result->srgb = srgb;
#ifndef SW_WITH_JPEG
        if (jpeg) {
            report("image/jpeg", "not_decoded", "build with SW_WITH_JPEG to decode this texture");
            return {};
        }
#endif
        if (png || jpeg) decodeImage(*this, bytes, *result);
        else {
            require(!bytes.empty() && decodeLinearOrBlocks(*this, bytes, *result), "unsupported image format");
            report(result->floating() ? "linear_hdr" : "KTX2", "decoded", "non-core texture; CPU base level only");
        }
        result->validate();
        return it->second = std::move(result);
    }
    TextureBinding binding(Json obj, bool srgb) {
        TextureBinding result;
        if (!obj) return result;
        result.texture = number(field(obj, "index"));
        auto texture = item(field(root, "textures"), result.texture);
        result.uv = integer(obj, "texCoord");
        if (auto tr = extension(obj, "KHR_texture_transform")) {
            result.uv = integer(tr, "texCoord", result.uv);
            readVector(tr, "offset", result.offset);
            readVector(tr, "scale", result.scale);
            result.rotation = factor(tr, "rotation", 0);
        }
        require(result.uv < 2, "texture requires unsupported UV set");
        if (auto s = member(texture, "sampler")) {
            auto sampler = item(field(root, "samplers"), number(s));
            result.wrapS = integer(sampler, "wrapS", 10497);
            result.wrapT = integer(sampler, "wrapT", 10497);
            for (auto w : {result.wrapS, result.wrapT}) require(w == 10497 || w == 33071 || w == 33648, "invalid wrap mode");
            result.magFilter = integer(sampler, "magFilter");
            result.minFilter = integer(sampler, "minFilter");
            for (auto f : {result.magFilter, result.minFilter}) require(!f || f == 9728 || f == 9729 ||
                (f == result.minFilter && f >= 9984 && f <= 9987), "invalid filter");
            require(result.magFilter < 9984, "invalid magnification filter");
            if (result.minFilter >= 9984) report("sampler.mipmaps", "parsed", "CPU preview samples base level only");
        }
        result.image = image(number(field(texture, "source")), srgb);
        return result;
    }
    void material(Json obj) {
        auto& m = scene.materials.emplace_back();
        static_cast<Metadata&>(m) = metadata(obj);
        if (auto pbr = member(obj, "pbrMetallicRoughness")) {
            readVector(pbr, "baseColorFactor", m.baseColor);
            m.metallic = factor(pbr, "metallicFactor");
            m.roughness = factor(pbr, "roughnessFactor");
            m.albedo = binding(member(pbr, "baseColorTexture"), true);
            m.metallicRoughness = binding(member(pbr, "metallicRoughnessTexture"), false);
        }
        if (auto n = member(obj, "normalTexture")) { m.normal = binding(n, false); m.normalScale = factor(n, "scale"); }
        if (auto o = member(obj, "occlusionTexture")) { m.occlusion = binding(o, false); m.occlusionStrength = factor(o, "strength"); }
        readVector(obj, "emissiveFactor", m.emissive);
        for (float v : {m.metallic, m.roughness, m.occlusionStrength, m.baseColor.r, m.baseColor.g, m.baseColor.b,
                        m.baseColor.a, m.emissive.r, m.emissive.g, m.emissive.b}) require(v >= 0 && v <= 1, "invalid PBR factor");
        m.emission = binding(member(obj, "emissiveTexture"), true);
        m.unlit = extension(obj, "KHR_materials_unlit") != nullptr;
        if (auto ext = extension(obj, "KHR_materials_emissive_strength")) {
            float strength = factor(ext, "emissiveStrength");
            require(strength >= 0, "negative emissive strength");
            m.emissive *= strength;
        }
        m.alphaMode = text(obj, "alphaMode", "OPAQUE");
        m.alphaCutoff = factor(obj, "alphaCutoff", .5f);
        require((m.alphaMode == "OPAQUE" || m.alphaMode == "MASK" || m.alphaMode == "BLEND") && m.alphaCutoff >= 0, "invalid alpha mode or cutoff");
        if (auto b = member(obj, "doubleSided")) {
            require(json_object_is_type(b, json_type_boolean), "expected doubleSided boolean");
            m.doubleSided = json_object_get_boolean(b);
        }
    }
    Primitive primitive(Json);
    void hierarchy();
    void skin(Json);
    void instancing(Json, Node&);
    SceneAsset load(Bytes);
};

Primitive Import::primitive(Json source) {
    require(integer(source, "mode", 4) == 4, "only TRIANGLES supported");
    Primitive p;
    static_cast<Metadata&>(p) = metadata(source);
    p.material = reference(source, "material", scene.materials.size());
    auto attrs = field(source, "attributes");
    auto pos = accessor(field(attrs, "POSITION"));
    auto count = number(field(pos, "count"));
    auto& mesh = p.geometry;
    auto& vertices = mesh.vertices;
    charge(count, sizeof(Vertex));
    vertices.resize(count);
    // Scatter directly into final vertex storage. Only the sparse patch stream is packed.
    auto attribute = [&](Json ref, unsigned components, Encoding encoding, auto put) {
        auto obj = accessor(ref);
        auto type = layout(obj, count, components, encoding);
        if (member(obj, "bufferView")) {
            auto data = stream(obj, count, components, type, false);
            for (unsigned k = 0; k < count; ++k) put(k, data, k);
        } else require(!integer(obj, "byteOffset"), "offset without bufferView");
        if (auto sparse = member(obj, "sparse")) {
            auto n = number(field(sparse, "count"));
            require(n && n <= count, "invalid sparse count");
            overrides(sparse, n, count, components, type, put);
        }
    };
    attribute(field(attrs, "POSITION"), 3, Encoding::floating,
              [&](unsigned i, Stream s, unsigned k) { vertices[i].position = s.vec(k); });
    if (auto ids = member(source, "indices")) {
        auto obj = accessor(ids);
        keys(obj, number(field(obj, "count")), 1, Encoding::index, mesh.indices,
             [](Stream s, unsigned k) { return s.raw(k); });
    } else {
        charge(count, sizeof(unsigned));
        mesh.indices.resize(count);
        std::iota(mesh.indices.begin(), mesh.indices.end(), 0u);
    }
    require(mesh.indices.size() % 3 == 0, "incomplete triangle");
    for (auto id : mesh.indices) require(id < count, "index outside primitive");
    auto normals = member(attrs, "NORMAL");
    if (normals) {
        attribute(normals, 3, Encoding::floating,
                  [&](unsigned i, Stream s, unsigned k) { vertices[i].normal = s.vec(k); });
    } else {
        for (auto& v : vertices) v.normal = {};
        for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
            auto& a = vertices[mesh.indices[i]];
            auto& b = vertices[mesh.indices[i+1]];
            auto& c = vertices[mesh.indices[i+2]];
            auto n = glm::cross(b.position - a.position, c.position - a.position);
            a.normal += n; b.normal += n; c.normal += n;
        }
    }
    auto tangents = member(attrs, "TANGENT");
    if (tangents) {
        for (auto& v : vertices) v.tangent = {};
        attribute(tangents, 4, Encoding::floating, [&](unsigned i, Stream s, unsigned k) {
            vertices[i].tangent = glm::vec4(s.vec(k), s.get(k, 3));
        });
    }
    if (auto uv = member(attrs, "TEXCOORD_0"))
        attribute(uv, 2, Encoding::normalized, [&](unsigned i, Stream s, unsigned k) { vertices[i].uv = {s.get(k,0), s.get(k,1)}; });
    if (auto uv = member(attrs, "TEXCOORD_1")) {
        charge(count, sizeof(glm::vec2));
        p.uv1.resize(count);
        attribute(uv, 2, Encoding::normalized, [&](unsigned i, Stream s, unsigned k) { p.uv1[i] = {s.get(k,0), s.get(k,1)}; });
    }
    if (p.material != none) {
        auto& m = scene.materials[p.material];
        for (auto binding : {&m.albedo, &m.normal, &m.metallicRoughness, &m.occlusion, &m.emission})
            if (binding->texture != none) require(member(attrs, binding->uv ? "TEXCOORD_1" : "TEXCOORD_0"), "missing material UV");
        if (m.normal.image && !tangents) {
            for (auto& v : vertices) v.tangent = {};
            for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
                auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
                auto uv = [&](unsigned j) { return m.normal.uv ? p.uv1[j] : vertices[j].uv; };
                auto u = uv(b) - uv(a), v = uv(c) - uv(a);
                float d = u.x*v.y - u.y*v.x;
                if (std::abs(d) < 1e-12f) continue;
                auto x = vertices[b].position - vertices[a].position, y = vertices[c].position - vertices[a].position;
                auto t = (x * v.y - y * u.y) / d;
                auto bitangent = (y * u.x - x * v.x) / d;
                for (auto j : {a,b,c}) vertices[j].tangent += glm::vec4(t, glm::dot(glm::cross(vertices[j].normal, t), bitangent) < 0 ? -1.f : 1.f);
            }
        }
    }
    for (auto& v : vertices) {
        if (normals) require(std::abs(glm::length(v.normal) - 1.f) < .01f, "invalid normal");
        v.normal = glm::length(v.normal) > 0 ? glm::normalize(v.normal) : glm::vec3(0,1,0);
        if (tangents) require(std::abs(glm::length(glm::vec3(v.tangent)) - 1.f) < .01f, "invalid tangent");
        else {
            auto t = glm::vec3(v.tangent) - v.normal * glm::dot(v.normal, glm::vec3(v.tangent));
            if (glm::length(t) < 1.e-6f) t = glm::cross(v.normal, std::abs(v.normal.x) < .9f ? glm::vec3(1,0,0) : glm::vec3(0,1,0));
            v.tangent = glm::vec4(glm::normalize(t), v.tangent.w < 0 ? -1.f : 1.f);
        }
    }
    if (auto color = member(attrs, "COLOR_0")) {
        unsigned dim = stringValue(field(accessor(color), "type")) == "VEC4" ? 4 : 3;
        if (dim == 4) { charge(count, sizeof(float)); p.alpha.resize(count); }
        for (auto& v : vertices) v.albedo = {};
        attribute(color, dim, Encoding::normalized, [&](unsigned i, Stream s, unsigned k) {
            for (unsigned j = 0; j < dim; ++j) require(s.get(k,j) >= 0 && s.get(k,j) <= 1, "invalid vertex color");
            vertices[i].albedo = s.vec(k);
            if (dim == 4) p.alpha[i] = s.get(k,3);
        });
    }
    for (unsigned group = 0; group < 8; ++group) {
        auto joints = member(attrs, ("JOINTS_" + std::to_string(group)).c_str());
        auto weights = member(attrs, ("WEIGHTS_" + std::to_string(group)).c_str());
        if (!joints && !weights) break;
        require(joints && weights, "unpaired joint weights");
        auto& set = p.influences.emplace_back();
        keys(accessor(joints), count, 4, Encoding::joint, set.joints, [](Stream s, unsigned k) {
            return glm::uvec4(s.raw(k,0), s.raw(k,1), s.raw(k,2), s.raw(k,3));
        }, false);
        keys(accessor(weights), count, 4, Encoding::normalized, set.weights, [](Stream s, unsigned k) {
            return glm::vec4(s.vec(k), s.get(k,3));
        }, false);
    }
    json_object_iter entry{};
    json_object_object_foreachC(attrs, entry) {
        std::string_view key(entry.key);
        if (key.starts_with("JOINTS_") || key.starts_with("WEIGHTS_")) {
            auto suffix = key.substr(key.find('_')+1);
            require(suffix.size() == 1 && suffix[0] >= '0' && unsigned(suffix[0]-'0') < p.influences.size(), "non-contiguous or excessive joint sets");
        } else if (key != "POSITION" && key != "NORMAL" && key != "TANGENT" && key != "TEXCOORD_0" && key != "TEXCOORD_1" && key != "COLOR_0")
            report(std::string(key), "not_decoded", "unsupported vertex attribute");
    }
    if (!p.influences.empty()) for (unsigned i = 0; i < count; ++i) {
        float sum{};
        for (auto& set : p.influences) {
            auto w = set.weights[i];
            require(glm::all(glm::greaterThanEqual(w, glm::vec4(0))), "negative joint weight");
            sum += glm::dot(w, glm::vec4(1));
        }
        require(std::abs(sum - 1.f) <= .01f, "non-unit joint weights");
        for (auto& set : p.influences) set.weights[i] /= sum;
    }
    each(source, "targets", [&](Json obj) {
        require(p.targets.size() < 256, "too many morph targets");
        auto& target = p.targets.emplace_back();
        auto read = [&](const char* name, std::vector<glm::vec3>& dst) {
            if (auto ref = member(obj, name)) {
                require(member(attrs, name), "missing morph base");
                keys(accessor(ref), count, 3, Encoding::floating, dst, [](Stream s, unsigned k) { return s.vec(k); }, false);
            }
        };
        read("POSITION", target.positions); read("NORMAL", target.normals); read("TANGENT", target.tangents);
        require(!target.positions.empty() || !target.normals.empty() || !target.tangents.empty(), "unsupported morph target");
    });
    mesh.finalize();
    return p;
}

void Import::instancing(Json ext, Node& node) {
    require(node.mesh != none && node.skin == none, "GPU instances need a static mesh");
    auto attrs = field(ext, "attributes");
    auto t = member(attrs, "TRANSLATION"), r = member(attrs, "ROTATION"), s = member(attrs, "SCALE");
    require(t || r || s, "no instance transforms");
    auto count = number(field(accessor(t ? t : r ? r : s), "count"));
    charge(count, sizeof(glm::mat4));
    std::vector<glm::vec3> translations, scales;
    std::vector<glm::vec4> rotations;
    auto vec = [](Stream data, unsigned k) { return data.vec(k); };
    if (t) keys(accessor(t), count, 3, Encoding::floating, translations, vec, false);
    if (s) keys(accessor(s), count, 3, Encoding::floating, scales, vec, false);
    if (r) keys(accessor(r), count, 4, Encoding::rotation, rotations, [](Stream data, unsigned k) {
        return glm::vec4(data.vec(k), data.get(k,3));
    }, false);
    node.instances.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
        animation::Transform tr;
        if (t) tr.translation = translations[i];
        if (s) tr.scale = scales[i];
        if (r) {
            auto q = rotations[i];
            require(std::abs(glm::length(q)-1.f) < .01f, "invalid instance rotation");
            tr.rotation = glm::normalize(glm::quat(q.w,q.x,q.y,q.z));
        }
        node.instances.push_back(matrix(tr));
    }
}

void Import::hierarchy() {
    auto& lib = scene.library;
    auto nodes = member(root, "nodes");
    auto count = nodes ? length(nodes) : 0;
    require(count <= 65536, "too many nodes");
    scene.nodes.resize(count);
    lib.nodes.resize(count);
    auto skins = member(root, "skins");
    for (unsigned i = 0; i < count; ++i) {
        auto obj = item(nodes, i);
        auto& n = scene.nodes[i];
        auto& pose = lib.nodes[i];
        static_cast<Metadata&>(n) = metadata(obj);
        pose.name = n.name;
        pose.rest = restPose(obj);
        n.local = matrix(pose.rest);
        if (auto m = member(obj, "matrix"))
            for (unsigned j = 0; j < 16; ++j) n.local[j/4][j%4] = scalar(item(m,j));
        n.mesh = reference(obj, "mesh", scene.meshes.size());
        n.skin = reference(obj, "skin", skins ? length(skins) : 0);
        n.camera = reference(obj, "camera", scene.cameras.size());
        if (auto l = extension(obj, "KHR_lights_punctual")) {
            n.light = number(field(l, "light"));
            require(n.light < scene.lights.size(), "invalid light index");
        }
        if (auto ext = extension(obj, "EXT_mesh_gpu_instancing")) instancing(ext, n);
        if (n.mesh != none) {
            auto& weights = scene.meshes[n.mesh].weights;
            charge(weights.size(), sizeof(float)*2);
            n.weights = weights;
            readWeights(obj, n.weights);
            pose.weights = n.weights;
        } else require(n.skin == none && !member(obj, "weights"), "skin or morph without mesh");
        each(obj, "children", [&](Json child) {
            auto index = number(child);
            require(index < count && lib.nodes[index].parent == -1, "invalid or repeated child");
            lib.nodes[index].parent = int(i);
            n.children.push_back(index);
        });
    }
    for (unsigned i = 0; i < count; ++i) if (lib.nodes[i].parent < 0) lib.order.push_back(i);
    auto rootCount = lib.order.size();
    for (unsigned i = 0; i < lib.order.size(); ++i) {
        auto& children = scene.nodes[lib.order[i]].children;
        lib.order.insert(lib.order.end(), children.begin(), children.end());
    }
    require(lib.order.size() == count, "node cycle");
    updateWorld(scene);
    each(root, "scenes", [&](Json obj) {
        auto& record = scene.scenes.emplace_back();
        static_cast<Metadata&>(record) = metadata(obj);
        std::set<unsigned> seen;
        each(obj, "nodes", [&](Json ref) {
            auto i = number(ref);
            require(i < count && lib.nodes[i].parent < 0 && seen.insert(i).second, "invalid scene root");
            record.roots.push_back(i);
        });
    });
    if (scene.scenes.empty()) {
        require(!member(root, "scene"), "default scene without scenes");
        scene.scenes.emplace_back().roots.assign(lib.order.begin(), lib.order.begin()+rootCount);
    }
    scene.defaultScene = integer(root, "scene");
    require(scene.defaultScene < scene.scenes.size(), "invalid default scene");
}

void Import::skin(Json obj) {
    auto& s = scene.skins.emplace_back();
    static_cast<Metadata&>(s) = metadata(obj);
    s.skeleton = reference(obj, "skeleton", scene.nodes.size());
    auto array = field(obj, "joints");
    require(length(array) && length(array) <= scene.nodes.size(), "invalid joint count");
    std::set<unsigned> seen;
    each(obj, "joints", [&](Json val) {
        auto id = number(val);
        require(id < scene.nodes.size() && seen.insert(id).second, "invalid joint");
        if (s.skeleton != none) {
            int ancestor = int(id);
            while (ancestor >= 0 && unsigned(ancestor) != s.skeleton) ancestor = scene.library.nodes[ancestor].parent;
            require(ancestor >= 0, "joint outside skeleton");
        }
        s.joints.push_back(id);
    });
    if (auto ref = member(obj, "inverseBindMatrices")) {
        auto acc = accessor(ref);
        unsigned count = number(field(acc, "count"));
        require(count >= s.joints.size(), "missing inverse binds");
        keys(acc, count, 16, Encoding::floating, s.inverseBindMatrices, [](Stream data, unsigned k) {
            glm::mat4 m;
            for (unsigned i = 0; i < 16; ++i) m[i/4][i%4] = data.get(k,i);
            return m;
        });
        s.inverseBindMatrices.resize(s.joints.size());
        for (auto& m : s.inverseBindMatrices) {
            auto d = glm::determinant(glm::mat3(m));
            require(m[0].w == 0 && m[1].w == 0 && m[2].w == 0 && m[3].w == 1 && std::isfinite(d) && d != 0, "invalid inverse bind");
        }
    } else s.inverseBindMatrices.assign(s.joints.size(), glm::mat4(1));
}

SceneAsset Import::load(Bytes bytes) {
    sources(bytes);
    each(root, "materials", [&](Json obj) { material(obj); });
    each(root, "meshes", [&](Json obj) {
        auto& mesh = scene.meshes.emplace_back();
        static_cast<Metadata&>(mesh) = metadata(obj);
        each(obj, "primitives", [&](Json src) {
            auto p = primitive(src);
            if (mesh.primitives.empty()) mesh.weights.resize(p.targets.size());
            require(p.targets.size() == mesh.weights.size(), "inconsistent morph counts");
            mesh.primitives.push_back(std::move(p));
        });
        require(!mesh.primitives.empty(), "mesh has no primitives");
        readWeights(obj, mesh.weights);
    });
    each(root, "cameras", [&](Json obj) {
        auto& c = scene.cameras.emplace_back();
        static_cast<Metadata&>(c) = metadata(obj);
        auto type = stringValue(field(obj,"type"));
        c.orthographic = type == "orthographic";
        require(c.orthographic || type == "perspective", "unknown camera");
        auto data = field(obj, c.orthographic ? "orthographic" : "perspective");
        c.nearPlane = scalar(field(data,"znear"));
        c.farPlane = factor(data,"zfar", 0);
        require(!member(data, "zfar") || c.farPlane > c.nearPlane, "invalid camera depth");
        if (c.orthographic) {
            c.xmag = scalar(field(data,"xmag")); c.ymag = scalar(field(data,"ymag"));
            require(c.nearPlane >= 0 && c.farPlane > 0 && c.xmag > 0 && c.ymag > 0, "invalid orthographic camera");
        } else {
            c.yfov = scalar(field(data,"yfov")); c.aspect = factor(data,"aspectRatio",0);
            require(c.nearPlane > 0 && c.yfov > 0 && c.yfov < 3.141593f && c.aspect >= 0, "invalid perspective camera");
        }
    });
    if (auto lights = extension(root, "KHR_lights_punctual")) each(lights, "lights", [&](Json obj) {
        auto& l = scene.lights.emplace_back();
        static_cast<Metadata&>(l) = metadata(obj);
        l.type = text(obj, "type");
        require(l.type == "point" || l.type == "spot" || l.type == "directional", "unknown light");
        readVector(obj, "color", l.color);
        l.intensity = factor(obj, "intensity"); l.range = factor(obj, "range", 0);
        require(l.intensity >= 0 && (!member(obj,"range") || l.range > 0) && glm::all(glm::greaterThanEqual(l.color, glm::vec3(0))), "invalid light");
        if (auto spot = member(obj,"spot")) {
            l.innerCone = factor(spot,"innerConeAngle",0); l.outerCone = factor(spot,"outerConeAngle",l.outerCone);
            require(l.innerCone >= 0 && l.outerCone > l.innerCone && l.outerCone <= 1.570797f, "invalid spot cone");
        }
    });
    hierarchy();
    each(root, "skins", [&](Json obj) { skin(obj); });
    std::set<std::pair<unsigned,unsigned>> checked;
    for (const auto& n : scene.nodes) if (n.skin != none && checked.emplace(n.mesh,n.skin).second) {
        auto count = scene.skins[n.skin].joints.size();
        for (auto& p : scene.meshes[n.mesh].primitives) {
            require(!p.influences.empty(), "skinned primitive without influences");
            for (auto& set : p.influences) for (auto j : set.joints)
                require(glm::all(glm::lessThan(j, glm::uvec4(unsigned(count)))), "joint outside skin");
        }
    }
    if (member(root, "animations")) animations(scene.library);
    return std::move(scene);
}
} // namespace

SceneAsset loadGltfScene(const std::filesystem::path& path) try {
    auto file = glb::readFile(path, 12);
    Bytes data(file), binary;
    if (little<std::uint32_t>(data.data()) == 0x46546c67) {
        require(little<std::uint32_t>(data.data()+4) == 2 && little<std::uint32_t>(data.data()+8) == data.size(), "invalid GLB header");
        data = data.subspan(12);
        auto doc = chunk(data, 0x4e4f534a);
        if (!data.empty()) binary = chunk(data, 0x004e4942);
        require(data.empty(), "unexpected GLB chunks");
        data = doc;
    }
    auto root = parseJson(data);
    return Import(root.get(), path).load(binary);
} catch (const std::runtime_error& e) {
    throw std::runtime_error(resourceName(path) + ": " + e.what());
}

MeshAsset loadStaticMesh(const std::filesystem::path& path, unsigned mesh) {
    auto scene = loadGltfScene(path);
    auto& m = scene.meshes.at(mesh);
    for (auto& p : m.primitives) require(p.influences.empty(), "expected static geometry");
    return std::move(m);
}
MeshAsset loadSkinnedMesh(const std::filesystem::path& path, unsigned mesh) {
    auto scene = loadGltfScene(path);
    auto& m = scene.meshes.at(mesh);
    for (auto& p : m.primitives) require(!p.influences.empty(), "missing skin weights");
    return std::move(m);
}
MaterialAsset loadMaterial(const std::filesystem::path& path, unsigned material) {
    auto scene = loadGltfScene(path);
    return std::move(scene.materials.at(material));
}
animation::Library loadAnimationLibrary(const std::filesystem::path& path, unsigned skin) {
    auto scene = loadGltfScene(path);
    require(!scene.library.clips.empty(), "no animations");
    if (!scene.skins.empty() || skin) {
        auto& s = scene.skins.at(skin);
        scene.library.joints = std::move(s.joints);
        scene.library.inverseBindMatrices = std::move(s.inverseBindMatrices);
    }
    return std::move(scene.library);
}
void evaluateScene(SceneAsset& scene, unsigned clip, float seconds) {
    auto& lib = scene.library;
    require(scene.nodes.size() == lib.nodes.size(), "incompatible pose");
    std::vector<animation::Transform> pose;
    pose.reserve(lib.nodes.size());
    std::vector<std::vector<float>> weights;
    weights.reserve(lib.nodes.size());
    for (auto& n : lib.nodes) {
        pose.push_back(n.rest);
        weights.push_back(n.weights);
    }
    animation::sample(lib.clips.at(clip), seconds, pose, weights);
    for (unsigned i = 0; i < pose.size(); ++i) {
        scene.nodes[i].local = matrix(pose[i]);
        scene.nodes[i].weights = std::move(weights[i]);
    }
    updateWorld(scene);
}

Vertex worldVertex(const SceneAsset& scene, const Instance& instance, const Primitive& p, unsigned i) {
    auto v = p.geometry.vertices.at(i);
    auto& weights = scene.nodes.at(instance.node).weights;
    for (unsigned k = 0; k < p.targets.size(); ++k) {
        float w = weights.at(k);
        if (!w) continue;
        auto& target = p.targets[k];
        if (!target.positions.empty()) v.position += target.positions[i] * w;
        if (!target.normals.empty()) v.normal += target.normals[i] * w;
        if (!target.tangents.empty()) v.tangent += glm::vec4(target.tangents[i] * w, 0);
    }
    auto world = instance.world;
    if (instance.skin != none) {
        auto& skin = scene.skins.at(instance.skin);
        glm::mat4 blended(0);
        for (auto& set : p.influences) for (unsigned j = 0; j < 4; ++j) {
            auto w = set.weights[i][j];
            if (w == 0) continue;
            auto id = set.joints[i][j];
            blended += scene.nodes.at(skin.joints.at(id)).world * skin.inverseBindMatrices.at(id) * w;
        }
        world = instance.root * blended;
    }
    v.position = glm::vec3(world * glm::vec4(v.position, 1));
    auto basis = glm::mat3(world);
    float d = glm::determinant(basis);
    require(std::isfinite(d) && d != 0, "singular vertex transform");
    v.normal = glm::normalize(glm::inverseTranspose(basis) * v.normal);
    auto t = basis * glm::vec3(v.tangent);
    v.tangent = glm::vec4(glm::normalize(t - v.normal * glm::dot(t, v.normal)), d < 0 ? -v.tangent.w : v.tangent.w);
    require(std::isfinite(glm::length(v.position)) && std::isfinite(glm::length(v.normal)) &&
            std::isfinite(glm::length(v.tangent)), "invalid deformed vertex");
    return v;
}

std::vector<Instance> instantiateScene(const SceneAsset& scene, unsigned index, glm::mat4 root) {
    const auto& s = scene.scenes.at(index == none ? scene.defaultScene : index);
    std::vector<unsigned> pending(s.roots.rbegin(), s.roots.rend());
    std::vector<Instance> result;
    std::size_t visited{};
    while (!pending.empty()) {
        unsigned i = pending.back();
        pending.pop_back();
        require(++visited <= scene.nodes.size(), "cycle or repeated node");
        auto& node = scene.nodes.at(i);
        pending.insert(pending.end(), node.children.rbegin(), node.children.rend());
        if (node.mesh == none) continue;
        auto append = [&](glm::mat4 world) {
            require(result.size() < 1'000'000, "too many expanded mesh instances");
            Instance instance{i, node.mesh, node.skin, world, {}, glm::determinant(glm::mat3(world)) < 0, root};
            bool first = true;
            auto expand = [&](glm::vec3 point) {
                if (first) { instance.bounds = {point,point}; first = false; }
                else {
                    instance.bounds.minimum = glm::min(instance.bounds.minimum,point);
                    instance.bounds.maximum = glm::max(instance.bounds.maximum,point);
                }
            };
            for (auto& p : scene.meshes.at(node.mesh).primitives) {
                if (node.skin != none || !p.targets.empty()) {
                    for (unsigned k = 0; k < p.geometry.vertices.size(); ++k)
                        expand(worldVertex(scene,instance,p,k).position);
                } else {
                    auto& b = p.geometry.bounds;
                    auto center = glm::vec3(world * glm::vec4((b.minimum+b.maximum)*.5f, 1));
                    auto half = (b.maximum-b.minimum)*.5f;
                    auto extent = glm::abs(glm::vec3(world[0]))*half.x + glm::abs(glm::vec3(world[1]))*half.y +
                                  glm::abs(glm::vec3(world[2]))*half.z;
                    expand(center - extent); expand(center + extent);
                }
            }
            require(!first, "empty mesh instance");
            result.push_back(instance);
        };
        auto base = root * node.world;
        if (node.instances.empty()) append(base);
        else for (auto& local : node.instances) append(base * local);
    }
    return result;
}

glm::vec4 TextureBinding::sample(glm::vec2 coordinates) const {
    if (!image) throw std::logic_error("texture not decoded");
    auto uvScaled = coordinates * scale;
    float c = std::cos(rotation), s = std::sin(rotation);
    auto point = offset + glm::vec2(c*uvScaled.x - s*uvScaled.y, s*uvScaled.x + c*uvScaled.y);
    auto axis = [](float x, unsigned wrap, unsigned size) {
        require(std::isfinite(x), "invalid texture coordinates");
        return (wrap == 33071 ? std::clamp(x, 0.f, 1.f) : std::fmod(x, 2.f)) * float(size) - .5f;
    };
    auto addr = [](int i, unsigned wrap, int size) {
        if (wrap == 33071) return std::clamp(i, 0, size-1);
        int period = wrap == 33648 ? size*2 : size;
        i %= period;
        if (i < 0) i += period;
        return i < size ? i : period-1-i;
    };
    auto texel = [&](int x, int y) {
        auto i = (addr(y,wrapT,image->height) * image->width + addr(x,wrapS,image->width))*4;
        glm::vec4 color;
        for (unsigned k = 0; k < 4; ++k) {
            if (image->floating()) color[k] = image->rgba32f[i+k];
            else {
                auto f = float(image->rgba[i+k])/255.f;
                if (image->srgb && k != 3) f = f <= .04045f ? f/12.92f : std::pow((f+.055f)/1.055f,2.4f);
                color[k] = f;
            }
        }
        return color;
    };
    float x = axis(point.x, wrapS, image->width), y = axis(point.y, wrapT, image->height);
    if (magFilter == 9728) return texel(int(std::floor(x+.5f)),int(std::floor(y+.5f)));
    int a = int(std::floor(x)), b = int(std::floor(y));
    return glm::mix(glm::mix(texel(a,b), texel(a+1,b), x-a), glm::mix(texel(a,b+1), texel(a+1,b+1), x-a), y-b);
}
} // namespace omg::asset
