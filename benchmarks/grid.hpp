#pragma once

#include <filesystem>

namespace bench {
struct Grid {
    unsigned columns, rows;
    unsigned copies = 1;
    bool skinned = false;
    unsigned textureSize = 0;
};
// Unit square, two triangles per cell. Each copy references the same mesh.
void writeGrid(const std::filesystem::path &file, Grid grid);
} // namespace bench
