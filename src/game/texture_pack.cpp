#include "game/texture_pack.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "third_party/stb/stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb/stb_image_write.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <fstream>
#include <iterator>

namespace nfs::game {

namespace {

constexpr std::uint64_t FNV_OFFSET_BASIS = 14695981039346656037ULL;
constexpr std::uint64_t FNV_PRIME = 1099511628211ULL;

void fnvMix(std::uint64_t& hash, const std::uint8_t* bytes, std::size_t count)
{
    for (std::size_t index = 0; index < count; ++index)
    {
        hash ^= static_cast<std::uint64_t>(bytes[index]);
        hash *= FNV_PRIME;
    }
}

std::optional<std::vector<std::uint8_t>> readBinaryFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return std::nullopt;
    }

    std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    if (file.bad())
    {
        return std::nullopt;
    }
    return bytes;
}

}

std::uint64_t hashTextureRgba(std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba, std::size_t byteCount)
{
    std::uint64_t hash = FNV_OFFSET_BASIS;
    const std::uint8_t dims[8] = {
        static_cast<std::uint8_t>(width & 0xFFu),
        static_cast<std::uint8_t>((width >> 8) & 0xFFu),
        static_cast<std::uint8_t>((width >> 16) & 0xFFu),
        static_cast<std::uint8_t>((width >> 24) & 0xFFu),
        static_cast<std::uint8_t>(height & 0xFFu),
        static_cast<std::uint8_t>((height >> 8) & 0xFFu),
        static_cast<std::uint8_t>((height >> 16) & 0xFFu),
        static_cast<std::uint8_t>((height >> 24) & 0xFFu),
    };
    fnvMix(hash, dims, sizeof(dims));
    if (rgba != nullptr && byteCount > 0)
    {
        fnvMix(hash, rgba, byteCount);
    }
    return hash;
}

std::string formatTextureHash(std::uint64_t hash)
{
    char buffer[17];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(buffer);
}

void TexturePackManager::setRootDirectory(std::filesystem::path root)
{
    m_root = std::move(root);
    clearCache();
}

const std::filesystem::path& TexturePackManager::rootDirectory() const
{
    return m_root;
}

const HdTextureImage* TexturePackManager::findReplacement(std::uint64_t hash)
{
    if (const auto found = m_loaded.find(hash); found != m_loaded.end())
    {
        return &found->second;
    }
    if (m_missing.contains(hash))
    {
        return nullptr;
    }

    const std::filesystem::path candidate = m_root / (formatTextureHash(hash) + ".png");
    std::error_code error;
    if (!std::filesystem::is_regular_file(candidate, error))
    {
        m_missing.insert(hash);
        return nullptr;
    }

    const std::optional<std::vector<std::uint8_t>> fileBytes = readBinaryFile(candidate);
    if (!fileBytes || fileBytes->empty())
    {
        m_missing.insert(hash);
        return nullptr;
    }

    int decodedWidth = 0;
    int decodedHeight = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        fileBytes->data(),
        static_cast<int>(fileBytes->size()),
        &decodedWidth,
        &decodedHeight,
        &channels,
        4);
    if (pixels == nullptr || decodedWidth <= 0 || decodedHeight <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        m_missing.insert(hash);
        return nullptr;
    }

    HdTextureImage image;
    image.width = static_cast<std::uint32_t>(decodedWidth);
    image.height = static_cast<std::uint32_t>(decodedHeight);
    const std::size_t byteCount = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u;
    image.rgba.resize(byteCount);
    std::memcpy(image.rgba.data(), pixels, byteCount);
    stbi_image_free(pixels);

    auto [it, inserted] = m_loaded.emplace(hash, std::move(image));
    (void)inserted;
    return &it->second;
}

bool TexturePackManager::dumpTexture(std::uint64_t hash, std::uint32_t width, std::uint32_t height, const std::uint8_t* rgba)
{
    if (rgba == nullptr || width == 0 || height == 0 || m_dumped.contains(hash))
    {
        return false;
    }

    const std::filesystem::path dumpDir = m_root / "dump";
    std::error_code error;
    std::filesystem::create_directories(dumpDir, error);
    if (error)
    {
        return false;
    }

    const std::filesystem::path outPath = dumpDir / (formatTextureHash(hash) + ".png");
    if (std::filesystem::exists(outPath, error))
    {
        m_dumped.insert(hash);
        return true;
    }

    const std::string outUtf8 = outPath.string();
    const int ok = stbi_write_png(
        outUtf8.c_str(),
        static_cast<int>(width),
        static_cast<int>(height),
        4,
        rgba,
        static_cast<int>(width * 4u));
    if (ok != 0)
    {
        m_dumped.insert(hash);
        return true;
    }
    return false;
}

void TexturePackManager::clearCache()
{
    m_loaded.clear();
    m_missing.clear();
    m_dumped.clear();
}

TexturePackManager& texturePackManager()
{
    static TexturePackManager instance;
    return instance;
}

}
