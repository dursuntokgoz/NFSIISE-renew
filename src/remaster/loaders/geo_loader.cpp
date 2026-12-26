#include "remaster/loaders/geo_loader.hpp"

#include "remaster/geometry_utils.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numbers>

namespace nfs::remaster {

namespace {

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

bool isWheelPart(std::uint32_t partIndex)
{
    /* In NFS II SE .geo files, parts 22..25 (0x16..0x19) are the 4 high-detail wheels. */
    return partIndex >= 22 && partIndex <= 25;
}

bool isFrontWheelPart(std::uint32_t partIndex)
{
    return partIndex == 22 || partIndex == 23;
}

MaterialTag classifyPartMaterial(std::uint32_t partIndex, std::uint32_t polyFlags, const std::string& texName)
{
    if (isWheelPart(partIndex))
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

std::optional<MeshAsset> parseGeoCarBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error)
{
    /* NFS II / NFS II SE .geo header: 128 bytes (padding/scale/unknown table). */
    constexpr std::size_t GEO_HEADER_SIZE = 128;
    constexpr std::size_t GEO_PART_HEADER_SIZE = 52;
    constexpr std::size_t GEO_VERTEX_SIZE = 6;   /* 3x int16 */
    constexpr std::size_t GEO_POLYGON_SIZE = 12; /* 4B mapping/flags + 4B indices + 4B texName */
    constexpr std::uint32_t MAX_PARTS = 32;
    constexpr float GEO_SCALE = 1.0F / 256.0F;

    if (bytes.size() < GEO_HEADER_SIZE + GEO_PART_HEADER_SIZE)
    {
        error = "geo buffer too small for header";
        return std::nullopt;
    }

    MeshAsset asset;
    asset.id = std::string(assetId);

    std::size_t offset = GEO_HEADER_SIZE;
    for (std::uint32_t partIndex = 0; partIndex < MAX_PARTS; ++partIndex)
    {
        if (offset + GEO_PART_HEADER_SIZE > bytes.size())
        {
            break;
        }

        const std::uint32_t numVertices = readU32Le(bytes, offset + 0);
        const std::uint32_t numPolygons = readU32Le(bytes, offset + 4);
        const float posX = static_cast<float>(readI32Le(bytes, offset + 8)) / 65536.0F;
        const float posY = static_cast<float>(readI32Le(bytes, offset + 12)) / 65536.0F;
        const float posZ = static_cast<float>(readI32Le(bytes, offset + 16)) / 65536.0F;
        offset += GEO_PART_HEADER_SIZE;

        if (numVertices == 0 && numPolygons == 0)
        {
            continue;
        }
        if (numVertices > 4096 || numPolygons > 4096)
        {
            error = "geo part vertex/polygon count out of sane bounds";
            return std::nullopt;
        }

        const std::size_t vertexBytes = static_cast<std::size_t>(numVertices) * GEO_VERTEX_SIZE;
        const std::size_t polyBytes = static_cast<std::size_t>(numPolygons) * GEO_POLYGON_SIZE;
        if (offset + vertexBytes + polyBytes > bytes.size())
        {
            error = "geo buffer truncated inside part data";
            return std::nullopt;
        }

        std::vector<Vec3> partPositions(numVertices);
        for (std::uint32_t v = 0; v < numVertices; ++v)
        {
            const std::size_t vo = offset + static_cast<std::size_t>(v) * GEO_VERTEX_SIZE;
            partPositions[v] = {
                static_cast<float>(readI16Le(bytes, vo + 0)) * GEO_SCALE + posX,
                static_cast<float>(readI16Le(bytes, vo + 2)) * GEO_SCALE + posY,
                static_cast<float>(readI16Le(bytes, vo + 4)) * GEO_SCALE + posZ,
            };
        }
        offset += vertexBytes;

        SubMesh sub;
        sub.name = "part_" + std::to_string(partIndex);
        sub.isWheel = isWheelPart(partIndex);
        sub.isFrontWheel = isFrontWheelPart(partIndex);
        sub.pivot = {posX, posY, posZ};

        std::uint32_t firstFlags = 0;
        std::string firstTex;

        for (std::uint32_t p = 0; p < numPolygons; ++p)
        {
            const std::size_t po = offset + static_cast<std::size_t>(p) * GEO_POLYGON_SIZE;
            const std::uint32_t mappingFlags = readU32Le(bytes, po + 0);
            const std::uint8_t v0 = bytes[po + 4];
            const std::uint8_t v1 = bytes[po + 5];
            const std::uint8_t v2 = bytes[po + 6];
            const std::uint8_t v3 = bytes[po + 7];

            char texChars[5] = {
                static_cast<char>(bytes[po + 8]),
                static_cast<char>(bytes[po + 9]),
                static_cast<char>(bytes[po + 10]),
                static_cast<char>(bytes[po + 11]),
                '\0',
            };
            if (p == 0)
            {
                firstFlags = mappingFlags;
                firstTex = std::string(texChars);
            }

            if (v0 >= numVertices || v1 >= numVertices || v2 >= numVertices)
            {
                continue;
            }

            const bool isQuad = (mappingFlags & 0x01u) == 0 && v3 < numVertices && v3 != v2;
            const std::uint32_t base = static_cast<std::uint32_t>(sub.vertices.size());

            PbrVertex pv0;
            pv0.position = partPositions[v0];
            pv0.uv = {0.0F, 0.0F};
            PbrVertex pv1;
            pv1.position = partPositions[v1];
            pv1.uv = {1.0F, 0.0F};
            PbrVertex pv2;
            pv2.position = partPositions[v2];
            pv2.uv = {1.0F, 1.0F};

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
                pv3.uv = {0.0F, 1.0F};
                sub.vertices.push_back(pv3);
                sub.indices.push_back(base + 0);
                sub.indices.push_back(base + 2);
                sub.indices.push_back(base + 3);
            }
        }
        offset += polyBytes;

        if (!sub.indices.empty())
        {
            sub.material = defaultMaterialForTag(classifyPartMaterial(partIndex, firstFlags, firstTex));
            sub.material.textureName = firstTex;
            sub.material.doubleSided = (firstFlags & 0x04u) != 0;
            asset.subMeshes.push_back(std::move(sub));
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

    return parseGeoCarBuffer(bytes, path.stem().string(), error);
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
