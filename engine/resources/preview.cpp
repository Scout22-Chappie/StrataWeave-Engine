#include "engine/resources/preview.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <png.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace omg::asset {
namespace {
using glm::vec2;
using glm::vec3;
using glm::vec4;
using RGB = std::array<std::uint8_t, 3>;
constexpr float pi = std::numbers::pi_v<float>;

enum class Pass { frame, depth, normal, id };
Pass parsePass(std::string_view pass) {
    if (pass == "frame") return Pass::frame;
    if (pass == "depth") return Pass::depth;
    if (pass == "normal") return Pass::normal;
    if (pass == "object_id") return Pass::id;
    throw std::invalid_argument("unknown preview pass");
}

void writePng(const std::filesystem::path &path, unsigned width, unsigned height, unsigned format,
              const void *pixels) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = width;
    image.height = height;
    image.format = format;
#ifdef _WIN32
    std::FILE *file{};
    if (_wfopen_s(&file, path.c_str(), L"wb")) throw std::runtime_error("cannot open preview PNG");
#else
    auto *file = std::fopen(path.c_str(), "wb");
    if (!file) throw std::runtime_error("cannot open preview PNG");
#endif
    const bool ok = png_image_write_to_stdio(&image, file, 0, pixels, 0, nullptr) != 0;
    const int closeError = std::fclose(file);
    png_image_free(&image);
    if (!ok) throw std::runtime_error(std::string("preview PNG encoding failed: ") + image.message);
    if (closeError) throw std::runtime_error("cannot flush preview PNG");
}

vec3 unit(vec3 v, vec3 fallback) {
    const float square = glm::dot(v, v);
    return square > 0 ? v / std::sqrt(square) : fallback;
}

struct View {
    vec3 eye{}, right{}, up{}, forward{};
    vec2 halfSize{}, viewport{};
    float nearPlane{}, farPlane{};
    bool ortho{};

    void axes(vec3 direction, vec3 vertical) {
        forward = unit(direction, vec3(0));
        right = unit(glm::cross(forward, vertical), vec3(0));
        if (right == vec3(0)) throw std::invalid_argument("degenerate camera transform");
        up = glm::cross(right, forward);
    }

    void camera(const Camera &c, const glm::mat4 &world, float aspect) {
        eye = vec3(world[3]);
        axes(-vec3(world[2]), vec3(world[1]));
        ortho = c.orthographic;
        nearPlane = c.nearPlane;
        farPlane = c.farPlane;
        if (ortho) {
            if (!(nearPlane >= 0 && farPlane > nearPlane && c.xmag > 0 && c.ymag > 0))
                throw std::invalid_argument("invalid orthographic camera");
            halfSize = vec2(c.xmag, c.ymag);
        } else {
            if (!(nearPlane > 0 && (farPlane == 0 || farPlane > nearPlane) && c.yfov > 0 && c.yfov < pi && c.aspect >= 0))
                throw std::invalid_argument("invalid perspective camera");
            halfSize = std::tan(c.yfov * .5f) * vec2(c.aspect > 0 ? c.aspect : aspect, 1);
        }
        // Preserve the authored aspect by centering a smaller viewport.
        const float ratio = halfSize.x / halfSize.y / aspect;
        if (ratio < 1) viewport.x *= ratio;
        else viewport.y /= ratio;
    }

    void fit(std::span<const Instance> instances, float aspect) {
        Bounds bounds = instances.front().bounds;
        for (const auto &instance : instances.subspan(1)) {
            bounds.minimum = glm::min(bounds.minimum, instance.bounds.minimum);
            bounds.maximum = glm::max(bounds.maximum, instance.bounds.maximum);
        }
        axes(vec3(-.45f, -.35f, -1), vec3(0, 1, 0));
        ortho = true;
        const vec3 extent = (bounds.maximum - bounds.minimum) * .5f;
        const float radius = std::max(glm::length(extent), 1.e-6f);
        const float size = std::max({glm::dot(glm::abs(right), extent) / aspect,
                                     glm::dot(glm::abs(up), extent), radius * .01f});
        halfSize = vec2(aspect, 1) * (size * 1.08f);
        eye = bounds.minimum + extent - forward * (2 * radius);
        nearPlane = radius * .9f;
        farPlane = radius * 3.1f;
    }

    // Reject an entire world-space box before deforming/projecting its vertices.
    // For perspective, use its farthest depth to conservatively bound both axes.
    bool outside(const Bounds &bounds) const {
        const vec3 extent = (bounds.maximum - bounds.minimum) * .5f;
        const vec3 center = bounds.minimum + extent - eye;
        const float z = glm::dot(center, forward), dz = glm::dot(extent, glm::abs(forward));
        if (z + dz < nearPlane || (farPlane && z - dz > farPlane)) return true;
        const vec2 limit = halfSize * (ortho ? 1.f : z + dz);
        return std::abs(glm::dot(center, right)) > limit.x + glm::dot(extent, glm::abs(right)) ||
               std::abs(glm::dot(center, up)) > limit.y + glm::dot(extent, glm::abs(up));
    }

    // Positive axial depth; perspective division is deferred until after clipping.
    vec3 project(vec3 point) const {
        const vec3 v = point - eye;
        return {glm::dot(v, right) / halfSize.x, glm::dot(v, up) / halfSize.y, glm::dot(v, forward)};
    }
};

struct Lamp {
    enum Type { directional, point, spot } type;
    vec3 position, axis, power;
    float range{}, cosInner{}, cosOuter{};
};

struct Environment {
    View view;
    std::vector<Lamp> lamps;

    Environment(const SceneAsset &asset, unsigned scene, std::span<const Instance> instances,
                vec2 size, bool lighting) {
        view.viewport = size;
        const float aspect = size.x / size.y;
        const auto &roots = asset.scenes.at(scene == none ? asset.defaultScene : scene).roots;
        std::vector<unsigned> stack(roots.rbegin(), roots.rend());
        std::vector<bool> visited(asset.nodes.size());
        bool cameraFound = false;
        while (!stack.empty()) {
            const unsigned i = stack.back();
            stack.pop_back();
            const auto &node = asset.nodes.at(i);
            if (visited[i]) throw std::invalid_argument("repeated preview scene node");
            visited[i] = true;
            if (!cameraFound && node.camera != none) {
                view.camera(asset.cameras.at(node.camera), node.world, aspect);
                cameraFound = true;
                if (!lighting) break;
            }
            if (lighting && node.light != none) {
                const auto &l = asset.lights.at(node.light);
                Lamp::Type type;
                if (l.type == "directional") type = Lamp::directional;
                else if (l.type == "point") type = Lamp::point;
                else if (l.type == "spot") type = Lamp::spot;
                else throw std::invalid_argument("unknown preview light type");
                lamps.push_back({type, vec3(node.world[3]), unit(-vec3(node.world[2]), vec3(0, 0, -1)),
                                 l.color * l.intensity, l.range, std::cos(l.innerCone), std::cos(l.outerCone)});
            }
            stack.insert(stack.end(), node.children.rbegin(), node.children.rend());
        }
        if (!cameraFound && !instances.empty()) view.fit(instances, aspect);
        if (lighting && lamps.empty())
            lamps.push_back({Lamp::directional, vec3(0), glm::normalize(vec3(.4f, -.8f, -.7f)), vec3(3)});
    }
};

// Vertex attributes stay on the original triangle. Clipping interpolates only
// the projected position and its barycentric coordinates in that triangle.
struct Input {
    Vertex v;
    vec3 projected;
    vec2 uv1;
    float alpha;
};

struct Surface {
    const Input &a, &b, &c;
    const MaterialAsset &m;
    vec3 w;
    bool back;

    vec4 texel(const TextureBinding &binding) const {
        if (!binding.image) return vec4(1);
        const vec2 uv = binding.uv == 0 ? a.v.uv * w.x + b.v.uv * w.y + c.v.uv * w.z
                                        : a.uv1 * w.x + b.uv1 * w.y + c.uv1 * w.z;
        return binding.sample(uv);
    }

    vec3 normal() const {
        vec3 n = unit(a.v.normal * w.x + b.v.normal * w.y + c.v.normal * w.z, a.v.normal);
        if (m.normal.image) {
            const vec4 tangent = a.v.tangent * w.x + b.v.tangent * w.y + c.v.tangent * w.z;
            const vec3 t = unit(vec3(tangent) - n * glm::dot(n, vec3(tangent)), vec3(0));
            const vec3 bitangent = glm::cross(n, t) * (tangent.w < 0 ? -1.f : 1.f);
            const vec3 map = vec3(texel(m.normal)) * 2.f - 1.f;
            n = unit((t * map.x + bitangent * map.y) * m.normalScale + n * map.z, n);
        }
        return back ? -n : n;
    }

    vec3 shade(const Environment &env, vec3 albedo) const {
        albedo *= a.v.albedo * w.x + b.v.albedo * w.y + c.v.albedo * w.z;
        if (m.unlit) return albedo;
        const vec3 position = a.v.position * w.x + b.v.position * w.y + c.v.position * w.z;
        const vec3 n = normal();
        const vec3 v = env.view.ortho ? -env.view.forward : unit(env.view.eye - position, n);
        const vec4 mr = texel(m.metallicRoughness);
        const float metallic = m.metallic * mr.b;
        const float roughness = std::max(.045f, m.roughness * mr.g);
        const float alpha = roughness * roughness, a2 = alpha * alpha;
        const vec3 f0 = glm::mix(vec3(.04f), albedo, metallic);
        const vec3 diffuse = albedo * (1 - metallic);
        const float nv = std::max(.0001f, glm::dot(n, v));
        const float ao = 1.f + m.occlusionStrength * (texel(m.occlusion).r - 1.f);
        // Approximate diffuse sky and specular ambient; AO affects indirect light only.
        vec3 color = (diffuse + f0) * ((.16f + .08f * n.y) * ao) + m.emissive * vec3(texel(m.emission));
        for (const auto &lamp : env.lamps) {
            vec3 l = -lamp.axis;
            float attenuation = 1;
            if (lamp.type != Lamp::directional) {
                const vec3 delta = lamp.position - position;
                const float d2 = glm::dot(delta, delta);
                if (d2 == 0) continue;
                l = delta / std::sqrt(d2);
                attenuation = 1.f / d2;
                if (lamp.range > 0) {
                    const float r2 = d2 / (lamp.range * lamp.range);
                    if (r2 >= 1) continue;
                    attenuation *= 1 - r2 * r2;
                }
                if (lamp.type == Lamp::spot) {
                    const float cone = glm::dot(-l, lamp.axis);
                    if (cone <= lamp.cosOuter) continue;
                    if (cone < lamp.cosInner) {
                        const float t = (cone - lamp.cosOuter) / (lamp.cosInner - lamp.cosOuter);
                        attenuation *= t * t;
                    }
                }
            }
            const float nl = glm::dot(n, l);
            if (nl <= 0) continue;
            const vec3 h = unit(l + v, n);
            const float nh = glm::clamp(glm::dot(n, h), 0.f, 1.f);
            const float x = 1 - glm::clamp(glm::dot(v, h), 0.f, 1.f);
            const vec3 fresnel = f0 + (1.f - f0) * (x * x * x * x * x);
            // GGX normal distribution and height-correlated Smith visibility.
            const float d = nh * nh * (a2 - 1) + 1;
            const float distribution = a2 / (pi * d * d);
            const float visibility = .5f / (nl * std::sqrt(nv * nv * (1 - a2) + a2) +
                                            nv * std::sqrt(nl * nl * (1 - a2) + a2));
            const vec3 brdf = (1.f - fresnel) * diffuse / pi + fresnel * (distribution * visibility);
            color += brdf * lamp.power * (nl * attenuation);
        }
        return color;
    }
};

std::uint8_t byte(float v) {
    return static_cast<std::uint8_t>(glm::clamp(v, 0.f, 1.f) * 255.f + .5f);
}
std::uint8_t srgb(float v) {
    if (v >= 1) return 255;
    return byte(v <= .0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - .055f);
}

struct ClipVertex {
    vec3 p, weights;
};

// Fixed subpixel edges give adjacent triangles exactly one owner per sample,
// including on a shared diagonal of two translucent triangles.
constexpr int scale = 256;
struct ScreenVertex {
    int x, y;
    vec3 weightsOverW;
    float depthOverW;
};
std::int64_t edge(const ScreenVertex &a, const ScreenVertex &b, int x, int y) {
    return std::int64_t(b.x - a.x) * (y - a.y) - std::int64_t(b.y - a.y) * (x - a.x);
}
bool inclusive(const ScreenVertex &a, const ScreenVertex &b) {
    return b.y < a.y || (b.y == a.y && b.x > a.x);
}

class Rasterizer {
    const unsigned width, height;
    const Pass pass;
    const Environment &env;
    std::vector<float> depth;
    std::vector<RGB> rgb;
    std::vector<vec3> linear;
    struct Layer {
        vec3 color;
        float opacity, distance;
        unsigned next;
    };
    std::vector<unsigned> heads;
    std::vector<Layer> layers;
    std::vector<Input> vertices;

    void blend(unsigned pixel, vec3 color, float opacity, float distance) {
        if (heads.empty()) heads.assign(depth.size(), none);
        if (layers.size() == none) throw std::length_error("too many transparent fragments");
        // Per-pixel back-to-front order handles intersecting transparent surfaces.
        auto *link = &heads[pixel];
        while (*link != none && layers[*link].distance >= distance) link = &layers[*link].next;
        const unsigned next = *link;
        *link = static_cast<unsigned>(layers.size());
        layers.push_back({color, opacity, distance, next});
    }

    void fragment(unsigned pixel, float distance, const Surface &surface, unsigned id, bool transparent) {
        if (distance >= depth[pixel]) return;
        const auto &material = surface.m;
        const bool mask = material.alphaMode == "MASK";
        vec4 base = material.baseColor;
        if (pass == Pass::frame || mask || transparent) base *= surface.texel(material.albedo);
        if (mask || transparent) {
            base.a *= glm::dot(surface.w, vec3(surface.a.alpha, surface.b.alpha, surface.c.alpha));
            if ((mask && base.a < material.alphaCutoff) || (transparent && base.a <= 0)) return;
        }
        if (pass == Pass::frame) {
            const vec3 color = surface.shade(env, vec3(base));
            if (transparent) {
                blend(pixel, color, base.a, distance);
                return;
            }
            linear[pixel] = color;
        } else if (pass == Pass::normal) {
            const vec3 n = surface.normal() * .5f + .5f;
            rgb[pixel] = {byte(n.x), byte(n.y), byte(n.z)};
        } else if (pass == Pass::id) {
            rgb[pixel] = {std::uint8_t(id), std::uint8_t(id >> 8), std::uint8_t(id >> 16)};
        }
        depth[pixel] = distance;
    }

    ScreenVertex screen(const ClipVertex &v) const {
        const float invW = env.view.ortho ? 1 : 1 / v.p.z;
        const vec2 pos = (vec2(width, height) + vec2(v.p.x, -v.p.y) * invW * env.view.viewport) * .5f;
        return {int(std::lround(pos.x * scale)), int(std::lround(pos.y * scale)),
                v.weights * invW, v.p.z * invW};
    }

    void triangle(ScreenVertex a, ScreenVertex b, ScreenVertex c, Surface &surface,
                  const Instance &instance, bool transparent) {
        const auto area = edge(a, b, c.x, c.y);
        if (!area) return;
        surface.back = (area > 0) != instance.mirrored;
        if (surface.back && !surface.m.doubleSided) return;
        if (area < 0) std::swap(b, c);
        const int left = std::max(0, std::min({a.x, b.x, c.x}) / scale);
        const int top = std::max(0, std::min({a.y, b.y, c.y}) / scale);
        const int right = std::min(int(width) - 1, std::max({a.x, b.x, c.x}) / scale);
        const int bottom = std::min(int(height) - 1, std::max({a.y, b.y, c.y}) / scale);
        const int minA = !inclusive(b, c), minB = !inclusive(c, a), minC = !inclusive(a, b);
        for (int y = top; y <= bottom; ++y) {
            const int sy = y * scale + scale / 2;
            for (int x = left; x <= right; ++x) {
                const int sx = x * scale + scale / 2;
                const auto e0 = edge(b, c, sx, sy), e1 = edge(c, a, sx, sy), e2 = edge(a, b, sx, sy);
                if (e0 < minA || e1 < minB || e2 < minC) continue;
                const float u = float(e0), v = float(e1), w = float(e2);
                const vec3 weights = a.weightsOverW * u + b.weightsOverW * v + c.weightsOverW * w;
                const float reciprocal = 1 / (weights.x + weights.y + weights.z);
                surface.w = weights * reciprocal;
                const float distance = (u * a.depthOverW + v * b.depthOverW + w * c.depthOverW) * reciprocal;
                fragment(y * width + x, distance, surface, instance.node + 1, transparent);
            }
        }
    }

    void clip(Surface &surface, const Instance &instance, bool transparent) {
        const auto &view = env.view;
        // A triangle gains at most one vertex per clipping plane.
        ClipVertex buffers[2][9];
        auto *poly = buffers[0], *out = buffers[1];
        poly[0] = {surface.a.projected, vec3(1, 0, 0)};
        poly[1] = {surface.b.projected, vec3(0, 1, 0)};
        poly[2] = {surface.c.projected, vec3(0, 0, 1)};
        int count = 3;
        for (int plane = 0; plane < 6; ++plane) {
            if (plane == 1 && !view.farPlane) continue;
            float distance[9];
            int outside = 0;
            for (int i = 0; i < count; ++i) {
                const vec3 p = poly[i].p;
                const float w = view.ortho ? 1.f : p.z;
                switch (plane) {
                case 0: distance[i] = p.z - view.nearPlane; break;
                case 1: distance[i] = view.farPlane - p.z; break;
                case 2: distance[i] = w + p.x; break;
                case 3: distance[i] = w - p.x; break;
                case 4: distance[i] = w + p.y; break;
                default: distance[i] = w - p.y;
                }
                outside += distance[i] < 0;
            }
            if (!outside) continue;
            if (outside == count) return;
            int size = 0;
            for (int i = 0, j = count - 1; i < count; j = i++) {
                const float prev = distance[j], curr = distance[i];
                if ((prev < 0 && curr > 0) || (prev > 0 && curr < 0)) {
                    const auto &a = poly[j], &b = poly[i];
                    out[size++] = {(b.p * prev - a.p * curr) / (prev - curr),
                                   (b.weights * prev - a.weights * curr) / (prev - curr)};
                }
                if (curr >= 0) out[size++] = poly[i];
            }
            if (size < 3) return;
            count = size;
            std::swap(poly, out);
        }
        const auto first = screen(poly[0]);
        auto previous = screen(poly[1]);
        for (int i = 2; i < count; ++i) {
            const auto current = screen(poly[i]);
            triangle(first, previous, current, surface, instance, transparent);
            previous = current;
        }
    }

public:
    Rasterizer(unsigned w, unsigned h, Pass p, const Environment &environment)
        : width(w), height(h), pass(p), env(environment), depth(w * h, std::numeric_limits<float>::infinity()),
          rgb(p == Pass::normal || p == Pass::id ? w * h : 0), linear(p == Pass::frame ? w * h : 0, vec3(0)) {}

    void render(const SceneAsset &asset, std::span<const Instance> instances) {
        const MaterialAsset fallback;
        bool hasBlend = false;
        for (int stage = 0; stage < 2; ++stage) {
            for (const auto &instance : instances) {
                if (pass == Pass::id && instance.node >= 0xffffffu)
                    throw std::out_of_range("preview object ID exceeds RGB24");
                if (env.view.outside(instance.bounds)) continue;
                for (const auto &primitive : asset.meshes.at(instance.mesh).primitives) {
                    const auto &material = primitive.material == none ? fallback : asset.materials.at(primitive.material);
                    const bool transparent = material.alphaMode == "BLEND";
                    if (pass == Pass::frame) {
                        hasBlend |= transparent;
                        if (transparent != (stage == 1)) continue;
                    }
                    for (const auto *binding : {&material.albedo, &material.normal, &material.metallicRoughness,
                                                &material.occlusion, &material.emission})
                        if (binding->texture != none && !binding->image)
                            throw std::runtime_error("preview requires a decoded material texture; inspect the compatibility report");
                    const auto &geometry = primitive.geometry;
                    vertices.clear();
                    vertices.reserve(geometry.vertices.size());
                    for (unsigned i = 0; i < geometry.vertices.size(); ++i) {
                        const auto vertex = worldVertex(asset, instance, primitive, i);
                        vertices.push_back({vertex, env.view.project(vertex.position),
                                            primitive.uv1.empty() ? vec2(0) : primitive.uv1.at(i),
                                            primitive.alpha.empty() ? 1.f : primitive.alpha.at(i)});
                    }
                    const auto &indices = geometry.indices;
                    for (std::size_t i = 0; i < indices.size(); i += 3) {
                        Surface surface{vertices.at(indices[i]), vertices.at(indices.at(i + 1)),
                                        vertices.at(indices.at(i + 2)), material, vec3(0), false};
                        clip(surface, instance, transparent);
                    }
                }
            }
            if (!hasBlend) break;
        }
    }

    void save(const std::filesystem::path &path) {
        if (pass == Pass::depth) {
            std::vector<png_uint_16> encoded(depth.size());
            const float n = env.view.nearPlane, f = env.view.farPlane;
            for (std::size_t i = 0; i < depth.size(); ++i) {
                if (!std::isfinite(depth[i])) continue;
                const float value = f ? (f - depth[i]) / (f - n) : n / depth[i];
                encoded[i] = static_cast<png_uint_16>(1 + std::lround(65534 * glm::clamp(value, 0.f, 1.f)));
            }
            writePng(path, width, height, PNG_FORMAT_LINEAR_Y, encoded.data());
            return;
        }
        if (pass == Pass::frame) {
            rgb.resize(linear.size());
            for (std::size_t i = 0; i < linear.size(); ++i) {
                vec3 color = linear[i];
                if (!heads.empty()) {
                    for (auto j = heads[i]; j != none; j = layers[j].next)
                        color = glm::mix(color, layers[j].color, layers[j].opacity);
                }
                rgb[i] = {srgb(color.r), srgb(color.g), srgb(color.b)};
            }
        }
        writePng(path, width, height, PNG_FORMAT_RGB, rgb.data());
    }
};
} // namespace

void renderPreview(const SceneAsset &asset, std::span<const Instance> instances,
                   const std::filesystem::path &output, std::string_view pass,
                   unsigned width, unsigned height, unsigned scene) {
    if (!width || !height || width > 8192 || height > 8192 || width * height > 16777216)
        throw std::invalid_argument("preview dimensions exceed 8192 per axis or 16 megapixels");
    const Pass mode = parsePass(pass);
    const Environment environment(asset, scene, instances, vec2(width, height), mode == Pass::frame);
    Rasterizer rasterizer(width, height, mode, environment);
    rasterizer.render(asset, instances);
    rasterizer.save(output);
}

void renderPreview(const SceneAsset &asset, const std::filesystem::path &output, std::string_view pass,
                   unsigned width, unsigned height, unsigned scene) {
    renderPreview(asset, instantiateScene(asset, scene), output, pass, width, height, scene);
}
} // namespace omg::asset
