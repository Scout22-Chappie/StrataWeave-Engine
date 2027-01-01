#include "engine/resources/gltf_data.hpp"
#include <array>
#include <charconv>
#include <glm/gtc/packing.hpp>
#include <zlib.h>

namespace omg::glb {
namespace {
struct Cursor {
    Bytes bytes;
    Bytes take(std::size_t size) {
        require(size <= bytes.size(), "truncated texture");
        auto result = bytes.first(size);
        bytes = bytes.subspan(size);
        return result;
    }
    template<class T> T read() { return little<T>(take(sizeof(T)).data()); }
    std::string_view until(char separator) {
        auto end = std::ranges::find(bytes, separator);
        require(end != bytes.end(), "unterminated image field");
        auto part = take(end - bytes.begin() + 1);
        return {reinterpret_cast<const char*>(part.data()), part.size()-1};
    }
};
void allocate(Accessors& reader, TextureImage& out, std::uint64_t w, std::uint64_t h, bool floating) {
    require(w && h && w <= 4096 && h <= 4096, "invalid texture dimensions");
    reader.charge(w*h, floating ? 16 : 4);
    out.width = unsigned(w); out.height = unsigned(h);
    if (floating) out.rgba32f.resize(w*h*4, 1.f);
    else out.rgba.resize(w*h*4, 255);
}
void radiance(Accessors& reader, Cursor input, TextureImage& out) {
    bool format{};
    for (;;) {
        auto line = input.until('\n');
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.empty()) break;
        if (line == "FORMAT=32-bit_rle_rgbe") format = true;
    }
    auto line = input.until('\n');
    auto dim = [&](std::string_view prefix) {
        require(line.starts_with(prefix), "unsupported HDR orientation");
        line.remove_prefix(prefix.size());
        unsigned n{};
        auto [end, ec] = std::from_chars(line.data(), line.data()+line.size(), n);
        require(ec == std::errc{}, "invalid HDR resolution");
        line.remove_prefix(end-line.data());
        return n;
    };
    auto height = dim("-Y "), width = dim(" +X ");
    require(format && (line.empty() || line == "\r"), "invalid RGBE header");
    allocate(reader,out,width,height,true);
    std::vector<std::array<unsigned char,4>> scan(width);
    for (unsigned y = 0; y < height; ++y) {
        auto b = input.bytes;
        bool rle = width >= 8 && b.size() >= 4 && b[0] == 2 && b[1] == 2 && !(b[2]&128);
        if (rle) {
            require((b[2]*256u + b[3]) == width, "invalid RGBE scanline");
            input.take(4);
            for (unsigned k = 0; k < 4; ++k) for (unsigned x = 0; x < width;) {
                auto code = input.read<std::uint8_t>();
                unsigned size = code > 128 ? code-128 : code;
                require(size && size <= width-x, "invalid RGBE run");
                auto bytes = input.take(code > 128 ? 1 : size);
                for (unsigned j = 0; j < size; ++j) scan[x++][k] = bytes[code > 128 ? 0 : j];
            }
        } else {
            auto bytes = input.take(width*4);
            std::memcpy(scan.data(),bytes.data(),bytes.size());
        }
        for (unsigned x = 0; x < width; ++x) {
            auto& p = scan[x];
            require(rle || p[0] != 1 || p[1] != 1 || p[2] != 1, "old RGBE runs unsupported");
            float f = p[3] ? std::ldexp(1.f, int(p[3])-136) : 0;
            for (unsigned k = 0; k < 3; ++k) out.rgba32f[(y*width+x)*4+k] = f*p[k];
        }
    }
    require(input.bytes.empty(), "trailing HDR bytes");
}

// Single-part scanline OpenEXR. ZIP/ZIPS first reverse the byte predictor,
// then interleave the split even and odd byte sequences (OpenEXR file order).
void exr(Accessors& reader, Bytes bytes, TextureImage& out) {
    Cursor input{bytes};
    require(input.read<std::uint32_t>() == 20000630 && input.read<std::uint32_t>() == 2, "expected scanline EXR v2");
    struct Plane { unsigned component, size; };
    std::vector<Plane> planes;
    unsigned compression = ~0u, stride{}, mask{};
    std::int32_t y0{};
    std::int64_t width{}, height{};
    while (true) {
        auto key = input.until(0);
        if (key.empty()) break;
        auto type = input.until(0);
        Cursor attr{input.take(input.read<std::uint32_t>())};
        if (key == "channels") {
            require(type == "chlist" && planes.empty(), "invalid EXR channels");
            while (true) {
                auto name = attr.until(0);
                if (name.empty()) break;
                auto c = std::string_view("RGBA").find(name);
                require(name.size()==1 && c < 4 && !(mask & (1u<<c)), "expected EXR RGB(A)");
                mask |= 1u << c;
                auto code = attr.read<std::uint32_t>();
                attr.take(4);
                require((code == 1 || code == 2) && attr.read<unsigned>() == 1 && attr.read<unsigned>() == 1, "unsupported EXR channel layout");
                planes.push_back({unsigned(c),code*2});
                stride += code*2;
            }
        } else if (key == "compression") {
            require(type == "compression" && compression == ~0u, "invalid EXR compression field");
            compression = attr.read<std::uint8_t>();
        } else if (key == "dataWindow") {
            require(type == "box2i" && !width, "invalid EXR window");
            auto x0 = attr.read<std::int32_t>(); y0 = attr.read<std::int32_t>();
            width = std::int64_t(attr.read<std::int32_t>())-x0+1;
            height = std::int64_t(attr.read<std::int32_t>())-y0+1;
        } else continue;
        require(attr.bytes.empty(), "incorrect EXR field size");
    }
    require((mask & 7) == 7 && (compression == 0 || compression == 2 || compression == 3), "expected RGB EXR NONE/ZIPS/ZIP");
    allocate(reader,out,width,height,true);
    auto rows = compression == 3 ? 16u : 1u;
    std::vector<std::uint8_t> raw, split;
    for (unsigned y = 0; y < out.height; y += rows) {
        auto offset = input.read<std::uint64_t>();
        require(offset < bytes.size(), "invalid EXR chunk offset");
        Cursor block{bytes.subspan(offset)};
        require(block.read<std::int32_t>() == std::int64_t(y0)+y, "unexpected EXR scanline");
        Cursor src{block.take(block.read<std::uint32_t>())};
        auto n = std::min(out.height-y, rows);
        auto expected = out.width * n * stride;
        if (src.bytes.size() != expected) {
            require(compression && src.bytes.size() < expected, "invalid EXR chunk size");
            split.resize(expected); raw.resize(expected);
            uLongf size = expected;
            require(uncompress(split.data(), &size, src.bytes.data(), uLong(src.bytes.size())) == Z_OK && size == expected, "bad EXR ZIP data");
            for (unsigned i = 1; i < expected; ++i) split[i] = std::uint8_t(split[i-1]+split[i]-128);
            for (unsigned i = 0; i < expected; ++i) raw[i] = split[i/2 + (i%2)*(expected/2)];
            src.bytes = raw;
        }
        for (unsigned j = 0; j < n; ++j) for (auto plane : planes) for (unsigned x = 0; x < out.width; ++x) {
            float f = plane.size == 2 ? glm::unpackHalf2x16(src.read<std::uint16_t>()).x : std::bit_cast<float>(src.read<std::uint32_t>());
            require(std::isfinite(f), "non-finite EXR pixel");
            out.rgba32f[((y+j)*out.width+x)*4 + plane.component] = f;
        }
    }
}
using Color = std::array<std::uint8_t,4>;
Color rgb565(unsigned bits) {
    return {std::uint8_t(((bits>>11)*255+15)/31), std::uint8_t((((bits>>5)&63)*255+31)/63), std::uint8_t(((bits&31)*255+15)/31),255};
}
void bcChannel(Cursor& input, Color* block, unsigned channel) {
    auto v = input.read<std::uint64_t>();
    unsigned a = v&255, b = (v>>8)&255;
    for (int i=0; i<16; ++i) {
        unsigned j = (v>>(16+3*i))&7;
        unsigned denom = a>b ? 7 : 5;
        unsigned sample = j==0 ? a : j==1 ? b : j>denom ? (j==7 ? 255 : 0) : ((denom+1-j)*a+(j-1)*b)/denom;
        block[i][channel] = std::uint8_t(sample);
    }
}
void ktx(Accessors& reader, Bytes bytes, TextureImage& out) {
    Cursor input{bytes};
    input.take(12);
    auto format = input.read<unsigned>();
    require(input.read<unsigned>() == 1, "invalid KTX2 type size");
    auto w = input.read<unsigned>(), h = input.read<unsigned>();
    require(input.read<unsigned>() == 0 && input.read<unsigned>() == 0 && input.read<unsigned>() == 1, "expected 2D KTX2");
    auto levels = input.read<unsigned>();
    require(levels <= 13 && input.read<unsigned>() == 0, "unsupported KTX2 levels or supercompression");
    input.take(32);
    auto offset = input.read<std::uint64_t>(), size = input.read<std::uint64_t>();
    require(offset >= 80 + 24*std::max(1u,levels) && offset <= bytes.size() && size <= bytes.size()-offset && input.read<std::uint64_t>() == size, "invalid KTX2 level");
    auto data = bytes.subspan(offset,size);
    allocate(reader,out,w,h,false);
    if (format == 37 || format == 43) {
        require(size == out.rgba.size(), "invalid KTX2 RGBA size");
        std::memcpy(out.rgba.data(),data.data(),size);
        return;
    }
    bool bc1 = format >= 131 && format <= 134, bc3 = format == 137 || format == 138, bc5 = format == 141;
    require(bc1 || bc3 || bc5, "unsupported KTX2 Vulkan format");
    require(size == ((w+3)/4)*((h+3)/4)*(bc1 ? 8 : 16), "invalid KTX2 blocks");
    Cursor blocks{data};
    for (unsigned y=0; y<h; y+=4) for (unsigned x=0; x<w; x+=4) {
        Color block[16]{};
        if (bc5) {
            bcChannel(blocks,block,0); bcChannel(blocks,block,1);
            for (auto& c : block) c[3] = 255;
        } else {
            if (bc3) bcChannel(blocks,block,3);
            unsigned a = blocks.read<std::uint16_t>(), b = blocks.read<std::uint16_t>();
            Color table[4]{rgb565(a),rgb565(b),{0,0,0,255},{0,0,0,255}};
            for (unsigned c=0; c<3; ++c) {
                unsigned u = table[0][c], v = table[1][c];
                if (!bc1 || a>b) { table[2][c] = std::uint8_t((2*u+v)/3); table[3][c] = std::uint8_t((u+2*v)/3); }
                else { table[2][c] = std::uint8_t((u+v)/2); if (format >= 133) table[3][3] = 0; }
            }
            auto codes = blocks.read<std::uint32_t>();
            for (unsigned k=0; k<16; ++k) {
                auto color = table[(codes>>(2*k))&3];
                if (bc3) color[3] = block[k][3];
                block[k] = color;
            }
        }
        for (unsigned dy=0; dy<4 && y+dy<h; ++dy) for (unsigned dx=0; dx<4 && x+dx<w; ++dx)
            std::memcpy(out.rgba.data()+((y+dy)*w+x+dx)*4, block[dy*4+dx].data(),4);
    }
}
} // namespace

bool decodeLinearOrBlocks(Accessors& reader, Bytes bytes, TextureImage& out) {
    std::string_view magic(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    if (magic.starts_with("#?RADIANCE\n") || magic.starts_with("#?RGBE\n")) radiance(reader,{bytes},out);
    else if (magic.starts_with("\x76\x2f\x31\x01")) exr(reader,bytes,out);
    else if (magic.starts_with(std::string_view("\xabKTX 20\xbb\r\n\x1a\n",12))) ktx(reader,bytes,out);
    else return false;
    return true;
}
} // namespace omg::glb
