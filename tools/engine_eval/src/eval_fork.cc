// Replays a scan dataset into the CalculatedCausality fork's open core (Tango3DR_* C API,
// reconstruction/core.cc), the way Reconstruction::Undo re-fuses a dataset in the app:
// per frame setColorCalibration(per-frame intrinsics) + updateFromPointCloud(.pcl, COLOR_CAMERA
// pose, colour image, same pose), then extractMeshSegment for every updated grid index.
//
// Differences from the app's Undo, on purpose: the colour image is the full 1080x1920 JPEG as
// RGB_888 (Undo hands Tango3DR a 360x640 NV21 copy), and the config sets the fork-only limits
// (max_chunks, max_update_chunks, max_update_work) high enough that no frame is rejected.
//
// eval_fork --dataset DIR --out PREFIX [--res 0.02] [--clearing 1] [--min-vertices 9]
//           [--min-depth 0.01] [--max-depth 7] [--min-conf 0] [--min-voxel-weight 1] [--band 3]
//           [--incremental 1] [--paging DIR --resident-mb 64 --backing-mb 1536]
#include <tango_3d_reconstruction_api.h>
#include "paging.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <set>
#include <tuple>
#include "common.h"

using namespace eval;

// Truncation band in voxels: the fork fixes it at 3; patches/cc_fork-band.patch makes it a global
// so equal-band comparisons with supereight2 are possible (harness only).
namespace recon { extern double g_band_voxels; }

static Tango3DR_Pose toPose(const Mat4& m) {
    // TangoTexturize::Extract3DRPose: translation = column 3, orientation = quat_cast (x, y, z, w)
    glm::mat4 g;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) g[c][r] = m.m[c][r];
    glm::quat q = glm::quat_cast(g);
    Tango3DR_Pose p;
    p.translation[0] = g[3][0]; p.translation[1] = g[3][1]; p.translation[2] = g[3][2];
    p.orientation[0] = q[0]; p.orientation[1] = q[1]; p.orientation[2] = q[2]; p.orientation[3] = q[3];
    return p;
}

int main(int argc, char** argv) {
    auto a = parseArgs(argc, argv);
    if (!a.count("dataset") || !a.count("out")) {
        fprintf(stderr, "usage: eval_fork --dataset DIR --out PREFIX [--res 0.02] ...\n");
        return 2;
    }
    auto num = [&](const char* k, double d) { return a.count(k) ? atof(a[k].c_str()) : d; };
    const double res = num("res", 0.02);
    const bool clearing = num("clearing", 1) != 0;
    const int minVertices = (int)num("min-vertices", 9);
    const bool incremental = num("incremental", 0) != 0;
    Dataset ds(a["dataset"]);
    const std::string out = a["out"];

    int count = 0, width = 0, height = 0;
    double cx0, cy0, fx0, fy0;
    if (!ds.ReadState(count, width, height, cx0, cy0, fx0, fy0)) { fprintf(stderr, "no state.txt\n"); return 1; }
    ExportFrame frame(ds.ReadYaw());

    Memory base = processMemory();
    Clock total;
    Tango3DR_Config cfg = Tango3DR_Config_create(TANGO_3DR_CONFIG_RECONSTRUCTION);
    // TangoScan::Setup3DR, with the app's defaults (Main.bindAR: dmin 0.01, dmax 7, noise 9, clear on)
    int bad = 0;
    bad += Tango3DR_Config_setDouble(cfg, "resolution", res) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setDouble(cfg, "min_depth", num("min-depth", 0.01)) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setDouble(cfg, "max_depth", num("max-depth", 7)) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setBool(cfg, "generate_color", true) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setBool(cfg, "use_space_clearing", clearing) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setBool(cfg, "use_parallel_integration", true) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setInt32(cfg, "min_num_vertices", minVertices) != TANGO_3DR_SUCCESS;
    // fork-only resource limits: the maxima its setters accept
    bad += Tango3DR_Config_setInt32(cfg, "max_chunks", (int)num("max-chunks", 4096)) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setInt32(cfg, "max_update_chunks", (int)num("max-update-chunks", 1024)) != TANGO_3DR_SUCCESS;
    bad += Tango3DR_Config_setInt32(cfg, "max_update_work", (int)num("max-work", 64000000)) != TANGO_3DR_SUCCESS;
    // weight below which a voxel counts as unobserved when meshing (fork default 1)
    if (a.count("min-voxel-weight"))
        bad += Tango3DR_Config_setDouble(cfg, "min_voxel_weight", num("min-voxel-weight", 1)) != TANGO_3DR_SUCCESS;
    recon::g_band_voxels = num("band", 3);
    if (a.count("min-conf"))
        bad += Tango3DR_Config_setDouble(cfg, "min_confidence", num("min-conf", 0)) != TANGO_3DR_SUCCESS;
    if (bad) { fprintf(stderr, "config rejected (%d)\n", bad); return 1; }
    Tango3DR_ReconstructionContext ctx = Tango3DR_ReconstructionContext_create(cfg);
    Tango3DR_Config_destroy(cfg);
    if (!ctx) { fprintf(stderr, "context create failed\n"); return 1; }
    if (a.count("paging")) {
        // resident budget (default 64 MB), backing file (default 1.5 GB: MSVC's off_t is 32-bit),
        // 32768 logical chunks
        uint64_t resident = (uint64_t)(num("resident-mb", 64) * 1048576.0);
        uint64_t backing = (uint64_t)(num("backing-mb", 1536) * 1048576.0);
        if (ScannerReconstruction_enablePaging(ctx, a["paging"].c_str(), resident, backing, 32768) != TANGO_3DR_SUCCESS) {
            ScannerReconstruction_PagingStats s;
            ScannerReconstruction_getPagingStats(ctx, &s);
            fprintf(stderr, "enablePaging failed (failure %u)\n", s.last_failure);
            return 1;
        }
    }

    std::set<std::tuple<int, int, int>> updated;
    int fused = 0, rejected = 0, skipped = 0;
    long long points = 0;
    double ms_read = 0, ms_fuse = 0, ms_incr = 0, max_frame_ms = 0;
    std::vector<double> fuse_ms, incr_ms, live_ms;  // per fused frame
    size_t max_dirty = 0;
    for (int i = 0; i < count; ++i) {
        Clock tr;
        Mat4 pose;
        if (!ds.HasPose(i) || !ds.HasPointCloud(i) || !ds.ReadColorPose(i, pose)) { skipped++; continue; }
        std::vector<Point> pts = ds.ReadPointCloud(i);
        FrameInfo info = ds.ReadFrameInfo(i);
        cv::Mat bgr = cv::imread(ds.FileName(i, ".jpg"), cv::IMREAD_COLOR), rgb;
        bool haveImage = !bgr.empty() && bgr.cols == width && bgr.rows == height;
        if (haveImage) cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
        ms_read += tr.ms();

        Clock tf;
        Tango3DR_CameraCalibration cam = {};
        cam.calibration_type = TANGO_3DR_CALIBRATION_POLYNOMIAL_3_PARAMETERS;  // distortion off, as the app
        cam.width = width; cam.height = height;
        cam.cx = cx0; cam.cy = cy0; cam.fx = fx0; cam.fy = fy0;
        if (info.count == 6) { cam.cx = info.v[2]; cam.cy = info.v[3]; cam.fx = info.v[4]; cam.fy = info.v[5]; }
        Tango3DR_ReconstructionContext_setColorCalibration(ctx, &cam);

        Tango3DR_PointCloud cloud;
        cloud.num_points = (uint32_t)pts.size();
        cloud.points = reinterpret_cast<Tango3DR_Vector4*>(pts.data());
        cloud.timestamp = info.count > 0 ? info.v[0] : i;
        points += pts.size();
        Tango3DR_Pose p = toPose(pose);
        Tango3DR_ImageBuffer image = {};
        if (haveImage) {
            image.width = width; image.height = height; image.stride = (uint32_t)rgb.step;
            image.timestamp = cloud.timestamp;
            image.format = TANGO_3DR_HAL_PIXEL_FORMAT_RGB_888;
            image.data = rgb.data;
        }
        Tango3DR_GridIndexArray idx;
        Tango3DR_Status st = Tango3DR_updateFromPointCloud(ctx, &cloud, &p, haveImage ? &image : nullptr, &p, &idx);
        double frame_ms = tf.ms();
        ms_fuse += frame_ms;
        if (st != TANGO_3DR_SUCCESS) {
            ScannerReconstruction_PagingStats s;
            ScannerReconstruction_getPagingStats(ctx, &s);
            fprintf(stderr, "frame %d rejected: status %d failure %u\n", i, (int)st, s.last_failure);
            rejected++;
            continue;
        }
        fused++;
        max_dirty = std::max(max_dirty, (size_t)idx.num_indices);
        Clock ti;
        for (uint32_t k = 0; k < idx.num_indices; ++k) {
            updated.insert(std::make_tuple(idx.indices[k][0], idx.indices[k][1], idx.indices[k][2]));
            if (incremental) {  // what the live preview would do: re-extract each changed segment
                Tango3DR_Mesh m;
                if (Tango3DR_extractMeshSegment(ctx, idx.indices[k], &m) == TANGO_3DR_SUCCESS) Tango3DR_Mesh_destroy(&m);
            }
        }
        double incr = ti.ms();
        ms_incr += incr;
        fuse_ms.push_back(frame_ms);
        if (incremental) { incr_ms.push_back(incr); live_ms.push_back(frame_ms + incr); }
        max_frame_ms = std::max(max_frame_ms, frame_ms + (incremental ? incr : 0));
        Tango3DR_GridIndexArray_destroy(&idx);
    }

    Clock tm;
    MeshOut mesh;
    int segments = 0, empty = 0, failed = 0;
    for (auto& key : updated) {
        Tango3DR_GridIndex gi = {std::get<0>(key), std::get<1>(key), std::get<2>(key)};
        Tango3DR_Mesh m;
        if (Tango3DR_extractMeshSegment(ctx, gi, &m) != TANGO_3DR_SUCCESS) { failed++; continue; }
        if (m.num_faces == 0) empty++;
        segments++;
        std::vector<uint32_t> ids(m.num_vertices);
        for (uint32_t v = 0; v < m.num_vertices; ++v) {
            double w[3] = {m.vertices[v][0], m.vertices[v][1], m.vertices[v][2]}, e[3];
            frame.apply(w, e);
            uint8_t rgbv[3] = {255, 255, 255};
            if (m.colors) { rgbv[0] = m.colors[v][0]; rgbv[1] = m.colors[v][1]; rgbv[2] = m.colors[v][2]; }
            ids[v] = mesh.vertex((float)e[0], (float)e[1], (float)e[2], rgbv);
        }
        for (uint32_t t = 0; t < m.num_faces; ++t)
            mesh.triangle(ids[m.faces[t][0]], ids[m.faces[t][1]], ids[m.faces[t][2]]);
        Tango3DR_Mesh_destroy(&m);
    }
    double ms_mesh = tm.ms();
    ScannerReconstruction_PagingStats stats;
    ScannerReconstruction_getPagingStats(ctx, &stats);
    Memory mem = processMemory();
    Tango3DR_ReconstructionContext_destroy(ctx);

    mesh.writePly(out + ".ply");
    mesh.writeObj(out + ".obj");
    Json j;
    j.str("engine", "fork");
    j.str("dataset", a["dataset"]);
    j.num("res", res);
    j.num("clearing", clearing);
    j.num("band_voxels", recon::g_band_voxels);
    j.num("min_voxel_weight", num("min-voxel-weight", 1));
    j.num("frames", count); j.num("fused", fused); j.num("rejected", rejected); j.num("skipped", skipped);
    j.num("points", (double)points);
    j.num("segments", segments); j.num("segments_empty", empty); j.num("segments_failed", failed);
    j.num("max_dirty_per_frame", (double)max_dirty);
    j.num("vertices", (double)mesh.vertices()); j.num("triangles", (double)mesh.faces());
    j.num("ms_read", ms_read); j.num("ms_fuse", ms_fuse); j.num("ms_mesh", ms_mesh);
    j.num("ms_incremental_extract", ms_incr); j.num("max_frame_ms", max_frame_ms);
    j.stats("fuse_ms", fuse_ms); j.stats("extract_ms", incr_ms); j.stats("live_ms", live_ms);
    j.num("ms_total", total.ms());
    j.num("chunks", (double)stats.logical_chunks);
    j.num("engine_peak_mb", stats.peak_resident_bytes / 1048576.0);
    j.num("paging_reads", (double)stats.reads); j.num("paging_writes", (double)stats.writes);
    j.num("peak_working_set_mb", mem.peak_working_set_mb);
    j.num("peak_private_mb", mem.peak_private_mb);
    j.num("baseline_private_mb", base.peak_private_mb);
    j.write(out + ".json");
    printf("fork res %.3f: %d/%d frames fused (%d rejected), %zu tris, %.0f ms fuse, %.0f ms mesh, peak %.0f MB\n",
           res, fused, count, rejected, mesh.faces(), ms_fuse, ms_mesh, mem.peak_private_mb);
    return 0;
}
