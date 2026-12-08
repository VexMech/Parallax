// Replays a scan dataset into supereight2 (TSDF with colour, single- or multi-resolution).
//
// supereight2 integrates depth IMAGES (projective, voxel-centric update), not point lists. The .pcl
// points of a frame are ARCore's depth image samples: projected with the frame's colour intrinsics
// they lie on an exact grid (about 14.45 colour px across, 12.0 px down: ARCore's 160x90 depth
// image). The harness fits that grid per frame (pitch = median gap between distinct sample
// columns/rows, phase = circular mean) and rebuilds the depth image losslessly: one pixel per
// sample, depth = z (supereight2's pinhole measurement), 0 where ARCore gave no point. Its pinhole
// camera has the colour camera's pose and fx_d = fx / pitch_u, fy_d = fy / pitch_v.
// Colour: the full 1080x1920 JPEG with the per-frame intrinsics from .tms, pose = COLOR_CAMERA.
//
// Stock supereight2 adds weight 1 per update (FieldData<TSDF>::update), so the ARCore confidence
// cannot weight a point without a patch; --min-conf drops points below a threshold instead.
//
// eval_se2 --dataset DIR --out PREFIX [--res 0.02] [--multi 1] [--trunc 3] [--max-weight 100]
//          [--min-conf 0] [--near 0.01] [--far 7] [--no-colour 1] [--verbose 1] [--incremental 1]
//          [--weighted 1] [--map-dim 64] [--repeat 1] [--csv 1] [--mesh-band-only 1]
// --weighted 1: the ARCore confidence of each point is its depth pixel's weight (needs
//   patches/supereight2-weights.patch; single-resolution only). Colour stays one count per update.
// --map-dim D: a fixed D-metre cube centred on the first camera position, as a live adapter must
//   use (default: the bounding box of all frames, which only an offline rebuild can know).
// --repeat N: replay the dataset N times in the same place (revisits: the map stops growing but
//   every frustum holds more allocated blocks). --csv 1: per-frame times and block counts.
// --incremental 1: after each frame, mesh the reported blocks plus their negative-side neighbours
//   and convert the triangles to a Tango3DR-style indexed mesh (welded vertices, vertex normals,
//   colours), all inside the timed extraction.
#include <se/supereight.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <limits>
#include "common.h"

using namespace eval;

static Eigen::Isometry3f toIso(const Mat4& m) {
    Eigen::Matrix4f M;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) M(r, c) = m.m[c][r];
    Eigen::Isometry3f T = Eigen::Isometry3f::Identity();
    // re-orthonormalise: the .mat values are printed with 6 decimals
    Eigen::JacobiSVD<Eigen::Matrix3f> svd(M.block<3, 3>(0, 0), Eigen::ComputeFullU | Eigen::ComputeFullV);
    T.linear() = svd.matrixU() * svd.matrixV().transpose();
    T.translation() = M.block<3, 1>(0, 3);
    return T;
}

// The sample grid along one image axis: coordinate = phase + pitch * index.
struct Grid { double pitch = 0, phase = 0; };
static Grid fitGrid(std::vector<double> x) {
    Grid g;
    std::sort(x.begin(), x.end());
    std::vector<double> centres, gaps;
    for (double v : x) if (centres.empty() || v - centres.back() > 0.5) centres.push_back(v);
    for (size_t i = 1; i < centres.size(); ++i) {
        double d = centres[i] - centres[i - 1];
        if (d > 2 && d < 40) gaps.push_back(d);
    }
    if (gaps.empty()) return g;
    std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
    g.pitch = gaps[gaps.size() / 2];
    double sx = 0, sy = 0;
    for (double v : centres) {
        double a = 2 * 3.14159265358979323846 * std::fmod(v, g.pitch) / g.pitch;
        sx += std::cos(a); sy += std::sin(a);
    }
    g.phase = std::atan2(sy, sx) / (2 * 3.14159265358979323846) * g.pitch;
    return g;
}

template<se::Res ResT>
int run(std::map<std::string, std::string>& a) {
    auto num = [&](const char* k, double d) { return a.count(k) ? atof(a[k].c_str()) : d; };
    typedef se::TSDFColMap<ResT> MapType;
    const float res = (float)num("res", 0.02);
    const float minConf = (float)num("min-conf", 0);
    const bool verbose = num("verbose", 0) != 0;
    Dataset ds(a["dataset"]);
    const std::string out = a["out"];
    int count = 0, width = 0, height = 0;
    double cx0, cy0, fx0, fy0;
    if (!ds.ReadState(count, width, height, cx0, cy0, fx0, fy0)) { fprintf(stderr, "no state.txt\n"); return 1; }
    ExportFrame exportFrame(ds.ReadYaw());
    Memory base = processMemory();
    Clock total;

    // Map extent: bounding box of all points in the world frame, plus a margin.
    Eigen::Vector3f lo = Eigen::Vector3f::Constant(1e9f), hi = Eigen::Vector3f::Constant(-1e9f);
    const float fixedDim = (float)num("map-dim", 0);
    Eigen::Vector3f firstCam = Eigen::Vector3f::Zero();
    bool haveFirst = false;
    for (int i = 0; i < count; ++i) {
        if (fixedDim > 0 && haveFirst) break;
        Mat4 pose;
        if (!ds.HasPose(i) || !ds.HasPointCloud(i) || !ds.ReadColorPose(i, pose)) continue;
        std::vector<Point> pts = ds.ReadPointCloud(i);
        Eigen::Isometry3f T = toIso(pose);
        Eigen::Vector3f t = T.translation();
        if (!haveFirst) { firstCam = t; haveFirst = true; }
        lo = lo.cwiseMin(t); hi = hi.cwiseMax(t);
        for (auto& p : pts) {
            if (p.z <= 0 || p.z > num("far", 7)) continue;
            Eigen::Vector3f w = T * Eigen::Vector3f(p.x, p.y, p.z);
            lo = lo.cwiseMin(w); hi = hi.cwiseMax(w);
        }
    }
    const float margin = 0.5f;
    typename MapType::Config mapConfig;
    float dim = (hi - lo).maxCoeff() + 2 * margin;
    mapConfig.dim = Eigen::Vector3f::Constant(dim);
    mapConfig.res = res;
    mapConfig.T_MW = Eigen::Isometry3f(Eigen::Translation3f(-(lo - Eigen::Vector3f::Constant(margin))));
    if (fixedDim > 0) {
        dim = fixedDim;
        mapConfig.dim = Eigen::Vector3f::Constant(dim);
        mapConfig.T_MW = Eigen::Isometry3f(Eigen::Translation3f(Eigen::Vector3f::Constant(dim / 2) - firstCam));
    }
    typename MapType::DataType::Config dataConfig;
    dataConfig.field.truncation_boundary_factor = (float)num("trunc", 3);
    dataConfig.field.max_weight = (float)num("max-weight", 100);
    MapType map(mapConfig, dataConfig);

    // Depth image: ARCore's grid plus a margin of 16 samples (index range differs a little per frame)
    const int margin_px = 16, dw = 90 + 2 * margin_px, dh = 160 + 2 * margin_px;
    se::Image<float> depth(dw, dh), weight(dw, dh);
    const bool weighted = num("weighted", 0) != 0;
    const int repeat = std::max(1, (int)num("repeat", 1));
    const bool csv = num("csv", 0) != 0;
    FILE* csvFile = csv ? fopen((out + ".csv").c_str(), "w") : nullptr;
    if (csvFile) fprintf(csvFile, "pass,frame,integrate_ms,extract_ms,reported_blocks,meshed_blocks,map_blocks\n");
    se::Image<se::RGB> colour(width, height);
    se::MapIntegrator integrator(map);

    int fused = 0, skipped = 0;
    long long points = 0, pixels = 0, collisions = 0, outside = 0;
    double pitch_u = 0, pitch_v = 0;
    double ms_read = 0, ms_fuse = 0, max_frame_ms = 0, ms_incr = 0;
    std::vector<double> fuse_ms, incr_ms, live_ms;  // per fused frame
    const bool incremental = num("incremental", 0) != 0;
    const bool bandOnly = num("mesh-band-only", 0) != 0;
    size_t max_mesh_blocks = 0;
    size_t max_updated = 0;
    double ms_weld = 0;
    for (int pass = 0; pass < repeat; ++pass)
    for (int i = 0; i < count; ++i) {
        Clock tr;
        Mat4 pose;
        if (!ds.HasPose(i) || !ds.HasPointCloud(i) || !ds.ReadColorPose(i, pose)) { skipped++; continue; }
        std::vector<Point> pts = ds.ReadPointCloud(i);
        FrameInfo info = ds.ReadFrameInfo(i);
        double cx = cx0, cy = cy0, fx = fx0, fy = fy0;
        if (info.count == 6) { cx = info.v[2]; cy = info.v[3]; fx = info.v[4]; fy = info.v[5]; }
        cv::Mat bgr = cv::imread(ds.FileName(i, ".jpg"), cv::IMREAD_COLOR);
        bool haveImage = !bgr.empty() && bgr.cols == width && bgr.rows == height && num("no-colour", 0) == 0;
        if (haveImage) {
            for (int y = 0; y < height; ++y) {
                const uint8_t* row = bgr.ptr<uint8_t>(y);
                for (int x = 0; x < width; ++x) colour(x, y) = se::RGB{row[3 * x + 2], row[3 * x + 1], row[3 * x]};
            }
        }
        ms_read += tr.ms();

        Clock tf;
        // rebuild ARCore's depth image from the points (see the header)
        std::vector<double> us, vs;
        for (auto& p : pts) if (p.z > 0) { us.push_back(fx * p.x / p.z + cx); vs.push_back(fy * p.y / p.z + cy); }
        Grid gu = fitGrid(us), gv = fitGrid(vs);
        if (gu.pitch <= 0 || gv.pitch <= 0) { skipped++; continue; }
        // index 0 at the smallest sample, then the margin
        double umin = 1e9, vmin = 1e9;
        for (size_t k = 0; k < us.size(); ++k) { umin = std::min(umin, us[k]); vmin = std::min(vmin, vs[k]); }
        const double i0 = std::round((umin - gu.phase) / gu.pitch) - margin_px;
        const double j0 = std::round((vmin - gv.phase) / gv.pitch) - margin_px;
        std::fill(depth.data(), depth.data() + depth.size(), 0.f);
        std::fill(weight.data(), weight.data() + weight.size(), 0.f);
        size_t k = 0;
        for (auto& p : pts) {
            if (p.z <= 0) continue;
            double u = us[k], v = vs[k];
            k++;
            if (p.conf < minConf) continue;
            int x = (int)std::lround((u - gu.phase) / gu.pitch - i0), y = (int)std::lround((v - gv.phase) / gv.pitch - j0);
            if (x < 0 || y < 0 || x >= dw || y >= dh) { outside++; continue; }
            float& d = depth(x, y);
            if (d != 0) collisions++;
            if (d == 0 || p.z < d) { d = p.z; weight(x, y) = p.conf; }
            points++;
        }
        for (size_t q = 0; q < depth.size(); ++q) pixels += depth.data()[q] > 0;
        se::PinholeCamera::Config dc;
        dc.width = dw; dc.height = dh;
        dc.near_plane = (float)num("near", 0.01);
        dc.far_plane = (float)num("far", 7);
        dc.fx = (float)(fx / gu.pitch); dc.fy = (float)(fy / gv.pitch);
        dc.cx = (float)((cx - gu.phase) / gu.pitch - i0); dc.cy = (float)((cy - gv.phase) / gv.pitch - j0);
        pitch_u += gu.pitch; pitch_v += gv.pitch;

        se::PinholeCamera::Config cc;
        cc.width = width; cc.height = height;
        cc.near_plane = (float)num("near", 0.01); cc.far_plane = (float)num("far", 7);
        cc.fx = (float)fx; cc.fy = (float)fy; cc.cx = (float)cx; cc.cy = (float)cy;
        const se::PinholeCamera depthSensor(dc), colourSensor(cc);
        const Eigen::Isometry3f T_WS = toIso(pose);
        std::unordered_set<const se::OctantBase*> updated;
        if (verbose) fprintf(stderr, "integrate %d\n", i);
        typedef se::Measurements<se::PinholeCamera> Ms;
        Ms measurements = haveImage
            ? Ms{se::Measurement{depth, depthSensor, T_WS}, se::Measurement{colour, colourSensor, T_WS}}
            : Ms{se::Measurement{depth, depthSensor, T_WS}};
        if (weighted) measurements.depth_weight = &weight;
        integrator.integrateDepth(pass * count + i, measurements, &updated);
        double frame_ms = tf.ms();
        ms_fuse += frame_ms;
        fuse_ms.push_back(frame_ms);
        if constexpr (ResT == se::Res::Single) {
            if (incremental) {
                // What a live preview would do: re-mesh the blocks integrateDepth reports (all
                // allocated blocks in the frustum, see its TODO) plus the 7 blocks on their negative
                // sides, whose boundary cells read them (seams).
                Clock ti;
                typedef typename MapType::OctreeType OctreeType;
                typedef typename OctreeType::BlockType BlockType;
                const OctreeType& octree = map.getOctree();
                std::unordered_set<const se::OctantBase*> todo;
                // Which blocks to re-mesh: everything integrateDepth reports (all allocated blocks in
                // the frustum), or with --mesh-band-only 1 only the blocks the truncation band of this
                // frame's points passes through (where the surface can have changed).
                std::vector<const se::OctantBase*> sources;
                if (bandOnly) {
                    const float band = res * dataConfig.field.truncation_boundary_factor;
                    std::unordered_set<const se::OctantBase*> seen;
                    for (auto& p : pts) {
                        if (p.z <= 0 || p.conf < minConf) continue;
                        const Eigen::Vector3f c(p.x, p.y, p.z);
                        const float r = c.norm();
                        for (float d : {-band, 0.f, band}) {
                            Eigen::Vector3i vc;
                            if (!map.template pointToVoxel<se::Safe::On>(T_WS * (c * ((r + d) / r)), vc)) continue;
                            const Eigen::Vector3i bc = vc - vc.unaryExpr([](int x) { return x % BlockType::size; });
                            const se::OctantBase* b = se::fetcher::block<OctreeType>(bc, static_cast<const se::OctantBase*>(octree.getRoot()));
                            if (b && b->is_block && seen.insert(b).second) sources.push_back(b);
                        }
                    }
                } else {
                    sources.assign(updated.begin(), updated.end());
                }
                for (const se::OctantBase* o : sources) {
                    if (!o->is_block) continue;
                    const Eigen::Vector3i c = static_cast<const BlockType*>(o)->coord;
                    for (int dz = 0; dz <= 1; ++dz) for (int dy = 0; dy <= 1; ++dy) for (int dx = 0; dx <= 1; ++dx) {
                        const Eigen::Vector3i n = c - BlockType::size * Eigen::Vector3i(dx, dy, dz);
                        if ((n.array() < 0).any()) continue;
                        const se::OctantBase* b = se::fetcher::block<OctreeType>(n, static_cast<const se::OctantBase*>(octree.getRoot()));
                        if (b && b->is_block) todo.insert(b);
                    }
                }
                std::vector<const BlockType*> blocks;
                for (const se::OctantBase* b : todo) blocks.push_back(static_cast<const BlockType*>(b));
                auto part = se::algorithms::marching_cube_kernel(octree, blocks);
                // Tango3DR_Mesh-like output: welded vertices, vertex normals, colours, faces
                Clock tw;
                MeshOut segment;
                for (auto& tri : part) {
                    uint32_t id[3];
                    for (int q = 0; q < 3; ++q) {
                        uint8_t rgb[3] = {255, 255, 255};
                        if (tri.colour.vertexes) {
                            const se::RGB& c = (*tri.colour.vertexes)[q];
                            rgb[0] = c.r; rgb[1] = c.g; rgb[2] = c.b;
                        }
                        id[q] = segment.vertex(tri.vertexes[q].x(), tri.vertexes[q].y(), tri.vertexes[q].z(), rgb);
                    }
                    segment.triangle(id[0], id[1], id[2]);
                }
                std::vector<float> normals(segment.v.size(), 0.f);
                for (size_t f = 0; f < segment.faces(); ++f) {
                    const float* a = &segment.v[3 * segment.f[3 * f]];
                    const float* b = &segment.v[3 * segment.f[3 * f + 1]];
                    const float* c = &segment.v[3 * segment.f[3 * f + 2]];
                    const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                    const float n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
                    for (int q = 0; q < 3; ++q)
                        for (int r = 0; r < 3; ++r) normals[3 * segment.f[3 * f + q] + r] += n[r];
                }
                for (size_t q = 0; q < normals.size(); q += 3) {
                    float l = std::sqrt(normals[q] * normals[q] + normals[q + 1] * normals[q + 1] + normals[q + 2] * normals[q + 2]);
                    if (l > 0) { normals[q] /= l; normals[q + 1] /= l; normals[q + 2] /= l; }
                }
                ms_weld += tw.ms();
                double incr = ti.ms();
                ms_incr += incr;
                incr_ms.push_back(incr);
                live_ms.push_back(frame_ms + incr);
                max_mesh_blocks = std::max(max_mesh_blocks, blocks.size());
                frame_ms += incr;
                if (csvFile) {
                    size_t mapBlocks = 0;
                    for (const se::OctantBase* o : map.getOctree()) mapBlocks += o->is_block;
                    fprintf(csvFile, "%d,%d,%.3f,%.3f,%zu,%zu,%zu\n", pass, i, fuse_ms.back(), incr, updated.size(),
                            blocks.size(), mapBlocks);
                }
            }
        }
        max_frame_ms = std::max(max_frame_ms, frame_ms);
        max_updated = std::max(max_updated, updated.size());
        fused++;
    }

    Clock tm;
    if (verbose) fprintf(stderr, "mesh\n");
    auto soup = map.mesh();
    MeshOut mesh;
    for (auto& tri : soup) {
        uint32_t id[3];
        for (int k = 0; k < 3; ++k) {
            double w[3] = {tri.vertexes[k].x(), tri.vertexes[k].y(), tri.vertexes[k].z()}, e[3];
            exportFrame.apply(w, e);
            uint8_t rgb[3] = {255, 255, 255};
            if (tri.colour.vertexes) {
                const se::RGB& c = (*tri.colour.vertexes)[k];
                rgb[0] = c.r; rgb[1] = c.g; rgb[2] = c.b;
            } else if (tri.colour.face) {
                rgb[0] = tri.colour.face->r; rgb[1] = tri.colour.face->g; rgb[2] = tri.colour.face->b;
            }
            id[k] = mesh.vertex((float)e[0], (float)e[1], (float)e[2], rgb);
        }
        mesh.triangle(id[0], id[1], id[2]);
    }
    double ms_mesh = tm.ms();
    size_t blocks = 0, nodes = 0;
    for (const se::OctantBase* o : map.getOctree()) (o->is_block ? blocks : nodes)++;
    Memory mem = processMemory();

    if (csvFile) fclose(csvFile);
    mesh.writePly(out + ".ply");
    mesh.writeObj(out + ".obj");
    Json j;
    j.str("engine", ResT == se::Res::Multi ? "se2_multi" : "se2_single");
    j.str("dataset", a["dataset"]);
    j.num("res", res);
    j.num("trunc_factor", dataConfig.field.truncation_boundary_factor);
    j.num("max_weight", dataConfig.field.max_weight);
    j.num("pitch_u", fused ? pitch_u / fused : 0); j.num("pitch_v", fused ? pitch_v / fused : 0);
    j.num("depth_w", dw); j.num("depth_h", dh);
    j.num("frames", count); j.num("fused", fused); j.num("skipped", skipped);
    j.num("points", (double)points); j.num("depth_pixels", (double)pixels);
    j.num("collisions", (double)collisions); j.num("outside", (double)outside);
    j.num("map_dim", dim);
    j.num("blocks", (double)blocks); j.num("nodes", (double)nodes);
    j.num("block_bytes", (double)sizeof(typename MapType::OctreeType::BlockType));
    j.num("engine_mb", blocks * sizeof(typename MapType::OctreeType::BlockType) / 1048576.0);
    j.num("max_updated_octants_per_frame", (double)max_updated);
    j.num("soup_triangles", (double)soup.size());
    j.num("vertices", (double)mesh.vertices()); j.num("triangles", (double)mesh.faces());
    j.num("ms_read", ms_read); j.num("ms_fuse", ms_fuse); j.num("ms_mesh", ms_mesh);
    j.num("max_frame_ms", max_frame_ms); j.num("ms_total", total.ms());
    j.num("ms_incremental_extract", ms_incr); j.num("max_mesh_blocks_per_frame", (double)max_mesh_blocks);
    j.num("ms_incremental_weld_normals", ms_weld);
    j.num("weighted", weighted); j.num("map_dim_fixed", fixedDim); j.num("repeat", repeat);
    j.num("far", num("far", 7)); j.num("mesh_band_only", bandOnly);
    j.stats("fuse_ms", fuse_ms); j.stats("extract_ms", incr_ms); j.stats("live_ms", live_ms);
    j.num("peak_working_set_mb", mem.peak_working_set_mb);
    j.num("peak_private_mb", mem.peak_private_mb);
    j.num("baseline_private_mb", base.peak_private_mb);
    j.write(out + ".json");
    printf("se2 %s res %.3f trunc %.1f: %d/%d frames, %zu tris, %.0f ms fuse, %.0f ms mesh, peak %.0f MB\n",
           ResT == se::Res::Multi ? "multi" : "single", res, dataConfig.field.truncation_boundary_factor,
           fused, count, mesh.faces(), ms_fuse, ms_mesh, mem.peak_private_mb);
    return 0;
}

int main(int argc, char** argv) {
    auto a = parseArgs(argc, argv);
    if (!a.count("dataset") || !a.count("out")) {
        fprintf(stderr, "usage: eval_se2 --dataset DIR --out PREFIX [--res 0.02] [--multi 1] ...\n");
        return 2;
    }
    try {
        if (a.count("multi") && a["multi"] != "0") return run<se::Res::Multi>(a);
        return run<se::Res::Single>(a);
    } catch (const std::exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
