// Parallax's own 3D reconstruction engine: depth + colour frames in, triangle mesh out.
//
// The space is a hash map of 8x8x8 voxel blocks that grows wherever depth is seen. Every voxel holds
// a truncated signed distance to the surface (TSDF), a weight and a colour. The same code runs the
// live preview (about 4 cm voxels) and the finer rebuild after the scan (2 cm).
//
// Threads: every public method may be called from any thread. Meshing holds the lock only while it
// copies voxels, so a mesh thread hardly holds up Integrate().
//
// Derived from supereight2 (https://github.com/ethz-mrl/supereight2), see NOTICE.txt.
// SPDX-FileCopyrightText: 2016-2019 Emanuele Vespa
// SPDX-FileCopyrightText: 2020-2024 Smart Robotics Lab, Imperial College London, Technical University of Munich
// SPDX-FileCopyrightText: 2020-2021 Nils Funk
// SPDX-FileCopyrightText: 2021-2024 Sotiris Papatheodorou
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

namespace parallax {

struct Settings {
    float voxel = 0.04f;        // voxel size (m)
    float truncation = 0;       // half-width of the band around the surface that is stored (m);
                                // 0 = 3 voxels, but at least 8 cm because of ARCore's depth noise
    float min_depth = 0.01f;    // nearer depth is ignored (m)
    float max_depth = 7.0f;     // farther depth makes no surface, it only clears the space before it (m)
    float max_weight = 20.0f;   // cap of a voxel's weight: lower forgets moved things sooner
    float sure_depth = 0;       // farther depth counts less, by (sure_depth / depth)^2, as a phone measures it less
                                // exactly (m); 0 = all depth counts the same
    bool clear_space = true;    // voxels the camera sees through move back to "empty", so moved things disappear
    int min_piece_vertices = 1; // MeshChangedBlocks leaves out loose pieces with fewer vertices; for that it may
                                // also return blocks next to the changed ones
    size_t max_blocks = 0;      // more blocks than this in memory: the ones farthest from the camera, and out of its
                                // view, wait in a temporary file until they are needed again. Changes no result.
                                // 0 = no limit; there is none either if the file can't be written
};

// Pinhole camera in pixels: u = fx * x / z + cx. Camera axes: x right, y down, z forward.
struct Camera {
    float fx = 0, fy = 0, cx = 0, cy = 0;
};

struct DepthMap {
    Camera camera;
    int width = 0, height = 0;
    std::vector<float> depth;   // metres along z; 0 = no depth
    std::vector<float> weight;  // how much each depth counts (ARCore's confidence, 0..1)
};

// A view of the caller's pixels, only read during Integrate(). data == nullptr: no colour.
struct ColourImage {
    Camera camera;
    const uint8_t* data = nullptr;  // first pixel of the top row; bytes r, g, b, ...
    int width = 0, height = 0;
    int stride = 0;                 // bytes from one row to the next one down (negative: bottom-up image)
    int pixel_bytes = 3;
    bool extend = false;            // what lies beside the image gets its nearest pixel, until it is really seen
};

struct Mesh {
    std::vector<glm::vec3> vertices;    // world frame (m)
    std::vector<glm::vec3> normals;     // unit length, pointing out of the surface
    std::vector<glm::u8vec4> colours;   // r, g, b; a = 0: this surface was never seen by the colour image
    std::vector<glm::uvec3> triangles;  // counter-clockwise seen from outside
};

using BlockIndex = glm::ivec3;
struct BlockMesh {
    BlockIndex block;
    Mesh mesh;  // empty: nothing there (any more)
};
struct BlockHash {
    size_t operator()(const BlockIndex& b) const {
        return (size_t)b.x * 73856093u ^ (size_t)b.y * 19349669u ^ (size_t)b.z * 83492791u;
    }
};

// Turns the points of one depth image (x, y, z in the camera frame, w = weight) back into that image.
// The points must be samples of one regular pixel grid, as ARCore's depth and the AI depth are;
// integrate them as two frames, not mixed. `camera` is the camera the points were made with, at any
// resolution. Points of no regular grid (tracked features) give a coarse image, about one pixel per point.
DepthMap DepthFromPoints(const glm::vec4* points, size_t count, const Camera& camera);

// The depth image of a mesh as `camera` sees it; 0 = nothing there.
std::vector<float> DrawDepth(const Mesh& mesh, const glm::mat4& world_to_camera, const Camera& camera, int width, int height);

// Removes the error that one frame's depth has as a whole (phone depth is often a few percent off, differently
// in every frame), which otherwise leaves waves and double walls: moves the depth by a smooth factor towards
// a model made of all frames. For a rebuild after the scan: fuse all, FullMesh(), Clear(), align and fuse again.
void AlignToModel(DepthMap& depth, const Mesh& model, const glm::mat4& camera_to_world);

class Engine {
public:
    explicit Engine(const Settings& settings);
    ~Engine();

    // Fuses one frame. Depth and colour share the pose (camera to world), as ARCore's do. Also clears
    // space: voxels the camera sees through move back towards "empty".
    void Integrate(const DepthMap& depth, const ColourImage& colour, const glm::mat4& camera_to_world);

    // The new meshes of all blocks whose surface may have changed since the last call, for a preview.
    // They all show the same moment and share identical border vertices, so replacing exactly these
    // blocks leaves no cracks. A change of colour alone does not count. Left as they are, because it
    // hardly shows: normals at the border of an unchanged block can be slightly old, and at the edge of
    // the map a single triangle can come late.
    std::vector<BlockMesh> MeshChangedBlocks();

    // How a frame fits to the map from a camera pose, without fusing it: looks at every third point in both directions.
    struct Fit {
        int points = 0;  // looked at
        int known = 0;   // of them where the map has seen something, a surface or free space
        int close = 0;   // of them on a surface: at most 9 cm from it, 6 cm with 2 cm voxels
        static constexpr float kFarthest = 0.08f;
        double distance = 0;  // of the known ones to the surface, added up; each counts kFarthest at most
        glm::vec3 middle = glm::vec3(0);  // of the points looked at
    };
    Fit Compare(const DepthMap& depth, const glm::mat4& camera_to_world) const;

    // Everything as one mesh with shared vertices; connected pieces smaller than min_piece_area (m2)
    // are left out. Call it while no frame is being fused, or block borders may not match. Takes the whole
    // map into memory, whatever max_blocks says.
    Mesh FullMesh(float min_piece_area = 0.005f) const;

    void Clear();  // the removed blocks count as changed

    size_t BlockCount() const;
    size_t MemoryBytes() const;  // without the blocks in the file

    static constexpr int kSide = 8;  // voxels per block edge

private:
    struct Block;
    struct Samples;
    bool Usable(float depth, float weight) const;
    Block* Find(const BlockIndex& index) const;  // takes it out of the file if it is there
    void Allocate(const DepthMap& depth, const glm::mat4& camera_to_world);
    void StoreBlocks(std::vector<std::pair<float, BlockIndex>>& unseen);
    void Update(Block& block, const DepthMap& depth, const ColourImage& colour, const glm::mat4& world_to_camera);
    bool CopySamples(const BlockIndex& index, Samples& out) const;
    static void Extract(const Samples& samples, float voxel, Mesh& mesh, std::vector<uint64_t>* edge_ids);

    const Settings settings_;
    mutable std::mutex mutex_;  // guards everything below
    mutable std::unordered_map<BlockIndex, std::unique_ptr<Block>, BlockHash> blocks_;
    mutable std::unordered_map<BlockIndex, long, BlockHash> stored_;  // the blocks in the file, and where
    mutable std::vector<long> free_places_;                           // in the file
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> file_{nullptr, &std::fclose};
    bool can_store_ = true;
    std::unordered_set<BlockIndex, BlockHash> changed_;
    std::unordered_set<uint64_t> left_out_;  // vertices in the sides of blocks (edge ids) that belong to small pieces
};

}  // namespace parallax
