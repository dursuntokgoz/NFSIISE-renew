#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "remaster/loaders/fsh_loader.hpp"
#include "remaster/scene_types.hpp"

namespace nfs::remaster {

struct TrackBlockNode
{
    Vec3 center;
    float roadHalfWidth = 6.5F;
    float shoulderWidth = 10.0F;
    float bankingRadians = 0.0F;
};

/* NFS2 COL XBID=2 texture mapping record (LibOpenNFS MIT). */
struct Nfs2ColTextureRecord
{
    std::uint16_t texNumber = 0;
    std::uint16_t alignmentData = 0;
};

/* Parsed companion .col ("COLL" v11) track data (texture table + global structures). */
struct Nfs2ColData
{
    std::vector<Nfs2ColTextureRecord> textureTable;
    std::vector<SubMesh> globalStructures;
};

/* Computes 6 quad-triangulated UV coordinates from NFS2 COL alignmentData
 * mirror/rotation flags (adapted from OpenNFS/LibOpenNFS TextureMapping.h MIT). */
std::array<Vec2, 6> computeNfs2TrackUVs(std::uint16_t alignmentData);

/* Parses an NFS II SE .col ("COLL" v11) file buffer into texture mappings and
 * global roadside structures. */
std::optional<Nfs2ColData> parseColBuffer(
    std::span<const std::uint8_t> bytes,
    const FshArchiveData* textureArchive,
    std::string& error);

/* Builds a 3D track MeshAsset (asphalt ribbon + terrain shoulders) from a
 * sequence of track spine nodes with smooth normals and UVs. */
MeshAsset buildTrackMeshFromSpline(std::span<const TrackBlockNode> nodes, bool closedLoop, std::string_view assetId);

/* Parses an NFS II SE .trk binary buffer (authentic "TRAC" SuperBlock/TrackBlock
 * + roadside structures adapted from OpenNFS/LibOpenNFS MIT, or simplified "TRK"
 * spline format) into a PBR-ready 3D MeshAsset with optional .col and .qfs data. */
std::optional<MeshAsset> parseTrkBuffer(
    std::span<const std::uint8_t> bytes,
    std::string_view assetId,
    const Nfs2ColData* colData,
    const FshArchiveData* textureArchive,
    std::string& error);

/* Convenience overload without companion .col/.qfs data. */
std::optional<MeshAsset> parseTrkBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error);

/* Loads a .trk track file from disk and automatically loads companion .col and
 * .qfs/.fsh texture archives when present. */
std::optional<MeshAsset> loadTrkFile(const std::filesystem::path& path, std::string& error);

/* Builds a scenic curved test circuit MeshAsset for unit testing and PBR demos. */
MeshAsset buildFallbackTrackMesh(std::string_view assetId = "fallback_track");

}
