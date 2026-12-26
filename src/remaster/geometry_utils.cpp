#include "remaster/geometry_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <unordered_map>

namespace nfs::remaster {

namespace {

struct QuantizedPos
{
    std::int32_t x;
    std::int32_t y;
    std::int32_t z;

    bool operator==(const QuantizedPos& other) const
    {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct QuantizedPosHash
{
    std::size_t operator()(const QuantizedPos& p) const noexcept
    {
        const std::uint64_t h1 = static_cast<std::uint64_t>(static_cast<std::uint32_t>(p.x)) * 73856093ULL;
        const std::uint64_t h2 = static_cast<std::uint64_t>(static_cast<std::uint32_t>(p.y)) * 19349663ULL;
        const std::uint64_t h3 = static_cast<std::uint64_t>(static_cast<std::uint32_t>(p.z)) * 83492791ULL;
        return static_cast<std::size_t>(h1 ^ h2 ^ h3);
    }
};

QuantizedPos quantize(const Vec3& p)
{
    constexpr float SCALE = 1000.0F;
    return {
        static_cast<std::int32_t>(std::lround(p.x * SCALE)),
        static_cast<std::int32_t>(std::lround(p.y * SCALE)),
        static_cast<std::int32_t>(std::lround(p.z * SCALE)),
    };
}

}

void computeSmoothNormals(std::vector<PbrVertex>& vertices, const std::vector<std::uint32_t>& indices, float creaseAngleDegrees)
{
    if (vertices.empty() || indices.size() < 3)
    {
        return;
    }

    const std::size_t triCount = indices.size() / 3;
    std::vector<Vec3> faceNormals(triCount, {0.0F, 1.0F, 0.0F});
    std::vector<Vec3> vertexFaceNormal(vertices.size(), {0.0F, 0.0F, 0.0F});

    std::unordered_map<QuantizedPos, std::vector<std::size_t>, QuantizedPosHash> posToFaces;
    posToFaces.reserve(vertices.size());

    for (std::size_t tri = 0; tri < triCount; ++tri)
    {
        const std::uint32_t i0 = indices[tri * 3 + 0];
        const std::uint32_t i1 = indices[tri * 3 + 1];
        const std::uint32_t i2 = indices[tri * 3 + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size())
        {
            continue;
        }

        const Vec3 e1 = vertices[i1].position - vertices[i0].position;
        const Vec3 e2 = vertices[i2].position - vertices[i0].position;
        const Vec3 fn = normalize(cross(e1, e2));
        faceNormals[tri] = fn;

        vertexFaceNormal[i0] += fn;
        vertexFaceNormal[i1] += fn;
        vertexFaceNormal[i2] += fn;

        posToFaces[quantize(vertices[i0].position)].push_back(tri);
        posToFaces[quantize(vertices[i1].position)].push_back(tri);
        posToFaces[quantize(vertices[i2].position)].push_back(tri);
    }

    const float cosThreshold = std::cos(creaseAngleDegrees * (std::numbers::pi_v<float> / 180.0F));

    for (std::size_t v = 0; v < vertices.size(); ++v)
    {
        const Vec3 baseNormal = normalize(vertexFaceNormal[v]);
        const auto it = posToFaces.find(quantize(vertices[v].position));
        if (it == posToFaces.end())
        {
            vertices[v].normal = baseNormal;
            continue;
        }

        Vec3 accum{0.0F, 0.0F, 0.0F};
        for (const std::size_t tri : it->second)
        {
            const Vec3& fn = faceNormals[tri];
            if (dot(baseNormal, fn) >= cosThreshold)
            {
                accum += fn;
            }
        }
        vertices[v].normal = length(accum) > 1e-6F ? normalize(accum) : baseNormal;
    }
}

void computeTangents(std::vector<PbrVertex>& vertices, const std::vector<std::uint32_t>& indices)
{
    if (vertices.empty() || indices.size() < 3)
    {
        return;
    }

    std::vector<Vec3> tan1(vertices.size(), {0.0F, 0.0F, 0.0F});
    std::vector<Vec3> tan2(vertices.size(), {0.0F, 0.0F, 0.0F});

    const std::size_t triCount = indices.size() / 3;
    for (std::size_t tri = 0; tri < triCount; ++tri)
    {
        const std::uint32_t i0 = indices[tri * 3 + 0];
        const std::uint32_t i1 = indices[tri * 3 + 1];
        const std::uint32_t i2 = indices[tri * 3 + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size())
        {
            continue;
        }

        const Vec3& p0 = vertices[i0].position;
        const Vec3& p1 = vertices[i1].position;
        const Vec3& p2 = vertices[i2].position;
        const Vec2& w0 = vertices[i0].uv;
        const Vec2& w1 = vertices[i1].uv;
        const Vec2& w2 = vertices[i2].uv;

        const float x1 = p1.x - p0.x;
        const float x2 = p2.x - p0.x;
        const float y1 = p1.y - p0.y;
        const float y2 = p2.y - p0.y;
        const float z1 = p1.z - p0.z;
        const float z2 = p2.z - p0.z;

        const float s1 = w1.x - w0.x;
        const float s2 = w2.x - w0.x;
        const float t1 = w1.y - w0.y;
        const float t2 = w2.y - w0.y;

        const float denom = s1 * t2 - s2 * t1;
        if (std::fabs(denom) <= 1e-8F)
        {
            continue;
        }

        const float r = 1.0F / denom;
        const Vec3 sdir{(t2 * x1 - t1 * x2) * r, (t2 * y1 - t1 * y2) * r, (t2 * z1 - t1 * z2) * r};
        const Vec3 tdir{(s1 * x2 - s2 * x1) * r, (s1 * y2 - s2 * y1) * r, (s1 * z2 - s2 * z1) * r};

        tan1[i0] += sdir;
        tan1[i1] += sdir;
        tan1[i2] += sdir;
        tan2[i0] += tdir;
        tan2[i1] += tdir;
        tan2[i2] += tdir;
    }

    for (std::size_t v = 0; v < vertices.size(); ++v)
    {
        const Vec3& n = vertices[v].normal;
        const Vec3& t = tan1[v];

        Vec3 ortho = t - n * dot(n, t);
        if (length(ortho) <= 1e-6F)
        {
            /* Construct an arbitrary tangent perpendicular to normal. */
            const Vec3 fallbackAxis = std::fabs(n.y) < 0.9F ? Vec3{0.0F, 1.0F, 0.0F} : Vec3{1.0F, 0.0F, 0.0F};
            ortho = normalize(cross(fallbackAxis, n));
            vertices[v].tangent = {ortho.x, ortho.y, ortho.z, 1.0F};
        }
        else
        {
            ortho = normalize(ortho);
            const float handedness = dot(cross(n, t), tan2[v]) < 0.0F ? -1.0F : 1.0F;
            vertices[v].tangent = {ortho.x, ortho.y, ortho.z, handedness};
        }
    }
}

BoundingBox computeBounds(const std::vector<PbrVertex>& vertices)
{
    BoundingBox box;
    if (vertices.empty())
    {
        return box;
    }

    box.min = {
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
    };
    box.max = {
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(),
    };

    for (const PbrVertex& v : vertices)
    {
        box.min.x = std::min(box.min.x, v.position.x);
        box.min.y = std::min(box.min.y, v.position.y);
        box.min.z = std::min(box.min.z, v.position.z);
        box.max.x = std::max(box.max.x, v.position.x);
        box.max.y = std::max(box.max.y, v.position.y);
        box.max.z = std::max(box.max.z, v.position.z);
    }
    box.valid = true;
    return box;
}

void finalizeMeshAsset(MeshAsset& asset, float creaseAngleDegrees)
{
    BoundingBox total;
    total.min = {
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
    };
    total.max = {
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(),
    };

    for (SubMesh& sub : asset.subMeshes)
    {
        computeSmoothNormals(sub.vertices, sub.indices, creaseAngleDegrees);
        computeTangents(sub.vertices, sub.indices);
        sub.bounds = computeBounds(sub.vertices);
        if (sub.bounds.valid)
        {
            total.min.x = std::min(total.min.x, sub.bounds.min.x);
            total.min.y = std::min(total.min.y, sub.bounds.min.y);
            total.min.z = std::min(total.min.z, sub.bounds.min.z);
            total.max.x = std::max(total.max.x, sub.bounds.max.x);
            total.max.y = std::max(total.max.y, sub.bounds.max.y);
            total.max.z = std::max(total.max.z, sub.bounds.max.z);
            total.valid = true;
        }
    }
    asset.bounds = total;
}

}
