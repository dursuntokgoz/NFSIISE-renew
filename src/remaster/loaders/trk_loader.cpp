#include "remaster/loaders/trk_loader.hpp"

#include "remaster/geometry_utils.hpp"

#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>

namespace nfs::remaster {

namespace {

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

std::optional<MeshAsset> parseTrkBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error)
{
    /* Minimal NFS II SE TRK header check: "TRK\0" or "TRK " magic (4B) + block count (4B)
     * followed by fixed-point 16.16 block center records (16B each: x, y, z, halfWidth). */
    constexpr std::size_t HEADER_SIZE = 16;
    constexpr std::size_t BLOCK_RECORD_SIZE = 16;
    constexpr float FIXED16_TO_METERS = 1.0F / 65536.0F;

    if (bytes.size() < HEADER_SIZE)
    {
        error = "trk buffer too small for header";
        return std::nullopt;
    }

    const bool hasTrkMagic = bytes[0] == 'T' && bytes[1] == 'R' && bytes[2] == 'K';
    if (!hasTrkMagic)
    {
        error = "invalid TRK magic header";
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
            static_cast<float>(readI32Le(bytes, off + 0)) * FIXED16_TO_METERS,
            static_cast<float>(readI32Le(bytes, off + 4)) * FIXED16_TO_METERS,
            static_cast<float>(readI32Le(bytes, off + 8)) * FIXED16_TO_METERS,
        };
        const float parsedHalfWidth = static_cast<float>(readI32Le(bytes, off + 12)) * FIXED16_TO_METERS;
        node.roadHalfWidth = parsedHalfWidth > 1.0F ? parsedHalfWidth : 6.5F;
        nodes.push_back(node);
    }

    const bool closedLoop = (readU32Le(bytes, 8) & 0x01u) != 0;
    return buildTrackMeshFromSpline(nodes, closedLoop, assetId);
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

    return parseTrkBuffer(bytes, path.stem().string(), error);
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
