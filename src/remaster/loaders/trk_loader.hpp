#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "remaster/scene_types.hpp"

namespace nfs::remaster {

struct TrackBlockNode
{
    Vec3 center;
    float roadHalfWidth = 6.5F;
    float shoulderWidth = 10.0F;
    float bankingRadians = 0.0F;
};

/* Builds a 3D track MeshAsset (asphalt ribbon + terrain shoulders) from a
 * sequence of track spine nodes with smooth normals and UVs. */
MeshAsset buildTrackMeshFromSpline(std::span<const TrackBlockNode> nodes, bool closedLoop, std::string_view assetId);

/* Parses an NFS II SE .trk binary buffer (TRK header + road spline blocks) into
 * a PBR-ready 3D MeshAsset. */
std::optional<MeshAsset> parseTrkBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error);

/* Loads a .trk track file from disk. */
std::optional<MeshAsset> loadTrkFile(const std::filesystem::path& path, std::string& error);

/* Builds a scenic curved test circuit MeshAsset for unit testing and PBR demos. */
MeshAsset buildFallbackTrackMesh(std::string_view assetId = "fallback_track");

}
