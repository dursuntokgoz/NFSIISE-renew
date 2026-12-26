#include "remaster/scene_bridge.hpp"

#include <algorithm>
#include <cmath>

namespace nfs::remaster {

PbrMaterial defaultMaterialForTag(MaterialTag tag)
{
    PbrMaterial mat;
    mat.tag = tag;
    switch (tag)
    {
    case MaterialTag::CarPaint:
        mat.baseColor = {0.82F, 0.09F, 0.09F, 1.0F};
        mat.metallic = 0.65F;
        mat.roughness = 0.22F;
        mat.clearcoat = 1.0F;
        mat.clearcoatRoughness = 0.06F;
        break;
    case MaterialTag::Glass:
        mat.baseColor = {0.08F, 0.12F, 0.16F, 0.45F};
        mat.metallic = 0.05F;
        mat.roughness = 0.05F;
        mat.clearcoat = 1.0F;
        mat.clearcoatRoughness = 0.02F;
        mat.transparent = true;
        break;
    case MaterialTag::Chrome:
        mat.baseColor = {0.92F, 0.93F, 0.95F, 1.0F};
        mat.metallic = 1.0F;
        mat.roughness = 0.12F;
        break;
    case MaterialTag::Rubber:
        mat.baseColor = {0.10F, 0.10F, 0.11F, 1.0F};
        mat.metallic = 0.0F;
        mat.roughness = 0.85F;
        break;
    case MaterialTag::Headlight:
        mat.baseColor = {1.0F, 0.97F, 0.88F, 1.0F};
        mat.metallic = 0.1F;
        mat.roughness = 0.08F;
        mat.emissive = {3.5F, 3.3F, 2.7F};
        break;
    case MaterialTag::Taillight:
        mat.baseColor = {0.85F, 0.05F, 0.05F, 1.0F};
        mat.metallic = 0.1F;
        mat.roughness = 0.12F;
        mat.emissive = {2.4F, 0.12F, 0.08F};
        break;
    case MaterialTag::Interior:
        mat.baseColor = {0.14F, 0.14F, 0.15F, 1.0F};
        mat.metallic = 0.05F;
        mat.roughness = 0.72F;
        break;
    case MaterialTag::Asphalt:
        mat.baseColor = {0.22F, 0.22F, 0.24F, 1.0F};
        mat.metallic = 0.0F;
        mat.roughness = 0.78F;
        break;
    case MaterialTag::Terrain:
        mat.baseColor = {0.26F, 0.34F, 0.20F, 1.0F};
        mat.metallic = 0.0F;
        mat.roughness = 0.92F;
        break;
    case MaterialTag::Foliage:
        mat.baseColor = {0.18F, 0.36F, 0.14F, 1.0F};
        mat.metallic = 0.0F;
        mat.roughness = 0.88F;
        mat.doubleSided = true;
        break;
    case MaterialTag::Building:
        mat.baseColor = {0.58F, 0.56F, 0.54F, 1.0F};
        mat.metallic = 0.05F;
        mat.roughness = 0.75F;
        break;
    case MaterialTag::Sky:
        mat.baseColor = {0.45F, 0.68F, 0.95F, 1.0F};
        mat.metallic = 0.0F;
        mat.roughness = 1.0F;
        break;
    case MaterialTag::Unknown:
    default:
        mat.baseColor = {0.75F, 0.75F, 0.75F, 1.0F};
        mat.metallic = 0.0F;
        mat.roughness = 0.65F;
        break;
    }
    return mat;
}

void SceneBridge::onRaceTelemetry(
    std::int32_t carIndex,
    std::int32_t colorIndex,
    std::int32_t speedFixed,
    std::int32_t rpm,
    std::int32_t rpmMax,
    std::int32_t steering,
    std::int32_t gear,
    std::int32_t cameraMode,
    bool lookBehind)
{
    std::scoped_lock lock(m_mutex);

    if (carIndex < 0)
    {
        return;
    }

    m_sawRaceThisFrame = true;
    m_building.inRace = true;
    m_building.camera.cameraMode = cameraMode;
    m_building.camera.lookBehind = lookBehind;

    if (m_building.cars.empty())
    {
        m_building.cars.emplace_back();
    }

    CarInstance& player = m_building.cars[0];
    player.isPlayer = true;
    player.carIndex = carIndex;
    player.colorIndex = colorIndex;
    /* NFS2SE stores speed in 16.16 fixed-point internal units; convert to m/s approximation. */
    const float speedMs = static_cast<float>(speedFixed) / 65536.0F;
    player.braking = (m_lastSpeed - speedMs) > 0.35F && speedMs > 1.0F;
    m_lastSpeed = speedMs;
    player.speedMetersPerSec = speedMs;
    player.rpm = static_cast<float>(std::max(0, rpm));
    player.rpmMax = rpmMax > 0 ? static_cast<float>(rpmMax) : 8000.0F;
    /* Steering range is approximately -128..+128; map to +/-0.45 rad (~26 deg). */
    player.steeringRadians = std::clamp(static_cast<float>(steering) / 128.0F, -1.0F, 1.0F) * 0.45F;
    m_accumulatedWheelSpin += speedMs * (1.0F / 60.0F) / 0.34F;
    player.wheelSpinRadians = m_accumulatedWheelSpin;
    player.gear = gear;
    player.headlightsOn = m_building.environment.nightMode;
}

void SceneBridge::onCameraOrientationFixed16(const std::int32_t matrix[9])
{
    if (matrix == nullptr)
    {
        return;
    }

    std::scoped_lock lock(m_mutex);
    constexpr float INV_FIXED16 = 1.0F / 65536.0F;

    Vec3 right{
        static_cast<float>(matrix[0]) * INV_FIXED16,
        static_cast<float>(matrix[1]) * INV_FIXED16,
        static_cast<float>(matrix[2]) * INV_FIXED16,
    };
    Vec3 up{
        static_cast<float>(matrix[3]) * INV_FIXED16,
        static_cast<float>(matrix[4]) * INV_FIXED16,
        static_cast<float>(matrix[5]) * INV_FIXED16,
    };
    Vec3 forward{
        static_cast<float>(matrix[6]) * INV_FIXED16,
        static_cast<float>(matrix[7]) * INV_FIXED16,
        static_cast<float>(matrix[8]) * INV_FIXED16,
    };

    right = normalize(right);
    up = normalize(up);
    forward = normalize(forward);

    m_building.camera.orientation.m = {
        right.x, right.y, right.z,
        up.x, up.y, up.z,
        forward.x, forward.y, forward.z,
    };
    m_building.camera.orientationValid = true;
}

void SceneBridge::onProjectionScale(float scale)
{
    if (!(scale > 0.01F))
    {
        return;
    }

    std::scoped_lock lock(m_mutex);
    m_building.camera.projectionScale = scale;
}

void SceneBridge::onFogState(bool enabled, float red, float green, float blue)
{
    std::scoped_lock lock(m_mutex);
    m_building.environment.fogEnabled = enabled;
    m_building.environment.fogColor = {red, green, blue};
    /* Heuristic: very dark fog color indicates night mode if not explicitly set. */
    const float luma = 0.2126F * red + 0.7152F * green + 0.0722F * blue;
    if (enabled && luma < 0.08F)
    {
        m_building.environment.nightMode = true;
    }
}

void SceneBridge::onEnvironmentFlags(std::int32_t trackIndex, bool nightMode, bool rainEnabled)
{
    std::scoped_lock lock(m_mutex);
    m_building.environment.trackIndex = trackIndex;
    m_building.environment.nightMode = nightMode;
    m_building.environment.rainEnabled = rainEnabled;
}

void SceneBridge::onCarWorldTransform(std::size_t slot, const Vec3& position, const Mat3& orientation, bool braking)
{
    std::scoped_lock lock(m_mutex);
    if (slot >= m_building.cars.size())
    {
        m_building.cars.resize(slot + 1);
    }
    m_building.cars[slot].position = position;
    m_building.cars[slot].orientation = orientation;
    m_building.cars[slot].braking = braking;
}

void SceneBridge::onCameraWorldPosition(const Vec3& position)
{
    std::scoped_lock lock(m_mutex);
    m_building.camera.position = position;
}

void SceneBridge::onFrameSwap()
{
    std::scoped_lock lock(m_mutex);
    m_building.inRace = m_sawRaceThisFrame;
    ++m_building.frameIndex;
    m_published = m_building;
    m_sawRaceThisFrame = false;
}

void SceneBridge::reset()
{
    std::scoped_lock lock(m_mutex);
    m_building = SceneFrame{};
    m_published = SceneFrame{};
    m_sawRaceThisFrame = false;
    m_accumulatedWheelSpin = 0.0F;
    m_lastSpeed = 0.0F;
}

SceneFrame SceneBridge::snapshot() const
{
    std::scoped_lock lock(m_mutex);
    return m_published;
}

SceneBridge& sceneBridge()
{
    static SceneBridge instance;
    return instance;
}

}
