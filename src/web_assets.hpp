#pragma once
#include <cstddef>
#include <vector>

namespace vs {
struct WebAsset {
    const char* path;
    const char* type;
    const char* data;
    size_t size;
};
const std::vector<WebAsset>& webAssets();  // generated from web/ by cmake/embed.cmake
}  // namespace vs
