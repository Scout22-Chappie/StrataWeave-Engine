#include "engine/animation/humanoid.hpp"
#include "engine/resources/gltf_character.hpp"
#include <algorithm>

namespace omg::animation {
MotionBank::MotionBank(const std::filesystem::path &directory, const Library &target) {
    Builder builder(target);
    const auto pack = directory / "locomotion.glb";
    if (std::filesystem::exists(pack))
        builder.add(loadLibrary(pack), "locomotion", 1);
    if (!target.clips.empty())
        builder.add(target, {}, 2);
    std::vector<std::filesystem::path> files;
    if (std::filesystem::exists(directory))
        for (const auto &file : std::filesystem::directory_iterator(directory))
            if (file.path().extension() == ".glb" && file.path() != pack)
                files.push_back(file.path());
    std::ranges::sort(files);
    for (const auto &path : files)
        builder.add(loadLibrary(path), path.stem().string(), 3);
    data_ = builder.finish();
}
} // namespace omg::animation
