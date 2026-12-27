#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace nfs::remaster {

struct Vec2
{
    float x = 0.0F;
    float y = 0.0F;
};

struct Vec3
{
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;

    Vec3 operator+(const Vec3& rhs) const { return {x + rhs.x, y + rhs.y, z + rhs.z}; }
    Vec3 operator-(const Vec3& rhs) const { return {x - rhs.x, y - rhs.y, z - rhs.z}; }
    Vec3 operator*(float scalar) const { return {x * scalar, y * scalar, z * scalar}; }
    Vec3& operator+=(const Vec3& rhs)
    {
        x += rhs.x;
        y += rhs.y;
        z += rhs.z;
        return *this;
    }
};

struct Vec4
{
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 1.0F;
};

inline float dot(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

inline float length(const Vec3& v)
{
    return std::sqrt(dot(v, v));
}

inline Vec3 normalize(const Vec3& v)
{
    const float len = length(v);
    if (len <= 1e-6F)
    {
        return {0.0F, 1.0F, 0.0F};
    }
    const float inv = 1.0F / len;
    return {v.x * inv, v.y * inv, v.z * inv};
}

struct Mat3
{
    /* Column-major 3x3 basis: right, up, forward. */
    std::array<float, 9> m{
        1.0F, 0.0F, 0.0F,
        0.0F, 1.0F, 0.0F,
        0.0F, 0.0F, 1.0F,
    };

    Vec3 right() const { return {m[0], m[1], m[2]}; }
    Vec3 up() const { return {m[3], m[4], m[5]}; }
    Vec3 forward() const { return {m[6], m[7], m[8]}; }
};

struct Mat4
{
    /* Column-major 4x4 OpenGL matrix. */
    std::array<float, 16> m{
        1.0F, 0.0F, 0.0F, 0.0F,
        0.0F, 1.0F, 0.0F, 0.0F,
        0.0F, 0.0F, 1.0F, 0.0F,
        0.0F, 0.0F, 0.0F, 1.0F,
    };

    static Mat4 identity() { return Mat4{}; }

    static Mat4 translation(const Vec3& t)
    {
        Mat4 out;
        out.m[12] = t.x;
        out.m[13] = t.y;
        out.m[14] = t.z;
        return out;
    }

    static Mat4 rotationX(float radians)
    {
        Mat4 out;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        out.m[5] = c;
        out.m[6] = s;
        out.m[9] = -s;
        out.m[10] = c;
        return out;
    }

    static Mat4 rotationY(float radians)
    {
        Mat4 out;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        out.m[0] = c;
        out.m[2] = -s;
        out.m[8] = s;
        out.m[10] = c;
        return out;
    }

    static Mat4 fromBasisAndPosition(const Mat3& basis, const Vec3& pos)
    {
        Mat4 out;
        out.m[0] = basis.m[0];
        out.m[1] = basis.m[1];
        out.m[2] = basis.m[2];
        out.m[4] = basis.m[3];
        out.m[5] = basis.m[4];
        out.m[6] = basis.m[5];
        out.m[8] = basis.m[6];
        out.m[9] = basis.m[7];
        out.m[10] = basis.m[8];
        out.m[12] = pos.x;
        out.m[13] = pos.y;
        out.m[14] = pos.z;
        return out;
    }

    static Mat4 perspective(float fovYRadians, float aspect, float nearZ, float farZ)
    {
        Mat4 out{};
        out.m.fill(0.0F);
        const float f = 1.0F / std::tan(fovYRadians * 0.5F);
        out.m[0] = f / (aspect > 0.001F ? aspect : 1.0F);
        out.m[5] = f;
        out.m[10] = (farZ + nearZ) / (nearZ - farZ);
        out.m[11] = -1.0F;
        out.m[14] = (2.0F * farZ * nearZ) / (nearZ - farZ);
        return out;
    }

    static Mat4 lookAt(const Vec3& eye, const Vec3& target, const Vec3& worldUp)
    {
        const Vec3 f = normalize(target - eye);
        const Vec3 s = normalize(cross(f, worldUp));
        const Vec3 u = cross(s, f);

        Mat4 out;
        out.m[0] = s.x;
        out.m[4] = s.y;
        out.m[8] = s.z;
        out.m[1] = u.x;
        out.m[5] = u.y;
        out.m[9] = u.z;
        out.m[2] = -f.x;
        out.m[6] = -f.y;
        out.m[10] = -f.z;
        out.m[12] = -dot(s, eye);
        out.m[13] = -dot(u, eye);
        out.m[14] = dot(f, eye);
        return out;
    }

    static Mat4 ortho(float left, float right, float bottom, float top, float nearZ, float farZ)
    {
        Mat4 out;
        out.m[0] = 2.0F / (right - left);
        out.m[5] = 2.0F / (top - bottom);
        out.m[10] = -2.0F / (farZ - nearZ);
        out.m[12] = -(right + left) / (right - left);
        out.m[13] = -(top + bottom) / (top - bottom);
        out.m[14] = -(farZ + nearZ) / (farZ - nearZ);
        return out;
    }
};

inline Mat4 operator*(const Mat4& a, const Mat4& b)
{
    Mat4 out;
    out.m.fill(0.0F);
    for (std::size_t col = 0; col < 4; ++col)
    {
        for (std::size_t row = 0; row < 4; ++row)
        {
            float sum = 0.0F;
            for (std::size_t k = 0; k < 4; ++k)
            {
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            }
            out.m[col * 4 + row] = sum;
        }
    }
    return out;
}

enum class MaterialTag : std::uint8_t
{
    Unknown = 0,
    CarPaint,
    Glass,
    Chrome,
    Rubber,
    Headlight,
    Taillight,
    Interior,
    Asphalt,
    Terrain,
    Foliage,
    Building,
    Sky
};

struct RgbaTextureData
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;

    bool valid() const
    {
        return width > 0 && height > 0 &&
               rgba.size() >= static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    }
};

struct PbrMaterial
{
    MaterialTag tag = MaterialTag::Unknown;
    Vec4 baseColor{1.0F, 1.0F, 1.0F, 1.0F};
    Vec4 secondaryColor{0.32F, 0.34F, 0.38F, 1.0F};
    float metallic = 0.0F;
    float roughness = 0.5F;
    float clearcoat = 0.0F;
    float clearcoatRoughness = 0.1F;
    Vec3 emissive{0.0F, 0.0F, 0.0F};
    bool doubleSided = false;
    bool transparent = false;
    bool usesNfs2PaintMask = false;
    std::string textureName;
    RgbaTextureData albedoTexture;
};

struct PbrVertex
{
    Vec3 position;
    Vec3 normal{0.0F, 1.0F, 0.0F};
    Vec4 tangent{1.0F, 0.0F, 0.0F, 1.0F};
    Vec2 uv;
    Vec4 color{1.0F, 1.0F, 1.0F, 1.0F};
};

struct BoundingBox
{
    Vec3 min{0.0F, 0.0F, 0.0F};
    Vec3 max{0.0F, 0.0F, 0.0F};
    bool valid = false;
};

struct SubMesh
{
    std::string name;
    PbrMaterial material;
    std::vector<PbrVertex> vertices;
    std::vector<std::uint32_t> indices;
    BoundingBox bounds;
    bool isWheel = false;
    bool isFrontWheel = false;
    Vec3 pivot{0.0F, 0.0F, 0.0F};
};

struct MeshAsset
{
    std::string id;
    std::vector<SubMesh> subMeshes;
    BoundingBox bounds;
};

struct CameraState
{
    Vec3 position{0.0F, 1.6F, -5.0F};
    Mat3 orientation{};
    float fovYDegrees = 60.0F;
    float projectionScale = 1.0F;
    float nearPlane = 0.15F;
    float farPlane = 1200.0F;
    std::int32_t cameraMode = 0;
    bool lookBehind = false;
    bool orientationValid = false;
};

struct CarInstance
{
    std::int32_t carIndex = -1;
    std::int32_t colorIndex = 0;
    Vec3 position{0.0F, 0.0F, 0.0F};
    Mat3 orientation{};
    float speedMetersPerSec = 0.0F;
    float rpm = 0.0F;
    float rpmMax = 8000.0F;
    float steeringRadians = 0.0F;
    float wheelSpinRadians = 0.0F;
    std::int32_t gear = 1;
    bool braking = false;
    bool headlightsOn = false;
    bool isPlayer = false;
};

struct EnvironmentState
{
    std::int32_t trackIndex = 0;
    bool nightMode = false;
    bool rainEnabled = false;
    bool fogEnabled = false;
    Vec3 fogColor{0.65F, 0.75F, 0.88F};
    float fogDensity = 0.0025F;
    Vec3 sunDirection{0.45F, 0.80F, 0.38F};
    Vec3 sunColor{1.0F, 0.96F, 0.88F};
    Vec3 skyTopColor{0.18F, 0.42F, 0.78F};
    Vec3 skyHorizonColor{0.72F, 0.82F, 0.92F};
};

struct SceneFrame
{
    std::uint64_t frameIndex = 0;
    bool inRace = false;
    CameraState camera{};
    std::vector<CarInstance> cars;
    EnvironmentState environment{};
};

PbrMaterial defaultMaterialForTag(MaterialTag tag);

}
