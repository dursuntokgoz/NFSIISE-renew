#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nfs::game {

struct HdTextureImage
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
};

/* Computes a deterministic 64-bit FNV-1a hash of a texture's dimensions and
 * RGBA pixel payload so external HD texture packs can replace textures by ID. */
std::uint64_t hashTextureRgba(std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba, std::size_t byteCount);

/* Formats a 64-bit texture hash as a 16-character lowercase hex string. */
std::string formatTextureHash(std::uint64_t hash);

/* Manages HD texture replacement (textures/<hash>.png) and optional texture
 * dumping (textures/dump/<hash>.png) for authoring AI-upscaled packs. */
class TexturePackManager
{
public:
    TexturePackManager() = default;

    void setRootDirectory(std::filesystem::path root);
    const std::filesystem::path& rootDirectory() const;

    /* Looks up a replacement PNG for the given texture hash. Missing entries
     * are negatively cached so repeated uploads do not hit the filesystem. */
    const HdTextureImage* findReplacement(std::uint64_t hash);

    /* Writes the original RGBA texture to <root>/dump/<hash>.png once per hash. */
    bool dumpTexture(std::uint64_t hash, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba);

    void clearCache();

private:
    std::filesystem::path m_root = "textures";
    std::unordered_map<std::uint64_t, HdTextureImage> m_loaded;
    std::unordered_set<std::uint64_t> m_missing;
    std::unordered_set<std::uint64_t> m_dumped;
};

TexturePackManager& texturePackManager();

}
