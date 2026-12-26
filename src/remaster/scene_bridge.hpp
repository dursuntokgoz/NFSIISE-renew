#pragma once

#include <cstdint>
#include <mutex>

#include "remaster/scene_types.hpp"

namespace nfs::remaster {

/* Bridges live game telemetry from the ported NFS2SE engine (cockpit hooks,
 * widescreen projection hooks, Glide fog/swap events) into a clean per-frame
 * 3D SceneFrame snapshot consumed by the PBR remaster renderer. */
class SceneBridge
{
public:
    SceneBridge() = default;

    void onRaceTelemetry(
        std::int32_t carIndex,
        std::int32_t colorIndex,
        std::int32_t speedFixed,
        std::int32_t rpm,
        std::int32_t rpmMax,
        std::int32_t steering,
        std::int32_t gear,
        std::int32_t cameraMode,
        bool lookBehind);

    void onCameraOrientationFixed16(const std::int32_t matrix[9]);
    void onProjectionScale(float scale);
    void onFogState(bool enabled, float red, float green, float blue);
    void onEnvironmentFlags(std::int32_t trackIndex, bool nightMode, bool rainEnabled);
    void onCarWorldTransform(std::size_t slot, const Vec3& position, const Mat3& orientation, bool braking);
    void onCameraWorldPosition(const Vec3& position);

    /* Finalizes the current frame snapshot on bufferSwap(). If no race
     * telemetry arrived during the frame, inRace transitions to false. */
    void onFrameSwap();

    void reset();
    SceneFrame snapshot() const;

private:
    mutable std::mutex m_mutex;
    SceneFrame m_building{};
    SceneFrame m_published{};
    bool m_sawRaceThisFrame = false;
    float m_accumulatedWheelSpin = 0.0F;
    float m_lastSpeed = 0.0F;
};

SceneBridge& sceneBridge();

}
