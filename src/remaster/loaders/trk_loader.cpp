/* NFS II / NFS II SE PC .trk ("TRAC") and .col ("COLL" v11) track & roadside
 * structure parser + UV alignment table adapted from OpenNFS / LibOpenNFS (MIT License). */

#include "remaster/loaders/trk_loader.hpp"

#include "remaster/geometry_utils.hpp"
#include "win32/path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numbers>
#include <unordered_map>

namespace nfs::remaster {

namespace {

constexpr float POSITION_METRES = 1.0F / 65536.0F;
constexpr float VERTEX_METRES = 1.0F / 256.0F;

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

Vec3 readTrackCoord(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    /* LibOpenNFS::NFS2::TRACK_SCALE_FACTOR = (-1/65536, +1/65536, +1/65536). */
    return {
        -static_cast<float>(readI32Le(bytes, offset + 0)) * POSITION_METRES,
        +static_cast<float>(readI32Le(bytes, offset + 4)) * POSITION_METRES,
        +static_cast<float>(readI32Le(bytes, offset + 8)) * POSITION_METRES,
    };
}

Vec3 readLocalVert(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    return {
        -static_cast<float>(readI16Le(bytes, offset + 0)) * VERTEX_METRES,
        +static_cast<float>(readI16Le(bytes, offset + 2)) * VERTEX_METRES,
        +static_cast<float>(readI16Le(bytes, offset + 4)) * VERTEX_METRES,
    };
}

struct RawStructure
{
    std::vector<Vec3> vertices;
    struct Poly
    {
        std::int16_t texture = 0;
        std::uint8_t v[4] = {};
    };
    std::vector<Poly> polygons;
};

bool parseStructureBlock(std::span<const std::uint8_t> bytes, std::size_t& cursor, RawStructure& out)
{
    if (cursor + 8 > bytes.size())
    {
        return false;
    }
    const std::size_t start = cursor;
    const std::uint32_t recSize = readU32Le(bytes, cursor + 0);
    const std::uint16_t nVerts = readU16Le(bytes, cursor + 4);
    const std::uint16_t nPoly = readU16Le(bytes, cursor + 6);
    if (recSize < 8 || start + recSize > bytes.size() || nVerts > 4096 || nPoly > 4096)
    {
        return false;
    }

    const std::size_t vOff = cursor + 8;
    const std::size_t pOff = vOff + static_cast<std::size_t>(nVerts) * 6u;
    if (pOff + static_cast<std::size_t>(nPoly) * 8u > start + recSize)
    {
        return false;
    }

    out.vertices.resize(nVerts);
    for (std::uint16_t i = 0; i < nVerts; ++i)
    {
        out.vertices[i] = readLocalVert(bytes, vOff + static_cast<std::size_t>(i) * 6u);
    }

    out.polygons.resize(nPoly);
    for (std::uint16_t i = 0; i < nPoly; ++i)
    {
        const std::size_t po = pOff + static_cast<std::size_t>(i) * 8u;
        out.polygons[i].texture = readI16Le(bytes, po + 0);
        out.polygons[i].v[0] = bytes[po + 4];
        out.polygons[i].v[1] = bytes[po + 5];
        out.polygons[i].v[2] = bytes[po + 6];
        out.polygons[i].v[3] = bytes[po + 7];
    }

    cursor = start + recSize;
    return true;
}

void appendQuadPolygon(
    SubMesh& sub,
    const Vec3& p0,
    const Vec3& p1,
    const Vec3& p2,
    const Vec3& p3,
    const std::array<Vec2, 6>& uvs)
{
    const std::array<Vec3, 6> triPositions = {{p0, p1, p2, p0, p2, p3}};
    const std::uint32_t base = static_cast<std::uint32_t>(sub.vertices.size());
    for (std::size_t i = 0; i < 6; ++i)
    {
        PbrVertex v;
        v.position = triPositions[i];
        v.uv = uvs[i];
        v.color = sub.material.baseColor;
        sub.vertices.push_back(v);
        sub.indices.push_back(base + static_cast<std::uint32_t>(i));
    }
}

void appendRibbonQuad(SubMesh& sub, const Vec3& a0, const Vec3& a1, const Vec3& b0, const Vec3& b1, float v0, float v1)
{
    const std::uint32_t base = static_cast<std::uint32_t>(sub.vertices.size());
    PbrVertex p0;
    p0.position = a0;
    p0.uv = {0.0F, v0};
    p0.color = sub.material.baseColor;

    PbrVertex p1;
    p1.position = a1;
    p1.uv = {1.0F, v0};
    p1.color = sub.material.baseColor;

    PbrVertex p2;
    p2.position = b1;
    p2.uv = {1.0F, v1};
    p2.color = sub.material.baseColor;

    PbrVertex p3;
    p3.position = b0;
    p3.uv = {0.0F, v1};
    p3.color = sub.material.baseColor;

    sub.vertices.push_back(p0);
    sub.vertices.push_back(p1);
    sub.vertices.push_back(p2);
    sub.vertices.push_back(p3);

    sub.indices.push_back(base + 0);
    sub.indices.push_back(base + 1);
    sub.indices.push_back(base + 2);
    sub.indices.push_back(base + 0);
    sub.indices.push_back(base + 2);
    sub.indices.push_back(base + 3);
}

SubMesh& acquireTextureGroup(
    std::vector<SubMesh>& groups,
    std::unordered_map<std::int32_t, std::size_t>& keyMap,
    std::int32_t texKey,
    MaterialTag defaultTag,
    const FshArchiveData* textureArchive,
    std::string_view prefix)
{
    if (const auto it = keyMap.find(texKey); it != keyMap.end())
    {
        return groups[it->second];
    }

    const std::size_t idx = groups.size();
    keyMap[texKey] = idx;
    SubMesh sub;
    sub.name = std::string(prefix) + "_" + std::to_string(texKey);
    sub.material = defaultMaterialForTag(defaultTag);
    if (textureArchive != nullptr && texKey >= 0)
    {
        if (const FshTextureImage* tex = textureArchive->findByNumber(static_cast<std::uint32_t>(texKey)))
        {
            sub.material.textureName = tex->name;
            sub.material.albedoTexture.width = tex->width;
            sub.material.albedoTexture.height = tex->height;
            sub.material.albedoTexture.rgba = tex->rgba;
        }
    }
    groups.push_back(std::move(sub));
    return groups[idx];
}

std::optional<MeshAsset> parseAuthenticTracBuffer(
    std::span<const std::uint8_t> bytes,
    std::string_view assetId,
    const Nfs2ColData* colData,
    const FshArchiveData* textureArchive,
    std::string& error)
{
    /* TRAC header: 4B "TRAC" + 20B unknown + 4B nSuperBlocks + 4B nBlocks = 32B. */
    if (bytes.size() < 32)
    {
        error = "TRAC buffer too small for header";
        return std::nullopt;
    }

    const std::uint32_t nSuperBlocks = readU32Le(bytes, 24);
    const std::uint32_t nBlocks = readU32Le(bytes, 28);
    if (nSuperBlocks == 0 || nSuperBlocks > 512 || nBlocks == 0 || nBlocks > 4096)
    {
        error = "TRAC superblock/block counts out of bounds";
        return std::nullopt;
    }

    const std::size_t superOffsetsPos = 32;
    const std::size_t refCoordsPos = superOffsetsPos + static_cast<std::size_t>(nSuperBlocks) * 4u;
    const std::size_t headerEnd = refCoordsPos + static_cast<std::size_t>(nBlocks) * 12u;
    if (headerEnd > bytes.size())
    {
        error = "TRAC header truncated";
        return std::nullopt;
    }

    std::vector<Vec3> blockRefCoords(nBlocks);
    for (std::uint32_t i = 0; i < nBlocks; ++i)
    {
        blockRefCoords[i] = readTrackCoord(bytes, refCoordsPos + static_cast<std::size_t>(i) * 12u);
    }

    std::vector<SubMesh> groups;
    std::unordered_map<std::int32_t, std::size_t> groupMap;
    std::uint32_t fallbackBlockIndex = 0;

    for (std::uint32_t sb = 0; sb < nSuperBlocks; ++sb)
    {
        const std::size_t sbOffset = readU32Le(bytes, superOffsetsPos + static_cast<std::size_t>(sb) * 4u);
        if (sbOffset + 12 > bytes.size())
        {
            continue;
        }
        const std::uint32_t sbNumBlocks = readU32Le(bytes, sbOffset + 4);
        if (sbNumBlocks == 0 || sbNumBlocks > 128 || sbOffset + 12u + static_cast<std::size_t>(sbNumBlocks) * 4u > bytes.size())
        {
            continue;
        }

        for (std::uint32_t b = 0; b < sbNumBlocks; ++b)
        {
            const std::uint32_t relBlockOff = readU32Le(bytes, sbOffset + 12u + static_cast<std::size_t>(b) * 4u);
            const std::size_t blkOff = sbOffset + static_cast<std::size_t>(relBlockOff);
            if (blkOff + 88 > bytes.size())
            {
                continue;
            }

            const std::uint32_t blockSize = readU32Le(bytes, blkOff + 0);
            const std::uint32_t blockSizeDup = readU32Le(bytes, blkOff + 4);
            if (blockSize != blockSizeDup || blkOff + blockSize > bytes.size())
            {
                continue;
            }

            const std::uint16_t nExtraBlocks = readU16Le(bytes, blkOff + 8);
            const std::uint32_t serialNum = readU32Le(bytes, blkOff + 12);
            const std::uint32_t extraTblOffset = readU32Le(bytes, blkOff + 64);
            const std::uint16_t nStickVerts = readU16Le(bytes, blkOff + 68);
            const std::uint16_t nHighResVert = readU16Le(bytes, blkOff + 74);
            const std::uint16_t pg0 = readU16Le(bytes, blkOff + 76);
            const std::uint16_t pg1 = readU16Le(bytes, blkOff + 78);
            const std::uint16_t pg2 = readU16Le(bytes, blkOff + 80);
            const std::uint16_t pg3 = readU16Le(bytes, blkOff + 82);
            const std::uint16_t pg4 = readU16Le(bytes, blkOff + 84);
            const std::uint16_t pg5 = readU16Le(bytes, blkOff + 86);

            const std::size_t nLowPoly = static_cast<std::size_t>(pg0) + pg1;
            const std::size_t nMedPoly = static_cast<std::size_t>(pg2) + pg3;
            const std::size_t nHighPoly = static_cast<std::size_t>(pg4) + pg5;
            const std::size_t totalVerts = static_cast<std::size_t>(nStickVerts) + nHighResVert;
            const std::size_t totalPolys = nLowPoly + nMedPoly + nHighPoly;

            const std::size_t vertsOff = blkOff + 88;
            const std::size_t polysOff = vertsOff + totalVerts * 6u;
            if (polysOff + totalPolys * 8u > blkOff + blockSize)
            {
                continue;
            }

            const std::uint32_t refIdx = serialNum < nBlocks ? serialNum : (fallbackBlockIndex < nBlocks ? fallbackBlockIndex : 0u);
            ++fallbackBlockIndex;
            const Vec3 blockOrigin = blockRefCoords[refIdx];

            std::vector<Vec3> verts(totalVerts);
            for (std::size_t vi = 0; vi < totalVerts; ++vi)
            {
                verts[vi] = blockOrigin + readLocalVert(bytes, vertsOff + vi * 6u);
            }

            /* Render highest-resolution track polygons (fallback to low/med if empty). */
            const std::size_t polyStart = nHighPoly > 0 ? (nLowPoly + nMedPoly) : 0u;
            const std::size_t polyCount = nHighPoly > 0 ? nHighPoly : totalPolys;
            for (std::size_t pi = 0; pi < polyCount; ++pi)
            {
                const std::size_t po = polysOff + (polyStart + pi) * 8u;
                const std::int16_t rawTex = readI16Le(bytes, po + 0);
                const std::uint8_t i0 = bytes[po + 4];
                const std::uint8_t i1 = bytes[po + 5];
                const std::uint8_t i2 = bytes[po + 6];
                const std::uint8_t i3 = bytes[po + 7];
                if (i0 >= totalVerts || i1 >= totalVerts || i2 >= totalVerts || i3 >= totalVerts)
                {
                    continue;
                }

                std::int32_t qfsTexId = rawTex;
                std::uint16_t alignmentData = 0;
                if (colData != nullptr && rawTex >= 0 && static_cast<std::size_t>(rawTex) < colData->textureTable.size())
                {
                    qfsTexId = static_cast<std::int32_t>(colData->textureTable[static_cast<std::size_t>(rawTex)].texNumber);
                    alignmentData = colData->textureTable[static_cast<std::size_t>(rawTex)].alignmentData;
                }

                SubMesh& group = acquireTextureGroup(groups, groupMap, qfsTexId, MaterialTag::Asphalt, textureArchive, "track_tex");
                appendQuadPolygon(group, verts[i0], verts[i1], verts[i2], verts[i3], computeNfs2TrackUVs(alignmentData));
            }

            /* Parse block-local XBID=8 roadside structures and XBID=7/18/19 placements. */
            const std::size_t xbidTblPos = blkOff + 64u + static_cast<std::size_t>(extraTblOffset);
            if (nExtraBlocks > 0 && nExtraBlocks <= 64 && xbidTblPos + static_cast<std::size_t>(nExtraBlocks) * 4u <= blkOff + blockSize)
            {
                std::vector<RawStructure> localStructures;
                struct Placement
                {
                    std::uint8_t structRef = 0;
                    Vec3 pos{};
                };
                std::vector<Placement> placements;

                for (std::uint16_t xi = 0; xi < nExtraBlocks; ++xi)
                {
                    const std::uint32_t xRel = readU32Le(bytes, xbidTblPos + static_cast<std::size_t>(xi) * 4u);
                    const std::size_t xPos = blkOff + static_cast<std::size_t>(xRel);
                    if (xPos + 8 > blkOff + blockSize)
                    {
                        continue;
                    }
                    const std::uint32_t xSize = readU32Le(bytes, xPos + 0);
                    const std::uint16_t xId = readU16Le(bytes, xPos + 4);
                    const std::uint16_t xRecords = readU16Le(bytes, xPos + 6);
                    if (xSize < 8 || xPos + xSize > blkOff + blockSize)
                    {
                        continue;
                    }

                    std::size_t cursor = xPos + 8;
                    if (xId == 8) /* STRUCTURE_BLOCK_ID */
                    {
                        for (std::uint16_t s = 0; s < xRecords; ++s)
                        {
                            RawStructure st;
                            if (!parseStructureBlock(bytes, cursor, st))
                            {
                                break;
                            }
                            localStructures.push_back(std::move(st));
                        }
                    }
                    else if (xId == 7 || xId == 18 || xId == 19) /* STRUCTURE_REF_BLOCK */
                    {
                        for (std::uint16_t r = 0; r < xRecords && cursor + 4 <= xPos + xSize; ++r)
                        {
                            const std::uint16_t refSize = readU16Le(bytes, cursor + 0);
                            const std::uint8_t refType = bytes[cursor + 2];
                            const std::uint8_t structRef = bytes[cursor + 3];
                            if (refSize < 4 || cursor + refSize > xPos + xSize)
                            {
                                break;
                            }
                            if ((refType == 1 || refType == 4) && refSize >= 16)
                            {
                                placements.push_back({structRef, readTrackCoord(bytes, cursor + 4)});
                            }
                            else if (refType == 3 && refSize >= 20)
                            {
                                placements.push_back({structRef, readTrackCoord(bytes, cursor + 8)});
                            }
                            cursor += refSize;
                        }
                    }
                }

                for (const Placement& pl : placements)
                {
                    if (pl.structRef >= localStructures.size())
                    {
                        continue;
                    }
                    const RawStructure& st = localStructures[pl.structRef];
                    for (const RawStructure::Poly& poly : st.polygons)
                    {
                        if (poly.v[0] >= st.vertices.size() || poly.v[1] >= st.vertices.size() ||
                            poly.v[2] >= st.vertices.size() || poly.v[3] >= st.vertices.size())
                        {
                            continue;
                        }
                        std::int32_t qfsTexId = poly.texture;
                        std::uint16_t alignmentData = 0;
                        if (colData != nullptr && poly.texture >= 0 &&
                            static_cast<std::size_t>(poly.texture) < colData->textureTable.size())
                        {
                            qfsTexId = static_cast<std::int32_t>(colData->textureTable[static_cast<std::size_t>(poly.texture)].texNumber);
                            alignmentData = colData->textureTable[static_cast<std::size_t>(poly.texture)].alignmentData;
                        }
                        SubMesh& group = acquireTextureGroup(groups, groupMap, qfsTexId + 100000, MaterialTag::Building, textureArchive, "building_tex");
                        if (textureArchive != nullptr && qfsTexId >= 0 && !group.material.albedoTexture.valid())
                        {
                            if (const FshTextureImage* tex = textureArchive->findByNumber(static_cast<std::uint32_t>(qfsTexId)))
                            {
                                group.material.textureName = tex->name;
                                group.material.albedoTexture.width = tex->width;
                                group.material.albedoTexture.height = tex->height;
                                group.material.albedoTexture.rgba = tex->rgba;
                            }
                        }
                        appendQuadPolygon(
                            group,
                            pl.pos + st.vertices[poly.v[0]],
                            pl.pos + st.vertices[poly.v[1]],
                            pl.pos + st.vertices[poly.v[2]],
                            pl.pos + st.vertices[poly.v[3]],
                            computeNfs2TrackUVs(alignmentData));
                    }
                }
            }
        }
    }

    if (groups.empty())
    {
        error = "TRAC buffer yielded no track polygons";
        return std::nullopt;
    }

    MeshAsset asset;
    asset.id = std::string(assetId);
    for (SubMesh& g : groups)
    {
        if (!g.indices.empty())
        {
            asset.subMeshes.push_back(std::move(g));
        }
    }
    finalizeMeshAsset(asset, 60.0F);
    return asset;
}

}

std::array<Vec2, 6> computeNfs2TrackUVs(std::uint16_t alignmentData)
{
    /* Exact mirror-then-turn UV permutation from OpenNFS/LibOpenNFS TextureMapping.h (MIT). */
    constexpr unsigned MIRROR_U = 0x10u;
    constexpr unsigned MIRROR_V = 0x40u;
    constexpr unsigned TURN_90 = 0x02u;
    constexpr unsigned TURN_180 = 0x04u;
    constexpr unsigned TURN_270 = 0x08u;

    const unsigned flags = static_cast<unsigned>(alignmentData >> 8);
    std::array<unsigned, 4> order{0, 1, 2, 3};
    if ((flags & MIRROR_U) != 0u)
    {
        order = {1, 0, 3, 2};
    }
    else if ((flags & MIRROR_V) != 0u)
    {
        order = {3, 2, 1, 0};
    }

    unsigned turn = 0;
    if ((flags & TURN_90) != 0u)
    {
        turn = order[1] >= order[0] ? 1u : 3u;
    }
    else if ((flags & TURN_180) != 0u)
    {
        turn = 2u;
    }
    else if ((flags & TURN_270) != 0u)
    {
        turn = order[0] <= order[1] ? 3u : 1u;
    }
    std::rotate(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(turn), order.end());

    constexpr std::array<Vec2, 4> CORNERS{{{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}}};
    constexpr std::array<unsigned, 6> VERTICES{0, 1, 2, 0, 2, 3};
    std::array<Vec2, 6> result{};
    for (std::size_t i = 0; i < VERTICES.size(); ++i)
    {
        const unsigned target = VERTICES[i] ^ 1u;
        const auto it = std::find(order.begin(), order.end(), target);
        const std::size_t corner = it != order.end() ? static_cast<std::size_t>(it - order.begin()) : 0u;
        result[i] = CORNERS[corner];
    }
    return result;
}

std::optional<Nfs2ColData> parseColBuffer(
    std::span<const std::uint8_t> bytes,
    const FshArchiveData* textureArchive,
    std::string& error)
{
    if (bytes.size() < 16)
    {
        error = "COL buffer too small for header";
        return std::nullopt;
    }
    if (std::memcmp(bytes.data(), "COLL", 4) != 0)
    {
        error = "invalid COL magic (expected COLL)";
        return std::nullopt;
    }
    const std::uint32_t colVersion = readU32Le(bytes, 4);
    if (colVersion != 11)
    {
        error = "unsupported COL version (expected 11)";
        return std::nullopt;
    }
    const std::uint32_t nExtraBlocks = readU32Le(bytes, 12);
    if (nExtraBlocks > 64 || 16u + static_cast<std::size_t>(nExtraBlocks) * 4u > bytes.size())
    {
        error = "COL extra block table truncated or out of bounds";
        return std::nullopt;
    }

    Nfs2ColData col;
    for (std::uint32_t i = 0; i < nExtraBlocks; ++i)
    {
        const std::uint32_t relOff = readU32Le(bytes, 16u + static_cast<std::size_t>(i) * 4u);
        const std::size_t xPos = 16u + static_cast<std::size_t>(relOff);
        if (xPos + 8 > bytes.size())
        {
            continue;
        }
        const std::uint32_t xSize = readU32Le(bytes, xPos + 0);
        const std::uint16_t xId = readU16Le(bytes, xPos + 4);
        const std::uint16_t xRecords = readU16Le(bytes, xPos + 6);
        if (xSize < 8 || xPos + xSize > bytes.size())
        {
            continue;
        }

        if (xId == 2) /* TEXTURE_BLOCK_ID: 10 bytes per record */
        {
            const std::size_t needed = 8u + static_cast<std::size_t>(xRecords) * 10u;
            if (needed <= xSize)
            {
                col.textureTable.reserve(xRecords);
                for (std::uint16_t r = 0; r < xRecords; ++r)
                {
                    const std::size_t ro = xPos + 8u + static_cast<std::size_t>(r) * 10u;
                    col.textureTable.push_back({readU16Le(bytes, ro + 0), readU16Le(bytes, ro + 2)});
                }
            }
        }
        else if (xId == 8) /* Global STRUCTURE_BLOCK_ID */
        {
            std::size_t cursor = xPos + 8;
            for (std::uint16_t s = 0; s < xRecords; ++s)
            {
                RawStructure st;
                if (!parseStructureBlock(bytes, cursor, st))
                {
                    break;
                }
                SubMesh sub;
                sub.name = "col_structure_" + std::to_string(s);
                sub.material = defaultMaterialForTag(MaterialTag::Building);
                for (const RawStructure::Poly& poly : st.polygons)
                {
                    if (poly.v[0] >= st.vertices.size() || poly.v[1] >= st.vertices.size() ||
                        poly.v[2] >= st.vertices.size() || poly.v[3] >= st.vertices.size())
                    {
                        continue;
                    }
                    std::uint16_t align = 0;
                    if (poly.texture >= 0 && static_cast<std::size_t>(poly.texture) < col.textureTable.size())
                    {
                        const auto& tr = col.textureTable[static_cast<std::size_t>(poly.texture)];
                        align = tr.alignmentData;
                        if (textureArchive != nullptr && !sub.material.albedoTexture.valid())
                        {
                            if (const FshTextureImage* tex = textureArchive->findByNumber(tr.texNumber))
                            {
                                sub.material.textureName = tex->name;
                                sub.material.albedoTexture.width = tex->width;
                                sub.material.albedoTexture.height = tex->height;
                                sub.material.albedoTexture.rgba = tex->rgba;
                            }
                        }
                    }
                    appendQuadPolygon(
                        sub,
                        st.vertices[poly.v[0]],
                        st.vertices[poly.v[1]],
                        st.vertices[poly.v[2]],
                        st.vertices[poly.v[3]],
                        computeNfs2TrackUVs(align));
                }
                if (!sub.indices.empty())
                {
                    col.globalStructures.push_back(std::move(sub));
                }
            }
        }
    }

    return col;
}

MeshAsset buildTrackMeshFromSpline(std::span<const TrackBlockNode> nodes, bool closedLoop, std::string_view assetId)
{
    MeshAsset asset;
    asset.id = std::string(assetId);
    if (nodes.size() < 2)
    {
        return asset;
    }

    SubMesh asphalt;
    asphalt.name = "road_asphalt";
    asphalt.material = defaultMaterialForTag(MaterialTag::Asphalt);

    SubMesh terrain;
    terrain.name = "road_shoulders";
    terrain.material = defaultMaterialForTag(MaterialTag::Terrain);

    const std::size_t segmentCount = closedLoop ? nodes.size() : nodes.size() - 1;
    float distanceAccum = 0.0F;

    auto rightVectorFor = [&](std::size_t idx) -> Vec3 {
        const std::size_t nextIdx = (idx + 1) % nodes.size();
        const std::size_t prevIdx = idx == 0 ? (closedLoop ? nodes.size() - 1 : 0) : idx - 1;
        Vec3 forward = normalize(nodes[nextIdx].center - nodes[prevIdx].center);
        Vec3 right = normalize(cross({0.0F, 1.0F, 0.0F}, forward));
        const float bank = nodes[idx].bankingRadians;
        if (std::fabs(bank) > 1e-4F)
        {
            const float c = std::cos(bank);
            const float s = std::sin(bank);
            right = normalize(right * c + Vec3{0.0F, s, 0.0F});
        }
        return right;
    };

    for (std::size_t seg = 0; seg < segmentCount; ++seg)
    {
        const std::size_t i0 = seg;
        const std::size_t i1 = (seg + 1) % nodes.size();
        const TrackBlockNode& n0 = nodes[i0];
        const TrackBlockNode& n1 = nodes[i1];

        const Vec3 r0 = rightVectorFor(i0);
        const Vec3 r1 = rightVectorFor(i1);

        const float segLen = length(n1.center - n0.center);
        const float v0 = distanceAccum * 0.1F;
        distanceAccum += segLen;
        const float v1 = distanceAccum * 0.1F;

        const Vec3 roadL0 = n0.center - r0 * n0.roadHalfWidth;
        const Vec3 roadR0 = n0.center + r0 * n0.roadHalfWidth;
        const Vec3 roadL1 = n1.center - r1 * n1.roadHalfWidth;
        const Vec3 roadR1 = n1.center + r1 * n1.roadHalfWidth;
        appendRibbonQuad(asphalt, roadL0, roadR0, roadL1, roadR1, v0, v1);

        const Vec3 shL0 = n0.center - r0 * (n0.roadHalfWidth + n0.shoulderWidth) + Vec3{0.0F, -0.35F, 0.0F};
        const Vec3 shR0 = n0.center + r0 * (n0.roadHalfWidth + n0.shoulderWidth) + Vec3{0.0F, -0.35F, 0.0F};
        const Vec3 shL1 = n1.center - r1 * (n1.roadHalfWidth + n1.shoulderWidth) + Vec3{0.0F, -0.35F, 0.0F};
        const Vec3 shR1 = n1.center + r1 * (n1.roadHalfWidth + n1.shoulderWidth) + Vec3{0.0F, -0.35F, 0.0F};
        appendRibbonQuad(terrain, shL0, roadL0, shL1, roadL1, v0, v1);
        appendRibbonQuad(terrain, roadR0, shR0, roadR1, shR1, v0, v1);
    }

    asset.subMeshes.push_back(std::move(asphalt));
    asset.subMeshes.push_back(std::move(terrain));
    finalizeMeshAsset(asset, 60.0F);
    return asset;
}

std::optional<MeshAsset> parseTrkBuffer(
    std::span<const std::uint8_t> bytes,
    std::string_view assetId,
    const Nfs2ColData* colData,
    const FshArchiveData* textureArchive,
    std::string& error)
{
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "TRAC", 4) == 0)
    {
        return parseAuthenticTracBuffer(bytes, assetId, colData, textureArchive, error);
    }

    /* Simplified spline TRK header ("TRK\0" / "TRK ") retained for tests & tools. */
    constexpr std::size_t HEADER_SIZE = 16;
    constexpr std::size_t BLOCK_RECORD_SIZE = 16;

    if (bytes.size() < HEADER_SIZE)
    {
        error = "trk buffer too small for header";
        return std::nullopt;
    }

    const bool hasTrkMagic = bytes[0] == 'T' && bytes[1] == 'R' && bytes[2] == 'K';
    if (!hasTrkMagic)
    {
        error = "invalid TRK/TRAC magic header";
        return std::nullopt;
    }

    const std::uint32_t numBlocks = readU32Le(bytes, 4);
    if (numBlocks < 2 || numBlocks > 8192)
    {
        error = "trk block count out of bounds";
        return std::nullopt;
    }

    const std::size_t needed = HEADER_SIZE + static_cast<std::size_t>(numBlocks) * BLOCK_RECORD_SIZE;
    if (bytes.size() < needed)
    {
        error = "trk buffer truncated before end of track blocks";
        return std::nullopt;
    }

    std::vector<TrackBlockNode> nodes;
    nodes.reserve(numBlocks);
    for (std::uint32_t i = 0; i < numBlocks; ++i)
    {
        const std::size_t off = HEADER_SIZE + static_cast<std::size_t>(i) * BLOCK_RECORD_SIZE;
        TrackBlockNode node;
        node.center = {
            static_cast<float>(readI32Le(bytes, off + 0)) * POSITION_METRES,
            static_cast<float>(readI32Le(bytes, off + 4)) * POSITION_METRES,
            static_cast<float>(readI32Le(bytes, off + 8)) * POSITION_METRES,
        };
        const float parsedHalfWidth = static_cast<float>(readI32Le(bytes, off + 12)) * POSITION_METRES;
        node.roadHalfWidth = parsedHalfWidth > 1.0F ? parsedHalfWidth : 6.5F;
        nodes.push_back(node);
    }

    const bool closedLoop = (readU32Le(bytes, 8) & 0x01u) != 0;
    return buildTrackMeshFromSpline(nodes, closedLoop, assetId);
}

std::optional<MeshAsset> parseTrkBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error)
{
    return parseTrkBuffer(bytes, assetId, nullptr, nullptr, error);
}

std::optional<MeshAsset> loadTrkFile(const std::filesystem::path& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        error = "cannot open trk file: " + path.string();
        return std::nullopt;
    }

    std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    if (file.bad())
    {
        error = "failed reading trk file: " + path.string();
        return std::nullopt;
    }

    const std::filesystem::path parent = path.parent_path();
    const std::string stem = path.stem().string();
    std::error_code ec;

    /* Automatically locate companion track .qfs/.fsh texture archive (e.g. tr000.qfs, tr0000.qfs, tr000m.qfs). */
    std::optional<FshArchiveData> trackTextures;
    for (const char* suffix : {"0.qfs", "00.qfs", "0m.qfs", ".qfs", "0.fsh", "00.fsh", ".fsh"})
    {
        const std::filesystem::path texPath = nfs::win32::resolvePath(parent / (stem + suffix));
        if (std::filesystem::is_regular_file(texPath, ec))
        {
            std::string texErr;
            if (auto archive = loadFshFile(texPath, texErr))
            {
                trackTextures = std::move(*archive);
                break;
            }
        }
    }

    /* Automatically locate companion .col file for texture mappings & roadside structures. */
    std::optional<Nfs2ColData> colData;
    const std::filesystem::path colPath = nfs::win32::resolvePath(parent / (stem + ".col"));
    if (std::filesystem::is_regular_file(colPath, ec))
    {
        std::ifstream colFile(colPath, std::ios::binary);
        if (colFile)
        {
            std::vector<std::uint8_t> colBytes(
                (std::istreambuf_iterator<char>(colFile)),
                std::istreambuf_iterator<char>());
            std::string colErr;
            colData = parseColBuffer(colBytes, trackTextures ? &(*trackTextures) : nullptr, colErr);
        }
    }

    return parseTrkBuffer(
        bytes,
        stem,
        colData ? &(*colData) : nullptr,
        trackTextures ? &(*trackTextures) : nullptr,
        error);
}

MeshAsset buildFallbackTrackMesh(std::string_view assetId)
{
    constexpr int NUM_NODES = 64;
    std::vector<TrackBlockNode> nodes;
    nodes.reserve(NUM_NODES);
    for (int i = 0; i < NUM_NODES; ++i)
    {
        const float t = (static_cast<float>(i) / static_cast<float>(NUM_NODES)) * 2.0F * std::numbers::pi_v<float>;
        TrackBlockNode node;
        node.center = {
            std::cos(t) * 120.0F + std::sin(t * 2.0F) * 24.0F,
            std::sin(t * 3.0F) * 4.5F,
            std::sin(t) * 90.0F,
        };
        node.roadHalfWidth = 7.0F;
        node.shoulderWidth = 14.0F;
        node.bankingRadians = std::sin(t * 2.0F) * 0.08F;
        nodes.push_back(node);
    }
    return buildTrackMeshFromSpline(nodes, true, assetId);
}

}
