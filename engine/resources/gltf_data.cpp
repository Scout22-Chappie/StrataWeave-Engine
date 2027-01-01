#include "engine/resources/gltf_data.hpp"
#include <csetjmp>
#include <png.h>
#include <set>
#ifdef SW_WITH_JPEG
#include <jpeglib.h>
#endif

namespace omg::glb {
// glTF determines the transfer function by texture role. Use the native
// PNG reader to preserve 16-bit data, straight alpha and raw ORM channels.
// All owners live outside the libpng setjmp frame, including the row table.
struct PngReader {
    Bytes input;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info{};
    std::vector<png_bytep> rows;
    std::vector<std::uint16_t> samples;

    explicit PngReader(Bytes bytes) : input(bytes) {}
    PngReader(const PngReader&) = delete;
    ~PngReader() { png_destroy_read_struct(&png, &info, nullptr); }

    static void readBytes(png_structp ctx, png_bytep dest, png_size_t size) {
        auto& data = *static_cast<Bytes*>(png_get_io_ptr(ctx));
        if (size > data.size()) png_error(ctx, "truncated PNG");
        std::memcpy(dest, data.data(), size);
        data = data.subspan(size);
    }

    void decode(Accessors& reader, TextureImage& image) {
        if (!png) throw std::bad_alloc();
        if (setjmp(png_jmpbuf(png))) fail("invalid embedded PNG");
        info = png_create_info_struct(png);
        if (!info) throw std::bad_alloc();
        png_set_user_limits(png, 4096, 4096);
        png_set_read_fn(png, &input, readBytes);
        png_read_info(png, info);
        image.width = png_get_image_width(png, info);
        image.height = png_get_image_height(png, info);
        const bool high = png_get_bit_depth(png, info) == 16;
        const auto color = png_get_color_type(png, info);
        png_set_expand(png);
        if (!(color & PNG_COLOR_MASK_COLOR)) png_set_gray_to_rgb(png);
        if (!(color & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
            png_set_add_alpha(png, high ? 65535 : 255, PNG_FILLER_AFTER);
        if constexpr (std::endian::native == std::endian::little)
            if (high) png_set_swap(png);
        png_set_interlace_handling(png);
        png_read_update_info(png, info);

        const std::size_t count = image.width * image.height * 4;
        reader.charge(count, high ? sizeof(float) : 1);
        const auto scratch = image.height * sizeof(png_bytep) + (high ? count * sizeof(std::uint16_t) : 0);
        reader.charge(scratch, 1);
        if (high) samples.resize(count);
        else image.rgba.resize(count);
        auto start = high ? reinterpret_cast<png_bytep>(samples.data()) : image.rgba.data();
        rows.resize(image.height);
        const auto stride = png_get_rowbytes(png, info);
        for (unsigned row = 0; row < image.height; ++row) rows[row] = start + row * stride;
        png_read_image(png, rows.data());
        png_read_end(png, nullptr);
        require(input.empty(), "trailing PNG data");
        if (high) {
            image.rgba32f.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                float x = samples[i] / 65535.f;
                if (image.srgb && i % 4 != 3)
                    x = x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f);
                image.rgba32f[i] = x;
            }
        }
        reader.remaining += scratch;
    }
};


#ifdef SW_WITH_JPEG
struct JpegReader {
    jpeg_error_mgr errors{};
    jpeg_decompress_struct decoder{};
    std::jmp_buf jump;
    std::vector<JSAMPLE> row;
    ~JpegReader() { jpeg_destroy_decompress(&decoder); }
    void decode(Accessors& reader, Bytes input, TextureImage& image) {
        decoder.err = jpeg_std_error(&errors);
        decoder.client_data = this;
        errors.error_exit = [](j_common_ptr c) { std::longjmp(static_cast<JpegReader*>(c->client_data)->jump, 1); };
        errors.emit_message = [](j_common_ptr c, int level) { if (level < 0) c->err->error_exit(c); };
        if (setjmp(jump)) fail("invalid JPEG");
        jpeg_create_decompress(&decoder);
        jpeg_mem_src(&decoder, input.data(), static_cast<unsigned long>(input.size()));
        jpeg_read_header(&decoder, TRUE);
        image.width = decoder.image_width;
        image.height = decoder.image_height;
        require(image.width <= 4096 && image.height <= 4096, "oversized JPEG");
        reader.charge(image.width * image.height, 4);
        image.rgba.resize(image.width * image.height * 4, 255);
        decoder.out_color_space = JCS_RGB;
        jpeg_start_decompress(&decoder);
        row.resize(image.width * 3);
        auto dest = image.rgba.data();
        while (decoder.output_scanline < image.height) {
            auto p = row.data();
            require(jpeg_read_scanlines(&decoder, &p, 1) == 1, "truncated JPEG");
            for (unsigned x = 0; x < image.width; ++x, dest += 4) std::memcpy(dest, p + x * 3, 3);
        }
        jpeg_finish_decompress(&decoder);
    }
};
#endif
void decodeImage(Accessors& reader, Bytes bytes, TextureImage& image) {
    if (bytes.size() >= 8 && !png_sig_cmp(bytes.data(), 0, 8)) return PngReader(bytes).decode(reader, image);
#ifdef SW_WITH_JPEG
    if (bytes.size() >= 2 && bytes[0] == 255 && bytes[1] == 216) return JpegReader().decode(reader, bytes, image);
#endif
    fail("unsupported image encoding (PNG or optional SW_WITH_JPEG required)");
}

animation::Transform restPose(Json node) {
    animation::Transform pose;
    if (auto matrix = member(node, "matrix")) {
        require(!member(node, "translation") && !member(node, "rotation") && !member(node, "scale") &&
                length(matrix) == 16, "invalid node matrix or conflicting TRS");
        glm::mat4 m;
        for (unsigned c = 0; c < 16; ++c) m[c/4][c%4] = scalar(item(matrix, c));
        require(m[0].w == 0 && m[1].w == 0 && m[2].w == 0 && m[3].w == 1, "non-affine node");
        pose.translation = glm::vec3(m[3]);
        glm::mat3 frame(m);
        for (int c = 0; c < 3; ++c) {
            const float scale = glm::length(frame[c]);
            require(scale > 0 && std::isfinite(scale), "singular node matrix");
            pose.scale[c] = scale;
            frame[c] /= scale;
        }
        if (glm::determinant(frame) < 0) {
            pose.scale.x = -pose.scale.x;
            frame[0] = -frame[0];
        }
        require(std::abs(glm::dot(frame[0], frame[1])) < 1.e-5f &&
                std::abs(glm::dot(frame[0], frame[2])) < 1.e-5f &&
                std::abs(glm::dot(frame[1], frame[2])) < 1.e-5f, "sheared node transform");
        pose.rotation = glm::normalize(glm::quat_cast(frame));
    } else {
        if (auto t = member(node, "translation")) pose.translation = triple(t);
        if (auto s = member(node, "scale")) pose.scale = triple(s);
        if (auto q = member(node, "rotation")) {
            require(length(q) == 4, "expected rotation quaternion");
            glm::quat r{scalar(item(q, 3)), scalar(item(q, 0)), scalar(item(q, 1)), scalar(item(q, 2))};
            require(std::abs(glm::length(r) - 1.f) < 1.e-4f, "non-unit node rotation");
            pose.rotation = glm::normalize(r);
        }
    }
    return pose;
}

animation::Path targetPath(std::string_view name) {
    if (name == "translation") return animation::Path::translation;
    if (name == "rotation") return animation::Path::rotation;
    if (name == "scale") return animation::Path::scale;
    if (name == "weights") return animation::Path::weights;
    fail("unsupported animation path");
}
animation::Interpolation interpolation(Json sampler) {
    auto mode = member(sampler, "interpolation");
    if (!mode) return animation::Interpolation::linear;
    const auto name = stringValue(mode);
    if (name == "LINEAR") return animation::Interpolation::linear;
    if (name == "STEP") return animation::Interpolation::step;
    if (name == "CUBICSPLINE") return animation::Interpolation::cubicSpline;
    fail("unknown interpolation");
}

void Decoder::animations(animation::Library& lib) {
    auto entries = field(root, "animations");
    require(length(entries) && length(entries) <= 4096, "invalid animation count");
    charge(length(entries), sizeof(animation::Clip));
    lib.clips.reserve(length(entries));
    for (unsigned i = 0; i < length(entries); ++i) {
        auto entry = item(entries, i);
        auto& clip = lib.clips.emplace_back();
        if (auto name = member(entry, "name")) clip.name = stringValue(name);
        auto samplers = field(entry, "samplers");
        auto channels = field(entry, "channels");
        require(length(channels) && length(channels) <= 4 * lib.nodes.size(), "invalid channel count");
        charge(length(channels), sizeof(animation::Channel));
        clip.channels.reserve(length(channels));
        std::set<std::pair<unsigned, animation::Path>> targets;
        for (unsigned j = 0; j < length(channels); ++j) {
            auto src = item(channels, j);
            auto target = field(src, "target");
            auto sampler = item(samplers, number(field(src, "sampler")));
            auto& c = clip.channels.emplace_back();
            c.node = number(field(target, "node"));
            auto node = item(field(root, "nodes"), c.node);
            require(!member(node, "matrix"), "animation requires TRS node");
            c.path = targetPath(stringValue(field(target, "path")));
            require(targets.emplace(c.node, c.path).second, "duplicate animation target");
            c.interpolation = interpolation(sampler);
            const bool cubic = c.interpolation == animation::Interpolation::cubicSpline;
            auto input = accessor(field(sampler, "input"));
            auto count = number(field(input, "count"));
            require(count >= (cubic ? 2u : 1u), "insufficient sampler keys");
            keys(input, count, 1, Encoding::floating, c.times, [](Stream data, unsigned k) {
                return data.get(k, 0);
            });
            require(c.times[0] >= 0, "negative animation time");
            for (unsigned k = 1; k < count; ++k)
                require(c.times[k] > c.times[k-1], "non-increasing animation time");
            auto min = field(input, "min"), max = field(input, "max");
            require(length(min) == 1 && length(max) == 1 &&
                    scalar(item(min, 0)) == c.times.front() && scalar(item(max, 0)) == c.times.back(),
                    "incorrect time range");
            clip.duration = std::max(clip.duration, c.times.back());

            const bool rotation = c.path == animation::Path::rotation;
            const unsigned outputs = cubic ? 3 * count : count;
            auto output = accessor(field(sampler, "output"));
            if (c.path == animation::Path::weights) {
                auto n = lib.nodes[c.node].weights.size();
                require(n && outputs <= UINT32_MAX / n, "invalid morph animation width");
                c.weightCount = static_cast<unsigned>(n);
                keys(output, outputs * c.weightCount, 1, Encoding::rotation, c.weights,
                     [](Stream data, unsigned k) { return data.get(k, 0); });
                continue;
            }
            auto type = keys(output, outputs, rotation ? 4 : 3, rotation ? Encoding::rotation : Encoding::floating,
                             c.values, [rotation](Stream data, unsigned k) {
                return glm::vec4(data.vec(k), rotation ? data.get(k, 3) : 0.f);
            });
            if (rotation) {
                const float error = width(type) == 1 ? .01f : .0001f;
                for (unsigned k = cubic ? 1 : 0; k < outputs; k += cubic ? 3 : 1) {
                    const float norm = glm::length(c.values[k]);
                    require(std::abs(norm - 1.f) < error, "non-unit rotation key");
                    c.values[k] /= norm;
                }
            }
        }
    }
}

} // namespace omg::glb
