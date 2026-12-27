#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nfs::remaster {

/* EA NFS2 / OpenNFS LibOpenNFS (MIT) car paint alpha channel selectors. */
constexpr std::uint8_t NFS2_PRIMARY_PAINT_ALPHA = 128;
constexpr std::uint8_t NFS2_SECONDARY_PAINT_ALPHA = 192;

struct FshTextureImage
{
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba; /* Tightly packed RGBA8888 */
    bool storageRotated = false;
    bool usesPaintMask = false;
};

struct FshArchiveData
{
    std::string directoryId;
    bool wasCompressed = false;
    std::vector<FshTextureImage> textures;
    std::unordered_map<std::string, std::size_t> nameIndex;

    const FshTextureImage* findByName(std::string_view name) const;
    const FshTextureImage* findByNumber(std::uint32_t texNumber) const;
};

/* Detects EA QFS/RefPack LZ77 compression header (0x10 0xFB / 0x11 0xFB). */
bool isQfsCompressed(std::span<const std::uint8_t> bytes);

/* Decompresses an EA QFS/RefPack compressed buffer into raw bytes. */
std::optional<std::vector<std::uint8_t>> decompressQfs(std::span<const std::uint8_t> input, std::string& error);

/* Classifies an NFS2 RGB pixel into primary paint, secondary paint, or neutral (0). */
std::uint8_t nfs2PaintSelector(std::uint8_t r, std::uint8_t g, std::uint8_t b);

/* Applies OpenNFS NFS2 CarMaterials decoding in-place: unrotates quarter-turn
 * PSH bitmaps and converts quantized green/blue car paint ramps into neutral
 * luminance with PrimaryPaintAlpha / SecondaryPaintAlpha while preserving cutouts. */
void decodeNfs2CarTexture(FshTextureImage& image);

/* Parses an EA FSH or QFS-compressed FSH texture archive from memory into RGBA8888 images. */
std::optional<FshArchiveData> parseFshBuffer(std::span<const std::uint8_t> bytes, std::string& error);

/* Loads and parses a .qfs or .fsh texture archive from disk. */
std::optional<FshArchiveData> loadFshFile(const std::filesystem::path& path, std::string& error);

}
