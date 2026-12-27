/* EA QFS/RefPack decompression, FSH/SHPI texture archive decoding, and NFS2
 * CarMaterials paint-mask extraction adapted from OpenNFS / LibOpenNFS (MIT License). */

#include "remaster/loaders/fsh_loader.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <utility>

namespace nfs::remaster {

namespace {

constexpr std::uint8_t QFS_MAGIC_BYTE0 = 0x10;
constexpr std::uint8_t QFS_MAGIC_BYTE1 = 0xFB;
constexpr std::size_t MAX_DECOMPRESSED_BYTES = 64u * 1024u * 1024u;

struct RgbaColour
{
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
};

std::uint16_t readU16Le(std::span<const std::uint8_t> data, std::size_t offset)
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(data[offset]) |
        (static_cast<std::uint16_t>(data[offset + 1]) << 8));
}

std::int16_t readI16Le(std::span<const std::uint8_t> data, std::size_t offset)
{
    return static_cast<std::int16_t>(readU16Le(data, offset));
}

std::uint32_t readU32Le(std::span<const std::uint8_t> data, std::size_t offset)
{
    return static_cast<std::uint32_t>(data[offset]) |
           (static_cast<std::uint32_t>(data[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(data[offset + 3]) << 24);
}

std::int32_t readI32Le(std::span<const std::uint8_t> data, std::size_t offset)
{
    return static_cast<std::int32_t>(readU32Le(data, offset));
}

std::string normalizeEntryName(const char raw[4])
{
    std::string out;
    out.reserve(4);
    for (int i = 0; i < 4; ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(raw[i]);
        if (ch == 0)
        {
            break;
        }
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    while (!out.empty() && out.back() == ' ')
    {
        out.pop_back();
    }
    return out;
}

bool isBitmapCode(std::uint8_t code)
{
    return code == 0x78 || code == 0x7B || code == 0x7D || code == 0x7E ||
           code == 0x7F || code == 0x6D || code == 0x40 || code == 0x41 || code == 0x79;
}

bool isPaletteCode(std::uint8_t code)
{
    return code == 0x22 || code == 0x23 || code == 0x24 ||
           code == 0x29 || code == 0x2A || code == 0x2D;
}

RgbaColour fromArgb32(std::uint32_t argb)
{
    return {
        static_cast<std::uint8_t>((argb >> 16) & 0xFFu),
        static_cast<std::uint8_t>((argb >> 8) & 0xFFu),
        static_cast<std::uint8_t>(argb & 0xFFu),
        static_cast<std::uint8_t>((argb >> 24) & 0xFFu),
    };
}

RgbaColour fromRgb565(std::uint16_t v)
{
    return {
        static_cast<std::uint8_t>(((v >> 11) & 0x1Fu) << 3),
        static_cast<std::uint8_t>(((v >> 5) & 0x3Fu) << 2),
        static_cast<std::uint8_t>((v & 0x1Fu) << 3),
        255,
    };
}

RgbaColour fromArgb1555(std::uint16_t v)
{
    return {
        static_cast<std::uint8_t>(((v >> 10) & 0x1Fu) << 3),
        static_cast<std::uint8_t>(((v >> 5) & 0x1Fu) << 3),
        static_cast<std::uint8_t>((v & 0x1Fu) << 3),
        static_cast<std::uint8_t>((v & 0x8000u) != 0 ? 255 : 0),
    };
}

RgbaColour fromAbgr1555(std::uint16_t v)
{
    const auto r = static_cast<std::uint8_t>(((v & 0x1Fu) * 255u + 15u) / 31u);
    const auto g = static_cast<std::uint8_t>((((v >> 5) & 0x1Fu) * 255u + 15u) / 31u);
    const auto b = static_cast<std::uint8_t>((((v >> 10) & 0x1Fu) * 255u + 15u) / 31u);
    const std::uint8_t a = ((v & 0x8000u) == 0 && r == 0 && g == 0 && b == 0) ? 0u : 255u;
    return {r, g, b, a};
}

RgbaColour fromArgb4444(std::uint16_t v)
{
    return {
        static_cast<std::uint8_t>(((v >> 8) & 0x0Fu) * 17u),
        static_cast<std::uint8_t>(((v >> 4) & 0x0Fu) * 17u),
        static_cast<std::uint8_t>((v & 0x0Fu) * 17u),
        static_cast<std::uint8_t>(((v >> 12) & 0x0Fu) * 17u),
    };
}

bool parsePaletteEntry(
    std::span<const std::uint8_t> fshData,
    std::size_t offset,
    std::vector<RgbaColour>& outPalette)
{
    if (offset + 16 > fshData.size())
    {
        return false;
    }

    const std::uint8_t code = fshData[offset];
    const std::int16_t width = readI16Le(fshData, offset + 4);
    if (!isPaletteCode(code) || width <= 0 || width > 256)
    {
        return false;
    }

    const std::size_t numColors = static_cast<std::size_t>(width);
    const std::size_t dataOffset = offset + 16;
    outPalette.assign(256, RgbaColour{0, 0, 0, 255});

    switch (code)
    {
    case 0x24: /* RGB24 */
        if (dataOffset + numColors * 3 > fshData.size()) return false;
        for (std::size_t i = 0; i < numColors; ++i)
        {
            outPalette[i] = {fshData[dataOffset + i * 3 + 0], fshData[dataOffset + i * 3 + 1], fshData[dataOffset + i * 3 + 2], 255};
        }
        return true;
    case 0x22: /* DOS 6-bit RGB24 */
        if (dataOffset + numColors * 3 > fshData.size()) return false;
        for (std::size_t i = 0; i < numColors; ++i)
        {
            outPalette[i] = {
                static_cast<std::uint8_t>(fshData[dataOffset + i * 3 + 0] << 2),
                static_cast<std::uint8_t>(fshData[dataOffset + i * 3 + 1] << 2),
                static_cast<std::uint8_t>(fshData[dataOffset + i * 3 + 2] << 2),
                255,
            };
        }
        return true;
    case 0x23: /* PS1 ABGR1555 */
        if (dataOffset + numColors * 2 > fshData.size()) return false;
        for (std::size_t i = 0; i < numColors; ++i)
        {
            outPalette[i] = fromAbgr1555(readU16Le(fshData, dataOffset + i * 2));
        }
        return true;
    case 0x2D: /* ARGB1555 */
        if (dataOffset + numColors * 2 > fshData.size()) return false;
        for (std::size_t i = 0; i < numColors; ++i)
        {
            outPalette[i] = fromArgb1555(readU16Le(fshData, dataOffset + i * 2));
        }
        return true;
    case 0x29: /* RGB565 */
        if (dataOffset + numColors * 2 > fshData.size()) return false;
        for (std::size_t i = 0; i < numColors; ++i)
        {
            outPalette[i] = fromRgb565(readU16Le(fshData, dataOffset + i * 2));
        }
        return true;
    case 0x2A: /* ARGB32 */
        if (dataOffset + numColors * 4 > fshData.size()) return false;
        for (std::size_t i = 0; i < numColors; ++i)
        {
            outPalette[i] = fromArgb32(readU32Le(fshData, dataOffset + i * 4));
        }
        return true;
    default:
        return false;
    }
}

void writePixel(std::vector<std::uint8_t>& rgba, std::size_t idx, RgbaColour c)
{
    rgba[idx * 4 + 0] = c.r;
    rgba[idx * 4 + 1] = c.g;
    rgba[idx * 4 + 2] = c.b;
    rgba[idx * 4 + 3] = c.a;
}

}

const FshTextureImage* FshArchiveData::findByName(std::string_view name) const
{
    std::string lower;
    lower.reserve(name.size());
    for (char ch : name)
    {
        if (ch == '\0')
        {
            break;
        }
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    while (!lower.empty() && lower.back() == ' ')
    {
        lower.pop_back();
    }
    if (const auto it = nameIndex.find(lower); it != nameIndex.end() && it->second < textures.size())
    {
        return &textures[it->second];
    }
    return nullptr;
}

const FshTextureImage* FshArchiveData::findByNumber(std::uint32_t texNumber) const
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04u", texNumber);
    if (const FshTextureImage* found = findByName(buf))
    {
        return found;
    }
    std::snprintf(buf, sizeof(buf), "%u", texNumber);
    if (const FshTextureImage* found = findByName(buf))
    {
        return found;
    }
    if (texNumber < textures.size())
    {
        return &textures[texNumber];
    }
    return nullptr;
}

bool isQfsCompressed(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < 5)
    {
        return false;
    }
    return ((bytes[0] & 0xFEu) == QFS_MAGIC_BYTE0) && (bytes[1] == QFS_MAGIC_BYTE1);
}

std::optional<std::vector<std::uint8_t>> decompressQfs(std::span<const std::uint8_t> input, std::string& error)
{
    if (!isQfsCompressed(input))
    {
        error = "buffer does not start with QFS/RefPack header";
        return std::nullopt;
    }

    const std::size_t outputSize =
        (static_cast<std::size_t>(input[2]) << 16) |
        (static_cast<std::size_t>(input[3]) << 8) |
        static_cast<std::size_t>(input[4]);
    if (outputSize > MAX_DECOMPRESSED_BYTES)
    {
        error = "QFS uncompressed size exceeds safety limit";
        return std::nullopt;
    }

    std::size_t inPos = (input[0] & 0x01u) != 0 ? 8u : 5u;
    if (inPos > input.size())
    {
        error = "QFS header truncated";
        return std::nullopt;
    }

    std::vector<std::uint8_t> output(outputSize);
    std::size_t outPos = 0;

    auto readByte = [&](std::uint8_t& out) -> bool {
        if (inPos >= input.size())
        {
            error = "unexpected end of QFS stream";
            return false;
        }
        out = input[inPos++];
        return true;
    };

    auto copyLiterals = [&](std::size_t length) -> bool {
        if (length > input.size() - inPos || length > outputSize - outPos)
        {
            error = "QFS literal copy out of bounds";
            return false;
        }
        if (length > 0)
        {
            std::memcpy(output.data() + outPos, input.data() + inPos, length);
            inPos += length;
            outPos += length;
        }
        return true;
    };

    for (;;)
    {
        std::uint8_t command = 0;
        if (!readByte(command))
        {
            return std::nullopt;
        }

        if (command >= 0xFCu)
        {
            if (!copyLiterals(command & 3u))
            {
                return std::nullopt;
            }
            if (outPos != outputSize)
            {
                error = "QFS stream ended before declared uncompressed size";
                return std::nullopt;
            }
            break;
        }

        if (command >= 0xE0u)
        {
            const std::size_t literalLen = static_cast<std::size_t>(command & 0x1Fu) * 4u + 4u;
            if (!copyLiterals(literalLen))
            {
                return std::nullopt;
            }
            continue;
        }

        std::uint8_t byte1 = 0;
        if (!readByte(byte1))
        {
            return std::nullopt;
        }

        std::size_t literalLength = 0;
        std::size_t copyLength = 0;
        std::size_t offset = 0;

        if (command < 0x80u)
        {
            literalLength = command & 3u;
            copyLength = static_cast<std::size_t>((command & 0x1Cu) >> 2) + 3u;
            offset = static_cast<std::size_t>(command >> 5) * 256u + byte1 + 1u;
        }
        else
        {
            std::uint8_t byte2 = 0;
            if (!readByte(byte2))
            {
                return std::nullopt;
            }

            if (command < 0xC0u)
            {
                literalLength = byte1 >> 6;
                copyLength = static_cast<std::size_t>(command & 0x3Fu) + 4u;
                offset = static_cast<std::size_t>(byte1 & 0x3Fu) * 256u + byte2 + 1u;
            }
            else
            {
                std::uint8_t byte3 = 0;
                if (!readByte(byte3))
                {
                    return std::nullopt;
                }
                literalLength = command & 3u;
                copyLength = static_cast<std::size_t>((command >> 2) & 3u) * 256u + byte3 + 5u;
                offset = (static_cast<std::size_t>(command & 0x10u) << 12) +
                         static_cast<std::size_t>(byte1) * 256u + byte2 + 1u;
            }
        }

        if (!copyLiterals(literalLength))
        {
            return std::nullopt;
        }

        if (offset == 0 || offset > outPos || copyLength > outputSize - outPos)
        {
            error = "QFS backreference out of bounds";
            return std::nullopt;
        }

        /* Overlapping byte-by-byte copy (LZ77 RLE support). */
        for (std::size_t i = 0; i < copyLength; ++i)
        {
            output[outPos + i] = output[outPos - offset + i];
        }
        outPos += copyLength;
    }

    return output;
}

std::uint8_t nfs2PaintSelector(std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    const unsigned ur = r;
    const unsigned ug = g;
    const unsigned ub = b;
    if (ug > 2u * ur && ug > 2u * ub)
    {
        return NFS2_PRIMARY_PAINT_ALPHA;
    }
    if (ub > 2u * ur && ub > 2u * ug)
    {
        return NFS2_SECONDARY_PAINT_ALPHA;
    }
    return 0;
}

void decodeNfs2CarTexture(FshTextureImage& image)
{
    if (image.width == 0 || image.height == 0 || image.rgba.size() < static_cast<std::size_t>(image.width) * image.height * 4u)
    {
        return;
    }

    if (image.storageRotated)
    {
        const std::vector<std::uint8_t> stored = image.rgba;
        const std::uint32_t oldW = image.width;
        const std::uint32_t oldH = image.height;
        for (std::uint32_t y = 0; y < oldW; ++y)
        {
            for (std::uint32_t x = 0; x < oldH; ++x)
            {
                const std::size_t src = (static_cast<std::size_t>(oldH - 1u - x) * oldW + y) * 4u;
                const std::size_t dst = (static_cast<std::size_t>(y) * oldH + x) * 4u;
                std::memcpy(image.rgba.data() + dst, stored.data() + src, 4u);
            }
        }
        std::swap(image.width, image.height);
        image.storageRotated = false;
    }

    bool sawPaint = false;
    for (std::size_t pixel = 0; pixel + 3 < image.rgba.size(); pixel += 4)
    {
        const std::uint8_t r = image.rgba[pixel + 0];
        const std::uint8_t g = image.rgba[pixel + 1];
        const std::uint8_t b = image.rgba[pixel + 2];
        const std::uint8_t a = image.rgba[pixel + 3];
        if (a == 0)
        {
            continue;
        }
        const std::uint8_t selector = nfs2PaintSelector(r, g, b);
        if (selector == NFS2_PRIMARY_PAINT_ALPHA)
        {
            image.rgba[pixel + 0] = g;
            image.rgba[pixel + 1] = g;
            image.rgba[pixel + 2] = g;
            image.rgba[pixel + 3] = NFS2_PRIMARY_PAINT_ALPHA;
            sawPaint = true;
        }
        else if (selector == NFS2_SECONDARY_PAINT_ALPHA)
        {
            image.rgba[pixel + 0] = b;
            image.rgba[pixel + 1] = b;
            image.rgba[pixel + 2] = b;
            image.rgba[pixel + 3] = NFS2_SECONDARY_PAINT_ALPHA;
            sawPaint = true;
        }
    }
    image.usesPaintMask = sawPaint;
}

std::optional<FshArchiveData> parseFshBuffer(std::span<const std::uint8_t> bytes, std::string& error)
{
    if (bytes.size() < 16)
    {
        error = "FSH/QFS buffer too small";
        return std::nullopt;
    }

    std::vector<std::uint8_t> decompressedStorage;
    std::span<const std::uint8_t> fshData = bytes;
    bool wasCompressed = false;

    if (isQfsCompressed(bytes))
    {
        auto dec = decompressQfs(bytes, error);
        if (!dec)
        {
            return std::nullopt;
        }
        decompressedStorage = std::move(*dec);
        fshData = decompressedStorage;
        wasCompressed = true;
    }

    if (fshData.size() < 16)
    {
        error = "decompressed FSH buffer too small";
        return std::nullopt;
    }

    const bool isShpi = std::memcmp(fshData.data(), "SHPI", 4) == 0;
    const bool isShpp = std::memcmp(fshData.data(), "SHPP", 4) == 0;
    if (!isShpi && !isShpp)
    {
        error = "invalid FSH magic (expected SHPI or SHPP)";
        return std::nullopt;
    }

    const std::int32_t rawNumEntries = readI32Le(fshData, 8);
    if (rawNumEntries < 0 || rawNumEntries > 4096)
    {
        error = "FSH entry count out of bounds";
        return std::nullopt;
    }
    const std::size_t numEntries = static_cast<std::size_t>(rawNumEntries);
    if (16u + numEntries * 8u > fshData.size())
    {
        error = "FSH directory truncated";
        return std::nullopt;
    }

    FshArchiveData archive;
    archive.wasCompressed = wasCompressed;
    archive.directoryId.assign(reinterpret_cast<const char*>(fshData.data() + 12), 4);

    struct DirEntry
    {
        std::string name;
        std::size_t offset = 0;
    };
    std::vector<DirEntry> entries;
    entries.reserve(numEntries);
    for (std::size_t i = 0; i < numEntries; ++i)
    {
        const std::size_t off = 16u + i * 8u;
        const std::int32_t entryOffset = readI32Le(fshData, off + 4);
        if (entryOffset < 16 || static_cast<std::size_t>(entryOffset) >= fshData.size())
        {
            continue;
        }
        DirEntry e;
        e.name = normalizeEntryName(reinterpret_cast<const char*>(fshData.data() + off));
        e.offset = static_cast<std::size_t>(entryOffset);
        entries.push_back(std::move(e));
    }

    /* Pass 1: find global palette (!pal or first standalone palette entry). */
    std::vector<RgbaColour> globalPalette(256, RgbaColour{255, 255, 255, 255});
    bool hasGlobalPalette = false;
    for (const DirEntry& e : entries)
    {
        if (e.name == "!pal")
        {
            hasGlobalPalette = parsePaletteEntry(fshData, e.offset, globalPalette);
            if (hasGlobalPalette)
            {
                break;
            }
        }
    }
    if (!hasGlobalPalette)
    {
        for (const DirEntry& e : entries)
        {
            if (e.offset + 16 <= fshData.size() && isPaletteCode(fshData[e.offset]))
            {
                hasGlobalPalette = parsePaletteEntry(fshData, e.offset, globalPalette);
                if (hasGlobalPalette)
                {
                    break;
                }
            }
        }
    }

    /* Pass 2: decode each bitmap entry into RGBA8888. */
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        const std::size_t offset = entries[i].offset;
        const std::size_t nextOffset = (i + 1 < entries.size() && entries[i + 1].offset > offset)
                                           ? entries[i + 1].offset
                                           : fshData.size();
        if (offset + 16 > fshData.size())
        {
            continue;
        }

        const std::uint32_t entryCodeWord = readU32Le(fshData, offset);
        const std::uint8_t rawCode = static_cast<std::uint8_t>(entryCodeWord & 0xFFu);
        const std::uint8_t formatCode = rawCode & 0x7Fu;
        const bool entryCompressed = (rawCode & 0x80u) != 0;
        const std::int32_t nextAttachRel = static_cast<std::int32_t>(entryCodeWord) >> 8;

        if (!isBitmapCode(formatCode))
        {
            continue;
        }

        const std::int16_t rawW = readI16Le(fshData, offset + 4);
        const std::int16_t rawH = readI16Le(fshData, offset + 6);
        const std::int16_t misc2 = readI16Le(fshData, offset + 12);
        if (rawW <= 0 || rawH <= 0 || rawW > 2048 || rawH > 2048)
        {
            continue;
        }

        /* Check attached local palette if present in the attachment chain. */
        std::vector<RgbaColour> localPalette;
        const std::vector<RgbaColour>* activePalette = &globalPalette;
        if (nextAttachRel > 0)
        {
            std::size_t attachOff = offset;
            std::int32_t step = nextAttachRel;
            for (int depth = 0; depth < 8 && step > 0; ++depth)
            {
                if (static_cast<std::size_t>(step) > nextOffset - attachOff)
                {
                    break;
                }
                attachOff += static_cast<std::size_t>(step);
                if (attachOff + 16 > fshData.size())
                {
                    break;
                }
                if (isPaletteCode(fshData[attachOff]))
                {
                    if (parsePaletteEntry(fshData, attachOff, localPalette))
                    {
                        activePalette = &localPalette;
                    }
                    break;
                }
                const std::uint32_t nextWord = readU32Le(fshData, attachOff);
                step = static_cast<std::int32_t>(nextWord) >> 8;
            }
        }

        const std::size_t width = static_cast<std::size_t>(rawW);
        const std::size_t height = static_cast<std::size_t>(rawH);
        const std::size_t pixelDataOffset = offset + 16u;
        const std::size_t availableBytes = nextOffset > pixelDataOffset ? nextOffset - pixelDataOffset : 0u;

        std::vector<std::uint8_t> entryDecompressed;
        std::span<const std::uint8_t> rawPixels = fshData.subspan(pixelDataOffset, availableBytes);
        if (entryCompressed)
        {
            const std::size_t compSize = nextAttachRel > 16 ? static_cast<std::size_t>(nextAttachRel - 16) : availableBytes;
            std::string entryErr;
            auto dec = decompressQfs(fshData.subspan(pixelDataOffset, std::min(compSize, availableBytes)), entryErr);
            if (!dec)
            {
                continue;
            }
            entryDecompressed = std::move(*dec);
            rawPixels = entryDecompressed;
        }

        FshTextureImage img;
        img.name = entries[i].name;
        img.width = static_cast<std::uint32_t>(width);
        img.height = static_cast<std::uint32_t>(height);
        img.storageRotated = isShpp && ((misc2 & 0x4000) != 0);
        img.rgba.assign(width * height * 4u, 0u);

        bool decoded = false;
        switch (formatCode)
        {
        case 0x7B: /* Indexed8Bit */
        {
            if (rawPixels.size() >= width * height)
            {
                for (std::size_t p = 0; p < width * height; ++p)
                {
                    const std::uint8_t idx = rawPixels[p];
                    RgbaColour c = (*activePalette)[idx];
                    /* Index 255 (or pure magenta key 255,0,255) is transparent cutout in NFS2 PC. */
                    if (idx == 0xFFu || (c.r == 255 && c.g == 0 && c.b == 255))
                    {
                        c.a = 0;
                    }
                    writePixel(img.rgba, p, c);
                }
                decoded = true;
            }
            break;
        }
        case 0x41: /* Indexed8BitPSH */
        {
            const std::size_t rowBytes = ((width + 1u) / 2u) * 2u;
            if (rawPixels.size() >= rowBytes * height)
            {
                for (std::size_t y = 0; y < height; ++y)
                {
                    for (std::size_t x = 0; x < width; ++x)
                    {
                        writePixel(img.rgba, y * width + x, (*activePalette)[rawPixels[y * rowBytes + x]]);
                    }
                }
                decoded = true;
            }
            break;
        }
        case 0x40: /* Indexed4Bit */
        {
            const std::size_t rowBytes = ((width + 3u) / 4u) * 2u;
            if (rawPixels.size() >= rowBytes * height)
            {
                for (std::size_t y = 0; y < height; ++y)
                {
                    for (std::size_t x = 0; x < width; ++x)
                    {
                        const std::uint8_t packed = rawPixels[y * rowBytes + (x / 2u)];
                        const std::uint8_t idx = (x & 1u) == 0 ? (packed & 0x0Fu) : (packed >> 4);
                        writePixel(img.rgba, y * width + x, (*activePalette)[idx]);
                    }
                }
                decoded = true;
            }
            break;
        }
        case 0x7D: /* ARGB32 */
        {
            if (rawPixels.size() >= width * height * 4u)
            {
                for (std::size_t p = 0; p < width * height; ++p)
                {
                    writePixel(img.rgba, p, fromArgb32(readU32Le(rawPixels, p * 4u)));
                }
                decoded = true;
            }
            break;
        }
        case 0x7F: /* RGB24 (BGR order on disk in EA FSH) */
        {
            if (rawPixels.size() >= width * height * 3u)
            {
                for (std::size_t p = 0; p < width * height; ++p)
                {
                    writePixel(img.rgba, p, {rawPixels[p * 3u + 2], rawPixels[p * 3u + 1], rawPixels[p * 3u + 0], 255});
                }
                decoded = true;
            }
            break;
        }
        case 0x78: /* RGB565 */
        {
            if (rawPixels.size() >= width * height * 2u)
            {
                for (std::size_t p = 0; p < width * height; ++p)
                {
                    writePixel(img.rgba, p, fromRgb565(readU16Le(rawPixels, p * 2u)));
                }
                decoded = true;
            }
            break;
        }
        case 0x7E: /* ARGB1555 */
        {
            if (rawPixels.size() >= width * height * 2u)
            {
                for (std::size_t p = 0; p < width * height; ++p)
                {
                    writePixel(img.rgba, p, fromArgb1555(readU16Le(rawPixels, p * 2u)));
                }
                decoded = true;
            }
            break;
        }
        case 0x79: /* ABGR1555 */
        {
            if (rawPixels.size() >= width * height * 2u)
            {
                for (std::size_t p = 0; p < width * height; ++p)
                {
                    writePixel(img.rgba, p, fromAbgr1555(readU16Le(rawPixels, p * 2u)));
                }
                decoded = true;
            }
            break;
        }
        case 0x6D: /* ARGB4444 */
        {
            if (rawPixels.size() >= width * height * 2u)
            {
                for (std::size_t p = 0; p < width * height; ++p)
                {
                    writePixel(img.rgba, p, fromArgb4444(readU16Le(rawPixels, p * 2u)));
                }
                decoded = true;
            }
            break;
        }
        default:
            break;
        }

        if (decoded)
        {
            archive.nameIndex[img.name] = archive.textures.size();
            archive.textures.push_back(std::move(img));
        }
    }

    if (archive.textures.empty())
    {
        error = "FSH archive contained no decodable bitmap textures";
        return std::nullopt;
    }

    return archive;
}

std::optional<FshArchiveData> loadFshFile(const std::filesystem::path& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        error = "cannot open FSH/QFS file: " + path.string();
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    if (file.bad())
    {
        error = "failed reading FSH/QFS file: " + path.string();
        return std::nullopt;
    }
    return parseFshBuffer(bytes, error);
}

}
