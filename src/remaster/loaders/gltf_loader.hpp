#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "remaster/scene_types.hpp"

namespace nfs::remaster {

/* Parses a glTF 2.0 / binary GLB buffer into a PBR-ready MeshAsset with full
 * metallic-roughness materials, smooth normals, tangents, and wheel tagging. */
std::optional<MeshAsset> parseGltfBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error);

/* Loads a .glb or .gltf file from disk. */
std::optional<MeshAsset> loadGltfFile(const std::filesystem::path& path, std::string& error);

/* Resolves a car asset by priority:
 *   1) assets/cars/<carId>.glb (modern high-poly replacement)
 *   2) gamedata/carmodel/<carId>.geo (original 1997 car geometry)
 *   3) procedural fallback sports car mesh */
MeshAsset loadCarAssetWithFallback(
    std::string_view carId,
    const std::filesystem::path& assetsRoot = "assets",
    const std::filesystem::path& gameDataRoot = "gamedata");

/* Resolves a track asset by priority:
 *   1) assets/tracks/<trackId>.glb (modern 3D track replacement)
 *   2) gamedata/tracks/<trackId>.trk (original NFS II SE track spline)
 *   3) procedural fallback scenic circuit mesh */
MeshAsset loadTrackAssetWithFallback(
    std::string_view trackId,
    const std::filesystem::path& assetsRoot = "assets",
    const std::filesystem::path& gameDataRoot = "gamedata");

}
