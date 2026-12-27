#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "remaster/loaders/fsh_loader.hpp"
#include "remaster/scene_types.hpp"

namespace nfs::remaster {

/* Parses an Electronic Arts NFS II / NFS II SE PC .geo 3D car model buffer
 * (adapted from OpenNFS / LibOpenNFS MIT) into a PBR-ready MeshAsset with
 * classified materials, companion QFS/FSH textures, smooth normals, and tangents. */
std::optional<MeshAsset> parseGeoCarBuffer(
    std::span<const std::uint8_t> bytes,
    std::string_view assetId,
    const FshArchiveData* textureArchive,
    std::string& error);

/* Convenience overload without companion texture archive. */
std::optional<MeshAsset> parseGeoCarBuffer(
    std::span<const std::uint8_t> bytes,
    std::string_view assetId,
    std::string& error);

/* Loads a .geo car model from disk and automatically loads companion .qfs/.fsh
 * car textures (with NFS2 CarMaterials paint-channel decoding) when present. */
std::optional<MeshAsset> loadGeoCarFile(const std::filesystem::path& path, std::string& error);

/* Builds a clean multi-part procedural sports car MeshAsset (body, glass
 * cabin, headlights, taillights, 4 wheels) for unit testing and fallback. */
MeshAsset buildFallbackSportsCarMesh(std::string_view assetId = "fallback_car");

}
