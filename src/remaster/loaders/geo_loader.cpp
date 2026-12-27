/* NFS II / NFS II SE PC .geo car model loader with authentic 140-byte header,
 * odd-vertex padding, 32-part table, and companion QFS/FSH CarMaterials texture
 * attachment adapted from OpenNFS / LibOpenNFS (MIT License). */

#include "remaster/loaders/geo_loader.hpp"

#include "remaster/geometry_utils.hpp"
#include "win32/path.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numbers>
#include <unordered_map>

namespace nfs::remaster {

namespace {

constexpr std::array<std::string_view, 32> PC_GEO_PART_NAMES = {{
    "High Additional Body Part",
    "High Main Body Part",
    "High Ground Part",
    "High Front Part",
    "High Back Part",
    "High Left Side Part",
    "High Right Side Part",
    "High Additional Left Side Part",
    "High Additional Right Side Part",
    "High Spoiler Part",
    "High Additional Part",
    "High Backlights",
    "High Front Right Wheel",
    "High Front Right Wheel Part",
    "High Front Left Wheel",
    "High Front Left Wheel Part",
    "High Rear Right Wheel",
    "High Rear Right Wheel Part",
    "High Rear Left Wheel",
    "High Rear Left Wheel Part",
    "Medium Additional Body Part",
    "Medium Main Body Part",
    "Medium Ground Part",
    "Low Wheel Part",
    "Low Main Part",
    "Low Side Part",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
}};

std::uint16_t readU16Le(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset]) |
        (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::int16_t readI16Le(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    return static_cast<std::int16_t>(readU16Le(bytes, offset));
}

std::uint32_t readU32Le(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::int32_t readI32Le(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    return static_cast<std::int32_t>(readU32Le(bytes, offset));
}

std::uint64_t readU64Le(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    const std::uint64_t lo = readU32Le(bytes, offset);
    const std::uint64_t hi = readU32Le(bytes, offset + 4);
    return lo | (hi << 32);
}

bool hasAuthenticPcBlockHeader(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    /* PC::BLOCK_HEADER: padding[3] at offset +28..+52 is always {0, 1, 1}. */
    if (offset + 52 > bytes.size())
    {
        return false;
    }
    return readU64Le(bytes, offset + 28) == 0u &&
           readU64Le(bytes, offset + 36) == 1u &&
           readU64Le(bytes, offset + 44) == 1u;
}

bool isPcWheelPart(std::uint32_t partIndex)
{
    return partIndex >= 12 && partIndex <= 19;
}

bool isPcFrontWheelPart(std::uint32_t partIndex)
{
    return partIndex >= 12 && partIndex <= 15;
}

bool isLegacySyntheticWheelPart(std::uint32_t partIndex)
{
    return partIndex >= 22 && partIndex <= 25;
}

std::string cleanTexName(const std::uint8_t raw[4])
{
    std::string out;
    out.reserve(4);
    for (int i = 0; i < 4; ++i)
    {
        if (raw[i] == 0)
        {
            break;
        }
        out.push_back(static_cast<char>(std::tolower(raw[i])));
    }
    while (!out.empty() && out.back() == ' ')
    {
        out.pop_back();
    }
    return out;
}

MaterialTag classifyPartMaterial(std::uint32_t partIndex, bool authenticPc, std::uint32_t polyFlags, const std::string& texName)
{
    if (authenticPc)
    {
        if (isPcWheelPart(partIndex))
        {
            return MaterialTag::Rubber;
        }
        if (partIndex == 11)
        {
            return MaterialTag::Taillight;
        }
    }
    else if (isLegacySyntheticWheelPart(partIndex))
    {
        return MaterialTag::Rubber;
    }

    if ((polyFlags & 0x08u) != 0 || texName.find("gl") != std::string::npos || texName.find("win") != std::string::npos)
    {
        return MaterialTag::Glass;
    }
    if (texName.find("hl") != std::string::npos || texName.find("fr") != std::string::npos)
    {
        return MaterialTag::Headlight;
    }
    if (texName.find("tl") != std::string::npos || texName.find("bk") != std::string::npos)
    {
        return MaterialTag::Taillight;
    }
    return MaterialTag::CarPaint;
}

void appendBox(SubMesh& sub, const Vec3& center, const Vec3& halfSize)
{
    const std::uint32_t base = static_cast<std::uint32_t>(sub.vertices.size());
    const float x0 = center.x - halfSize.x;
    const float x1 = center.x + halfSize.x;
    const float y0 = center.y - halfSize.y;
    const float y1 = center.y + halfSize.y;
    const float z0 = center.z - halfSize.z;
    const float z1 = center.z + halfSize.z;

    const std::array<Vec3, 8> corners = {{
        {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
        {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
    }};
    const std::array<std::array<std::uint32_t, 4>, 6> faces = {{
        {4, 5, 6, 7}, /* +Z front */
        {1, 0, 3, 2}, /* -Z back */
        {5, 1, 2, 6}, /* +X right */
        {0, 4, 7, 3}, /* -X left */
        {7, 6, 2, 3}, /* +Y top */
        {0, 1, 5, 4}, /* -Y bottom */
    }};
    const std::array<Vec2, 4> uvs = {{{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}}};

    std::uint32_t vtxCursor = base;
    for (const auto& face : faces)
    {
        for (std::size_t c = 0; c < 4; ++c)
        {
            PbrVertex v;
            v.position = corners[face[c]];
            v.uv = uvs[c];
            v.color = sub.material.baseColor;
            sub.vertices.push_back(v);
        }
        sub.indices.push_back(vtxCursor + 0);
        sub.indices.push_back(vtxCursor + 1);
        sub.indices.push_back(vtxCursor + 2);
        sub.indices.push_back(vtxCursor + 0);
        sub.indices.push_back(vtxCursor + 2);
        sub.indices.push_back(vtxCursor + 3);
        vtxCursor += 4;
    }
}

void appendWheelCylinder(SubMesh& sub, const Vec3& center, float radius, float width, int segments)
{
    const float halfW = width * 0.5F;
    const std::uint32_t base = static_cast<std::uint32_t>(sub.vertices.size());
    for (int i = 0; i <= segments; ++i)
    {
        const float angle = (static_cast<float>(i) / static_cast<float>(segments)) * 2.0F * std::numbers::pi_v<float>;
        const float cy = std::cos(angle) * radius;
        const float cz = std::sin(angle) * radius;
        const float u = static_cast<float>(i) / static_cast<float>(segments);

        PbrVertex leftV;
        leftV.position = {center.x - halfW, center.y + cy, center.z + cz};
        leftV.uv = {u, 0.0F};
        leftV.color = sub.material.baseColor;
        sub.vertices.push_back(leftV);

        PbrVertex rightV;
        rightV.position = {center.x + halfW, center.y + cy, center.z + cz};
        rightV.uv = {u, 1.0F};
        rightV.color = sub.material.baseColor;
        sub.vertices.push_back(rightV);
    }

    for (int i = 0; i < segments; ++i)
    {
        const std::uint32_t i0 = base + static_cast<std::uint32_t>(i * 2);
        const std::uint32_t i1 = i0 + 1;
        const std::uint32_t i2 = i0 + 2;
        const std::uint32_t i3 = i0 + 3;
        sub.indices.push_back(i0);
        sub.indices.push_back(i2);
        sub.indices.push_back(i1);
        sub.indices.push_back(i1);
        sub.indices.push_back(i2);
        sub.indices.push_back(i3);
    }
}

}

std::optional<MeshAsset> parseGeoCarBuffer(
    std::span<const std::uint8_t> bytes,
    std::string_view assetId,
    const FshArchiveData* textureArchive,
    std::string& error)
{
    /* Authentic NFS II / NFS II SE PC .geo header is 140 bytes (4B padding +
     * 32x4B pointer table + 8B zero), followed by up to 32 PC::BLOCK_HEADER
     * blocks (52B each, ending with padding = {0, 1, 1}). Also retains
     * compatibility with legacy 128-byte synthetic test buffers. */
    constexpr std::size_t AUTHENTIC_PC_HEADER_SIZE = 140;
    constexpr std::size_t LEGACY_HEADER_SIZE = 128;
    constexpr std::size_t GEO_PART_HEADER_SIZE = 52;
    constexpr std::size_t GEO_VERTEX_SIZE = 6;   /* 3x int16 (8.8 fixed-point metres) */
    constexpr std::size_t GEO_POLYGON_SIZE = 12; /* 4B texMapType + 4B indices + 4B texName */
    constexpr std::uint32_t MAX_PARTS = 32;
    constexpr float VERTEX_METRES = 1.0F / 256.0F;
    constexpr float POSITION_METRES = 1.0F / 65536.0F;

    if (bytes.size() < LEGACY_HEADER_SIZE + GEO_PART_HEADER_SIZE)
    {
        error = "geo buffer too small for header";
        return std::nullopt;
    }

    const bool authenticPc = hasAuthenticPcBlockHeader(bytes, AUTHENTIC_PC_HEADER_SIZE);
    std::size_t offset = authenticPc ? AUTHENTIC_PC_HEADER_SIZE : LEGACY_HEADER_SIZE;

    MeshAsset asset;
    asset.id = std::string(assetId);

    for (std::uint32_t partIndex = 0; partIndex < MAX_PARTS; ++partIndex)
    {
        if (offset + GEO_PART_HEADER_SIZE > bytes.size())
        {
            break;
        }
        if (authenticPc && !hasAuthenticPcBlockHeader(bytes, offset))
        {
            break;
        }

        const std::uint32_t numVertices = readU32Le(bytes, offset + 0);
        const std::uint32_t numPolygons = readU32Le(bytes, offset + 4);
        const float posX = static_cast<float>(readI32Le(bytes, offset + 8)) * POSITION_METRES;
        const float posY = static_cast<float>(readI32Le(bytes, offset + 12)) * POSITION_METRES;
        const float posZ = static_cast<float>(readI32Le(bytes, offset + 16)) * POSITION_METRES;
        offset += GEO_PART_HEADER_SIZE;

        if (numVertices == 0 && numPolygons == 0)
        {
            continue;
        }
        if (numVertices > 4096 || numPolygons > 65536)
        {
            error = "geo part vertex/polygon count out of sane bounds";
            return std::nullopt;
        }

        /* Authentic NFS2 PC .geo pads odd vertex tables by one 6-byte record. */
        const std::uint32_t storedVertices = authenticPc ? (numVertices + (numVertices & 1u)) : numVertices;
        const std::size_t vertexBytes = static_cast<std::size_t>(storedVertices) * GEO_VERTEX_SIZE;
        const std::size_t polyBytes = static_cast<std::size_t>(numPolygons) * GEO_POLYGON_SIZE;
        if (offset + vertexBytes + polyBytes > bytes.size())
        {
            error = "geo buffer truncated inside part data";
            return std::nullopt;
        }

        /* Skip Med/Low LOD parts (20..31) on authentic PC GEO so high-detail
         * geometry (0..19) is not overdrawn by lower-detail LOD duplicates. */
        if (authenticPc && partIndex >= 20)
        {
            offset += vertexBytes + polyBytes;
            continue;
        }

        std::vector<Vec3> partPositions(numVertices);
        for (std::uint32_t v = 0; v < numVertices; ++v)
        {
            const std::size_t vo = offset + static_cast<std::size_t>(v) * GEO_VERTEX_SIZE;
            partPositions[v] = {
                static_cast<float>(readI16Le(bytes, vo + 0)) * VERTEX_METRES + posX,
                static_cast<float>(readI16Le(bytes, vo + 2)) * VERTEX_METRES + posY,
                static_cast<float>(readI16Le(bytes, vo + 4)) * VERTEX_METRES + posZ,
            };
        }
        offset += vertexBytes;

        /* Group polygons inside each part by texture name so every texture
         * group binds its own QFS/FSH texture and PBR material cleanly. */
        std::unordered_map<std::string, std::size_t> groupIndexByKey;
        std::vector<SubMesh> partSubMeshes;

        for (std::uint32_t p = 0; p < numPolygons; ++p)
        {
            const std::size_t po = offset + static_cast<std::size_t>(p) * GEO_POLYGON_SIZE;
            const std::uint32_t mappingFlags = readU32Le(bytes, po + 0);
            const std::uint8_t v0 = bytes[po + 4];
            const std::uint8_t v1 = bytes[po + 5];
            const std::uint8_t v2 = bytes[po + 6];
            const std::uint8_t v3 = bytes[po + 7];
            const std::string texName = cleanTexName(bytes.data() + po + 8);

            if (v0 >= numVertices || v1 >= numVertices || v2 >= numVertices)
            {
                continue;
            }

            const MaterialTag tag = classifyPartMaterial(partIndex, authenticPc, mappingFlags, texName);
            const std::string groupKey = texName + "#" + std::to_string(static_cast<int>(tag));

            std::size_t groupIdx = 0;
            if (const auto it = groupIndexByKey.find(groupKey); it != groupIndexByKey.end())
            {
                groupIdx = it->second;
            }
            else
            {
                groupIdx = partSubMeshes.size();
                groupIndexByKey[groupKey] = groupIdx;

                SubMesh sub;
                sub.name = (authenticPc && partIndex < PC_GEO_PART_NAMES.size())
                               ? std::string(PC_GEO_PART_NAMES[partIndex])
                               : ("part_" + std::to_string(partIndex));
                sub.isWheel = authenticPc ? isPcWheelPart(partIndex) : isLegacySyntheticWheelPart(partIndex);
                sub.isFrontWheel = authenticPc ? isPcFrontWheelPart(partIndex) : (partIndex == 22 || partIndex == 23);
                sub.pivot = {posX, posY, posZ};
                sub.material = defaultMaterialForTag(tag);
                sub.material.textureName = texName;
                sub.material.doubleSided = (mappingFlags & 0x04u) != 0;

                if (textureArchive != nullptr && !texName.empty())
                {
                    if (const FshTextureImage* tex = textureArchive->findByName(texName))
                    {
                        sub.material.albedoTexture.width = tex->width;
                        sub.material.albedoTexture.height = tex->height;
                        sub.material.albedoTexture.rgba = tex->rgba;
                        sub.material.usesNfs2PaintMask = tex->usesPaintMask;
                    }
                }
                partSubMeshes.push_back(std::move(sub));
            }

            SubMesh& sub = partSubMeshes[groupIdx];
            const bool isQuad = (mappingFlags & 0x01u) == 0 && v3 < numVertices && v3 != v2;
            const std::uint32_t base = static_cast<std::uint32_t>(sub.vertices.size());

            /* Respect EA NFS2 UV flip flags (bits 2 and 3 in texMapType). */
            const bool flipU = (mappingFlags & 0x04u) != 0;
            const bool flipV = (mappingFlags & 0x08u) != 0;
            const float u0 = flipU ? 1.0F : 0.0F;
            const float u1 = flipU ? 0.0F : 1.0F;
            const float vTex0 = flipV ? 1.0F : 0.0F;
            const float vTex1 = flipV ? 0.0F : 1.0F;

            PbrVertex pv0;
            pv0.position = partPositions[v0];
            pv0.uv = {u0, vTex0};
            PbrVertex pv1;
            pv1.position = partPositions[v1];
            pv1.uv = {u1, vTex0};
            PbrVertex pv2;
            pv2.position = partPositions[v2];
            pv2.uv = {u1, vTex1};

            sub.vertices.push_back(pv0);
            sub.vertices.push_back(pv1);
            sub.vertices.push_back(pv2);

            sub.indices.push_back(base + 0);
            sub.indices.push_back(base + 1);
            sub.indices.push_back(base + 2);

            if (isQuad)
            {
                PbrVertex pv3;
                pv3.position = partPositions[v3];
                pv3.uv = {u0, vTex1};
                sub.vertices.push_back(pv3);
                sub.indices.push_back(base + 0);
                sub.indices.push_back(base + 2);
                sub.indices.push_back(base + 3);
            }
        }
        offset += polyBytes;

        for (SubMesh& sub : partSubMeshes)
        {
            if (!sub.indices.empty())
            {
                asset.subMeshes.push_back(std::move(sub));
            }
        }
    }

    if (asset.subMeshes.empty())
    {
        error = "geo buffer contained no valid geometry parts";
        return std::nullopt;
    }

    finalizeMeshAsset(asset, 45.0F);
    return asset;
}

std::optional<MeshAsset> parseGeoCarBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error)
{
    return parseGeoCarBuffer(bytes, assetId, nullptr, error);
}

std::optional<MeshAsset> loadGeoCarFile(const std::filesystem::path& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        error = "cannot open geo file: " + path.string();
        return std::nullopt;
    }

    std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    if (file.bad())
    {
        error = "failed reading geo file: " + path.string();
        return std::nullopt;
    }

    /* Automatically locate and decode companion .qfs / .fsh car texture archive. */
    std::optional<FshArchiveData> carTextures;
    std::error_code ec;
    const std::filesystem::path parent = path.parent_path();
    const std::string stem = path.stem().string();
    for (const char* ext : {".qfs", ".fsh", ".QFS", ".FSH"})
    {
        const std::filesystem::path candidate = nfs::win32::resolvePath(parent / (stem + ext));
        if (std::filesystem::is_regular_file(candidate, ec))
        {
            std::string texError;
            if (auto archive = loadFshFile(candidate, texError))
            {
                for (FshTextureImage& tex : archive->textures)
                {
                    decodeNfs2CarTexture(tex);
                }
                carTextures = std::move(*archive);
                break;
            }
        }
    }

    return parseGeoCarBuffer(bytes, stem, carTextures ? &(*carTextures) : nullptr, error);
}

MeshAsset buildFallbackSportsCarMesh(std::string_view assetId)
{
    MeshAsset asset;
    asset.id = std::string(assetId);

    /* Main sculpted chassis (metallic clearcoat car paint). */
    SubMesh body;
    body.name = "chassis";
    body.material = defaultMaterialForTag(MaterialTag::CarPaint);
    appendBox(body, {0.0F, 0.52F, 0.0F}, {0.95F, 0.28F, 2.20F});
    appendBox(body, {0.0F, 0.92F, -0.15F}, {0.72F, 0.22F, 0.95F});
    asset.subMeshes.push_back(std::move(body));

    /* Windshield & cabin glass. */
    SubMesh glass;
    glass.name = "cabin_glass";
    glass.material = defaultMaterialForTag(MaterialTag::Glass);
    appendBox(glass, {0.0F, 0.94F, 0.55F}, {0.68F, 0.16F, 0.30F});
    asset.subMeshes.push_back(std::move(glass));

    /* Headlights (emissive). */
    SubMesh headlights;
    headlights.name = "headlights";
    headlights.material = defaultMaterialForTag(MaterialTag::Headlight);
    appendBox(headlights, {-0.62F, 0.58F, 2.21F}, {0.20F, 0.08F, 0.04F});
    appendBox(headlights, {+0.62F, 0.58F, 2.21F}, {0.20F, 0.08F, 0.04F});
    asset.subMeshes.push_back(std::move(headlights));

    /* Taillights (emissive). */
    SubMesh taillights;
    taillights.name = "taillights";
    taillights.material = defaultMaterialForTag(MaterialTag::Taillight);
    appendBox(taillights, {-0.62F, 0.62F, -2.21F}, {0.24F, 0.08F, 0.04F});
    appendBox(taillights, {+0.62F, 0.62F, -2.21F}, {0.24F, 0.08F, 0.04F});
    asset.subMeshes.push_back(std::move(taillights));

    /* Four wheels (rubber). */
    const std::array<Vec3, 4> wheelCenters = {{
        {-0.96F, 0.34F, +1.35F},
        {+0.96F, 0.34F, +1.35F},
        {-0.96F, 0.34F, -1.35F},
        {+0.96F, 0.34F, -1.35F},
    }};
    for (std::size_t i = 0; i < wheelCenters.size(); ++i)
    {
        SubMesh wheel;
        wheel.name = "wheel_" + std::to_string(i);
        wheel.material = defaultMaterialForTag(MaterialTag::Rubber);
        wheel.isWheel = true;
        wheel.isFrontWheel = i < 2;
        wheel.pivot = wheelCenters[i];
        appendWheelCylinder(wheel, wheelCenters[i], 0.34F, 0.28F, 16);
        asset.subMeshes.push_back(std::move(wheel));
    }

    finalizeMeshAsset(asset, 45.0F);
    return asset;
}

}
