#pragma once
#include "engine/resources/paths.hpp"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_error.h>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace omg {
inline std::filesystem::path binaryDirectory() {
    const char *base = SDL_GetBasePath();
    if (!base) throw std::runtime_error(SDL_GetError());
#ifdef _WIN32
    // SDL paths are UTF-8, not the process ANSI code page.
    return std::filesystem::path(std::u8string(base, base + std::strlen(base)));
#else
    return std::filesystem::path(base);
#endif
}

inline std::filesystem::path shaderDirectory(const std::filesystem::path &requested) {
    return requested.empty() ? binaryDirectory() / "shaders" : resourcePath(requested);
}
}
