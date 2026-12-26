#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>

#include "remaster/scene_types.hpp"

namespace nfs::remaster {

/* Parses an Electronic Arts NFS II / NFS II SE .geo 3D car model buffer into a
 * PBR-ready MeshAsset with classified materials, smooth normals, and tangents. */
std::optional<MeshAsset> parseGeoCarBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error);

/* Loads a .geo car model from disk. */
std::optional<MeshAsset> loadGeoCarFile(const std::filesystem::path& path, std::string& error);

/* Builds a clean multi-part procedural sports car MeshAsset (body, glass
 * cabin, headlights, taillights, 4 wheels) for unit testing and fallback. */
MeshAsset buildFallbackSportsCarMesh(std::string_view assetId = "fallback_car");

}
