#include "remaster/loaders/gltf_loader.hpp"

#include "remaster/geometry_utils.hpp"
#include "remaster/loaders/geo_loader.hpp"
#include "remaster/loaders/trk_loader.hpp"
#include "win32/path.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#define CGLTF_IMPLEMENTATION
#include "third_party/cgltf/cgltf.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace nfs::remaster {

namespace {

std::string toLowerCopy(std::string_view input)
{
    std::string out(input);
    for (char& ch : out)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

MaterialTag inferTagFromName(std::string_view name)
{
    const std::string lower = toLowerCopy(name);
    if (lower.find("glass") != std::string::npos || lower.find("window") != std::string::npos)
    {
        return MaterialTag::Glass;
    }
    if (lower.find("wheel") != std::string::npos || lower.find("tire") != std::string::npos)
    {
        return MaterialTag::Rubber;
    }
    if (lower.find("chrome") != std::string::npos || lower.find("rim") != std::string::npos)
    {
        return MaterialTag::Chrome;
    }
    if (lower.find("headlight") != std::string::npos)
    {
        return MaterialTag::Headlight;
    }
    if (lower.find("taillight") != std::string::npos || lower.find("brake") != std::string::npos)
    {
        return MaterialTag::Taillight;
    }
    if (lower.find("asphalt") != std::string::npos || lower.find("road") != std::string::npos)
    {
        return MaterialTag::Asphalt;
    }
    return MaterialTag::CarPaint;
}

PbrMaterial extractMaterial(const cgltf_material* gltfMat, std::string_view meshName)
{
    const std::string matName = (gltfMat != nullptr && gltfMat->name != nullptr) ? gltfMat->name : std::string(meshName);
    PbrMaterial mat = defaultMaterialForTag(inferTagFromName(matName));
    if (gltfMat == nullptr)
    {
        return mat;
    }

    if (gltfMat->has_pbr_metallic_roughness)
    {
        const auto& pbr = gltfMat->pbr_metallic_roughness;
        mat.baseColor = {
            pbr.base_color_factor[0],
            pbr.base_color_factor[1],
            pbr.base_color_factor[2],
            pbr.base_color_factor[3],
        };
        mat.metallic = pbr.metallic_factor;
        mat.roughness = pbr.roughness_factor;
    }
    if (gltfMat->has_clearcoat)
    {
        mat.clearcoat = gltfMat->clearcoat.clearcoat_factor;
        mat.clearcoatRoughness = gltfMat->clearcoat.clearcoat_roughness_factor;
    }
    mat.emissive = {
        gltfMat->emissive_factor[0],
        gltfMat->emissive_factor[1],
        gltfMat->emissive_factor[2],
    };
    mat.doubleSided = gltfMat->double_sided != 0;
    mat.transparent = gltfMat->alpha_mode == cgltf_alpha_mode_blend;
    return mat;
}

}

std::optional<MeshAsset> parseGltfBuffer(std::span<const std::uint8_t> bytes, std::string_view assetId, std::string& error)
{
    if (bytes.empty())
    {
        error = "empty glTF buffer";
        return std::nullopt;
    }

    cgltf_options options{};
    cgltf_data* data = nullptr;
    const cgltf_result parsed = cgltf_parse(&options, bytes.data(), bytes.size(), &data);
    if (parsed != cgltf_result_success || data == nullptr)
    {
        error = "cgltf_parse failed";
        return std::nullopt;
    }

    const cgltf_result buffersLoaded = cgltf_load_buffers(&options, data, nullptr);
    if (buffersLoaded != cgltf_result_success)
    {
        cgltf_free(data);
        error = "cgltf_load_buffers failed (external .bin not supported in buffer mode; use .glb)";
        return std::nullopt;
    }

    MeshAsset asset;
    asset.id = std::string(assetId);
    bool needsNormalGen = false;

    for (cgltf_size m = 0; m < data->meshes_count; ++m)
    {
        const cgltf_mesh& mesh = data->meshes[m];
        const std::string meshName = mesh.name != nullptr ? mesh.name : ("mesh_" + std::to_string(m));
        const std::string lowerName = toLowerCopy(meshName);

        for (cgltf_size p = 0; p < mesh.primitives_count; ++p)
        {
            const cgltf_primitive& prim = mesh.primitives[p];
            if (prim.type != cgltf_primitive_type_triangles)
            {
                continue;
            }

            const cgltf_accessor* posAcc = nullptr;
            const cgltf_accessor* normAcc = nullptr;
            const cgltf_accessor* uvAcc = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a)
            {
                if (prim.attributes[a].type == cgltf_attribute_type_position)
                {
                    posAcc = prim.attributes[a].data;
                }
                else if (prim.attributes[a].type == cgltf_attribute_type_normal)
                {
                    normAcc = prim.attributes[a].data;
                }
                else if (prim.attributes[a].type == cgltf_attribute_type_texcoord && prim.attributes[a].index == 0)
                {
                    uvAcc = prim.attributes[a].data;
                }
            }

            if (posAcc == nullptr || posAcc->count == 0)
            {
                continue;
            }

            SubMesh sub;
            sub.name = meshName;
            sub.material = extractMaterial(prim.material, meshName);
            sub.isWheel = lowerName.find("wheel") != std::string::npos || lowerName.find("tire") != std::string::npos;
            sub.isFrontWheel = sub.isWheel && (lowerName.find("front") != std::string::npos || lowerName.find("_fl") != std::string::npos || lowerName.find("_fr") != std::string::npos);

            sub.vertices.resize(posAcc->count);
            for (cgltf_size v = 0; v < posAcc->count; ++v)
            {
                cgltf_float pos[3] = {0.0F, 0.0F, 0.0F};
                cgltf_accessor_read_float(posAcc, v, pos, 3);
                sub.vertices[v].position = {pos[0], pos[1], pos[2]};
                sub.vertices[v].color = sub.material.baseColor;

                if (normAcc != nullptr && v < normAcc->count)
                {
                    cgltf_float n[3] = {0.0F, 1.0F, 0.0F};
                    cgltf_accessor_read_float(normAcc, v, n, 3);
                    sub.vertices[v].normal = normalize({n[0], n[1], n[2]});
                }
                else
                {
                    needsNormalGen = true;
                }

                if (uvAcc != nullptr && v < uvAcc->count)
                {
                    cgltf_float uv[2] = {0.0F, 0.0F};
                    cgltf_accessor_read_float(uvAcc, v, uv, 2);
                    sub.vertices[v].uv = {uv[0], uv[1]};
                }
            }

            if (prim.indices != nullptr && prim.indices->count > 0)
            {
                sub.indices.resize(prim.indices->count);
                for (cgltf_size i = 0; i < prim.indices->count; ++i)
                {
                    sub.indices[i] = static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, i));
                }
            }
            else
            {
                sub.indices.resize(posAcc->count);
                for (cgltf_size i = 0; i < posAcc->count; ++i)
                {
                    sub.indices[i] = static_cast<std::uint32_t>(i);
                }
            }

            if (needsNormalGen)
            {
                computeSmoothNormals(sub.vertices, sub.indices, 45.0F);
            }
            computeTangents(sub.vertices, sub.indices);
            sub.bounds = computeBounds(sub.vertices);
            if (sub.bounds.valid)
            {
                sub.pivot = (sub.bounds.min + sub.bounds.max) * 0.5F;
            }
            asset.subMeshes.push_back(std::move(sub));
        }
    }

    cgltf_free(data);

    if (asset.subMeshes.empty())
    {
        error = "glTF contained no triangle meshes";
        return std::nullopt;
    }

    /* Aggregate total bounds. */
    BoundingBox total = asset.subMeshes[0].bounds;
    for (const SubMesh& sub : asset.subMeshes)
    {
        if (!sub.bounds.valid)
        {
            continue;
        }
        if (!total.valid)
        {
            total = sub.bounds;
            continue;
        }
        total.min.x = std::min(total.min.x, sub.bounds.min.x);
        total.min.y = std::min(total.min.y, sub.bounds.min.y);
        total.min.z = std::min(total.min.z, sub.bounds.min.z);
        total.max.x = std::max(total.max.x, sub.bounds.max.x);
        total.max.y = std::max(total.max.y, sub.bounds.max.y);
        total.max.z = std::max(total.max.z, sub.bounds.max.z);
    }
    asset.bounds = total;
    return asset;
}

std::optional<MeshAsset> loadGltfFile(const std::filesystem::path& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        error = "cannot open glTF file: " + path.string();
        return std::nullopt;
    }

    std::vector<std::uint8_t> bytes(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    if (file.bad())
    {
        error = "failed reading glTF file: " + path.string();
        return std::nullopt;
    }

    return parseGltfBuffer(bytes, path.stem().string(), error);
}

MeshAsset loadCarAssetWithFallback(
    std::string_view carId,
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& gameDataRoot)
{
    std::error_code ec;
    const std::filesystem::path glbPath = nfs::win32::resolvePath(assetsRoot / "cars" / (std::string(carId) + ".glb"));
    if (std::filesystem::is_regular_file(glbPath, ec))
    {
        std::string error;
        if (auto glb = loadGltfFile(glbPath, error))
        {
            return std::move(*glb);
        }
    }

    for (const std::filesystem::path& rawCandidate : {
             gameDataRoot / "carmodel" / "pc" / (std::string(carId) + ".geo"),
             gameDataRoot / "carmodel" / (std::string(carId) + ".geo"),
         })
    {
        const std::filesystem::path candidate = nfs::win32::resolvePath(rawCandidate);
        if (std::filesystem::is_regular_file(candidate, ec))
        {
            std::string error;
            if (auto geo = loadGeoCarFile(candidate, error))
            {
                return std::move(*geo);
            }
        }
    }

    return buildFallbackSportsCarMesh(carId);
}

MeshAsset loadTrackAssetWithFallback(
    std::string_view trackId,
    const std::filesystem::path& assetsRoot,
    const std::filesystem::path& gameDataRoot)
{
    std::error_code ec;
    const std::filesystem::path glbPath = nfs::win32::resolvePath(assetsRoot / "tracks" / (std::string(trackId) + ".glb"));
    if (std::filesystem::is_regular_file(glbPath, ec))
    {
        std::string error;
        if (auto glb = loadGltfFile(glbPath, error))
        {
            return std::move(*glb);
        }
    }

    for (const std::filesystem::path& rawCandidate : {
             gameDataRoot / "tracks" / "se" / (std::string(trackId) + ".trk"),
             gameDataRoot / "tracks" / "pc" / (std::string(trackId) + ".trk"),
             gameDataRoot / "tracks" / (std::string(trackId) + ".trk"),
         })
    {
        const std::filesystem::path candidate = nfs::win32::resolvePath(rawCandidate);
        if (std::filesystem::is_regular_file(candidate, ec))
        {
            std::string error;
            if (auto trk = loadTrkFile(candidate, error))
            {
                return std::move(*trk);
            }
        }
    }

    return buildFallbackTrackMesh(trackId);
}

}
