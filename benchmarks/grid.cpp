#include "grid.hpp"
#include "stats.hpp"
#include <png.h>
#include <array>
#include <bit>
#include <csetjmp>
#include <fstream>
#include <sstream>

namespace bench {
namespace {
// Stream one scanline at a time so fixture creation does not allocate a second
// full image. Keep C++ owners outside libpng's longjmp frame.
struct PngWriter {
    std::ofstream out;
    std::vector<png_byte> row;
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info{};

    ~PngWriter() { png_destroy_write_struct(&png, &info); }

    static void append(png_structp ctx, png_bytep bytes, png_size_t length) {
        auto &stream = *static_cast<std::ofstream *>(png_get_io_ptr(ctx));
        if (!stream.write(reinterpret_cast<const char *>(bytes), std::streamsize(length)))
            png_error(ctx, "cannot write benchmark PNG");
    }

    void save(const std::filesystem::path &file, unsigned n) {
        out.open(file, std::ios::binary);
        check(out && png, "cannot initialize PNG writer");
        row.resize(n * 4);
        if (setjmp(png_jmpbuf(png)))
            throw std::runtime_error("cannot encode benchmark PNG");
        info = png_create_info_struct(png);
        check(info != nullptr, "cannot allocate PNG metadata");
        png_set_write_fn(png, &out, append, nullptr);
        png_set_IHDR(png, info, n, n, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_set_compression_level(png, 1);
        png_set_filter(png, PNG_FILTER_TYPE_BASE, PNG_FILTER_SUB);
        png_write_info(png, info);
        for (unsigned x = 0; x < n; ++x) {
            row[4 * x] = row[4 * x + 3] = 255;
            row[4 * x + 1] = png_byte(x);
        }
        for (unsigned y = 0; y < n; ++y) {
            for (unsigned x = 0; x < n; ++x)
                row[4 * x + 2] = png_byte(y);
            png_write_row(png, row.data());
        }
        png_write_end(png, info);
        out.close();
        check(bool(out), "cannot close benchmark PNG");
    }
};

void nodes(std::ostream &json, Grid grid) {
    json << R"("scene":0,"scenes":[{"nodes":[)";
    for (unsigned i = 0; i < grid.copies; ++i)
        json << (i ? "," : "") << (grid.skinned ? 4 * i : i);
    json << R"(]}],"nodes":[)";
    for (unsigned i = 0; i < grid.copies; ++i) {
        if (i)
            json << ',';
        if (grid.skinned) {
            json << R"({"translation":[)" << 2 * i << R"(,0,0],"children":[)" << 4 * i + 1 << ',' << 4 * i + 2
                 << R"(]},{"mesh":0,"skin":)" << i << R"(},{"children":[)" << 4 * i + 3 << "]},{}";
        } else {
            json << R"({"mesh":0,"translation":[)" << i % 100 << ",0," << -int(i / 100) << "]}";
        }
    }
    json << ']';
    if (!grid.skinned)
        return;
    json << R"(,"skins":[)";
    for (unsigned i = 0; i < grid.copies; ++i)
        json << (i ? "," : "") << R"({"joints":[)" << i * 4 + 2 << ',' << i * 4 + 3 << "]}";
    json << R"(],"animations":[{"samplers":[{"input":6,"output":7}],"channels":[)";
    for (unsigned i = 0; i < grid.copies; ++i)
        json << (i ? "," : "") << R"({"sampler":0,"target":{"node":)" << i * 4 + 3 << R"(,"path":"translation"}})";
    json << "]}]";
}

using Point = std::array<float, 8>; // position, normal, UV
struct Skin {
    std::array<std::uint8_t, 4> joints{0, 1, 0, 0};
    std::array<float, 4> weights{.5f, .5f, 0, 0};
};
constexpr std::array<float, 8> animation{0, 1, 0, 0, 0, 0, 1, 0}; // two times and two translations
static_assert(sizeof(Skin) == 20 && sizeof(Point) == 32 && std::endian::native == std::endian::little);

template <class T> void write(std::ofstream &file, const T &items) {
    file.write(reinterpret_cast<const char *>(items.data()), std::streamsize(items.size() * sizeof(items[0])));
}
} // namespace

void writeGrid(const std::filesystem::path &file, Grid grid) {
    const auto stride = grid.columns + 1;
    const auto vertices = stride * (grid.rows + 1), indices = 6 * grid.columns * grid.rows;
    const auto positionsBytes = vertices * sizeof(Point), indexBytes = indices * sizeof(std::uint32_t);
    const auto skinOffset = positionsBytes + indexBytes, keyOffset = skinOffset + vertices * sizeof(Skin);
    const auto bytes = std::uint32_t(grid.skinned ? keyOffset + sizeof(animation) : skinOffset);
    std::ostringstream json;
    json << R"({"asset":{"version":"2.0"},)";
    nodes(json, grid);
    if (grid.textureSize) {
        PngWriter{}.save(file.parent_path() / "ramp.png", grid.textureSize);
        json << R"(,"images":[{"uri":"ramp.png"}],"textures":[{"source":0}])"
                R"(,"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])";
    }
    json << R"(,"meshes":[{"primitives":[{"indices":3,)";
    if (grid.textureSize)
        json << R"("material":0,)";
    json << R"("attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2)";
    if (grid.skinned)
        json << R"(,"JOINTS_0":4,"WEIGHTS_0":5)";
    json << R"(}}]}],"buffers":[{"byteLength":)" << bytes << R"(}],"bufferViews":[)"
         << R"({"buffer":0,"byteStride":32,"byteLength":)" << positionsBytes
         << R"(},{"buffer":0,"byteOffset":)" << positionsBytes << R"(,"byteLength":)" << indexBytes << '}';
    if (grid.skinned)
        json << R"(,{"buffer":0,"byteStride":20,"byteOffset":)" << skinOffset << R"(,"byteLength":)" << keyOffset - skinOffset
             << R"(},{"buffer":0,"byteLength":32,"byteOffset":)" << keyOffset << '}';
    json << R"(],"accessors":[)"
         << R"({"bufferView":0,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,1,0],"count":)" << vertices
         << R"(},{"bufferView":0,"byteOffset":12,"componentType":5126,"type":"VEC3","count":)" << vertices
         << R"(},{"bufferView":0,"byteOffset":24,"componentType":5126,"type":"VEC2","count":)" << vertices
         << R"(},{"bufferView":1,"componentType":5125,"type":"SCALAR","count":)" << indices << '}';
    if (grid.skinned)
        json << R"(,{"bufferView":2,"componentType":5121,"type":"VEC4","count":)" << vertices
             << R"(},{"bufferView":2,"byteOffset":4,"componentType":5126,"type":"VEC4","count":)" << vertices
             << R"(},{"bufferView":3,"componentType":5126,"type":"SCALAR","count":2,"min":[0],"max":[1]})"
                R"(,{"bufferView":3,"byteOffset":8,"componentType":5126,"type":"VEC3","count":2})";
    json << "]}";
    auto metadata = std::move(json).str();
    while (metadata.size() % 4)
        metadata += ' ';
    const auto length = std::uint32_t(metadata.size());
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(file, std::ios::binary);
    write(out, std::array<std::uint32_t, 5>{0x46546C67, 2, 28 + length + bytes, length, 0x4E4F534A});
    write(out, metadata);
    write(out, std::array<std::uint32_t, 2>{bytes, 0x004E4942});
    std::vector<Point> row(stride);
    for (unsigned y = 0; y <= grid.rows; ++y) {
        for (unsigned x = 0; x < stride; ++x) {
            const float u = float(x) / float(grid.columns), v = float(y) / float(grid.rows);
            row[x] = {u, v, 0, 0, 0, 1, u, v};
        }
        write(out, row);
    }
    std::vector<std::array<std::uint32_t, 6>> cells(grid.columns);
    for (unsigned y = 0; y < grid.rows; ++y) {
        for (unsigned x = 0; x < grid.columns; ++x) {
            const auto k = y * stride + x;
            cells[x] = {k, k + 1, k + stride, k + stride, k + 1, k + stride + 1};
        }
        write(out, cells);
    }
    if (grid.skinned) {
        std::vector<Skin> weights(stride);
        for (unsigned y = 0; y <= grid.rows; ++y)
            write(out, weights);
        write(out, animation);
    }
    out.close();
}
} // namespace bench
