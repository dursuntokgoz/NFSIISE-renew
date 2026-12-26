#pragma once

#include <cstdint>
#include <vector>

#include "remaster/scene_types.hpp"

namespace nfs::remaster {

/* Computes angle-thresholded smooth vertex normals so curved car body panels
 * shade smoothly while sharp body lines remain crisp. */
void computeSmoothNormals(std::vector<PbrVertex>& vertices, const std::vector<std::uint32_t>& indices, float creaseAngleDegrees = 45.0F);

/* Computes Gram-Schmidt orthogonalized vertex tangents (xyz + handedness w)
 * from triangle positions and UV coordinates for PBR normal mapping. */
void computeTangents(std::vector<PbrVertex>& vertices, const std::vector<std::uint32_t>& indices);

/* Computes axis-aligned bounding box for a vertex list. */
BoundingBox computeBounds(const std::vector<PbrVertex>& vertices);

/* Computes smooth normals, tangents, and bounds for every submesh in an asset. */
void finalizeMeshAsset(MeshAsset& asset, float creaseAngleDegrees = 45.0F);

}
