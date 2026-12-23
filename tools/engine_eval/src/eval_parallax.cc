// Replays a scan dataset into Parallax's own engine (engine/), on the PC and on the phone.
// Same frames, poses, points and outputs as eval_se2.cc and eval_fork.cc.
//
// eval_parallax --dataset DIR --out PREFIX [--res 0.015] [--trunc-m 0 (automatic)] [--max-weight 20]
//               [--sure-depth 0] [--align 1] [--min-piece-area 0.005] [--live 1] [--threaded 1] [--colour-scale 1] [--repeat 1]
//               [--hold-out 0 --hold-gap 1] [--load 0] [--no-mesh-files 1]
//               [--app 1] [--frames 0 (all)] [--undo 1] [--noise 9] [--clear-space 1] [--max-blocks 40000]
// --align 1: fuse all frames twice, the second time with their depth aligned to the first model. The app's
// rebuild after a scan is: --res 0.02 --sure-depth 1 --align 1 --min-piece-area 0.02
// --live 1: after every frame, re-mesh the changed blocks (timed), as the preview will.
// --app 1: the live scan of the app (engine/live.h) with its default settings; writes PREFIX.live.obj, the mesh on the
// screen at the end, and the size of the previews. --undo 1 then goes one frame back and times what the app does.
// --threaded 1: re-mesh on a second thread while the next frames are fused.
// --load N: N more threads keep the processor busy meanwhile.
// --colour-scale 3: colour image reduced as the app does live.
// --hold-out K: leave out every K-th frame and --hold-gap frames on both sides (see holdout.cc).
#include <atomic>
#include <cstdio>
#include <csetjmp>
#include <thread>

#include <jpeglib.h>

#include "common.h"
#include "engine.h"
#include "live.h"

using namespace eval;

struct Rgb {
    int width = 0, height = 0;
    std::vector<uint8_t> data;
};

struct JpegError {
    jpeg_error_mgr base;
    jmp_buf jump;
};

static bool readJpeg(const std::string& path, Rgb& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    jpeg_decompress_struct c;
    JpegError error;
    c.err = jpeg_std_error(&error.base);
    error.base.error_exit = [](j_common_ptr p) { longjmp(((JpegError*)p->err)->jump, 1); };
    if (setjmp(error.jump)) {
        jpeg_destroy_decompress(&c);
        fclose(f);
        return false;
    }
    jpeg_create_decompress(&c);
    jpeg_stdio_src(&c, f);
    jpeg_read_header(&c, TRUE);
    c.out_color_space = JCS_RGB;
    jpeg_start_decompress(&c);
    out.width = c.output_width;
    out.height = c.output_height;
    out.data.resize((size_t)out.width * out.height * 3);
    while (c.output_scanline < c.output_height) {
        uint8_t* row = &out.data[(size_t)c.output_scanline * out.width * 3];
        jpeg_read_scanlines(&c, &row, 1);
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    fclose(f);
    return true;
}

struct Input {
    bool ok = false;
    parallax::Camera camera;
    glm::mat4 pose;
    parallax::DepthMap depth;
    Rgb image;
    parallax::ColourImage colour;
    double jpeg_ms = 0, points_ms = 0;
};

static Input readInput(const Dataset& ds, int i, const parallax::Camera& last, int width, int height) {
    Input in;
    Mat4 pose;
    if (!ds.HasPose(i) || !ds.HasPointCloud(i) || !ds.ReadColorPose(i, pose)) return in;
    in.ok = true;
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) in.pose[c][r] = pose.m[c][r];
    in.camera = last;
    const FrameInfo info = ds.ReadFrameInfo(i);
    if (info.count == 6) in.camera = {(float)info.v[4], (float)info.v[5], (float)info.v[2], (float)info.v[3]};
    const std::vector<Point> pts = ds.ReadPointCloud(i);
    Clock t0;
    in.depth = parallax::DepthFromPoints((const glm::vec4*)pts.data(), pts.size(), in.camera);
    in.points_ms = t0.ms();
    Clock t1;
    if (readJpeg(ds.FileName(i, ".jpg"), in.image) && in.image.width == width && in.image.height == height) {
        in.colour.camera = in.camera;
        in.colour.data = in.image.data.data();
        in.colour.width = width;
        in.colour.height = height;
        in.colour.stride = width * 3;
        in.colour.extend = true;
    }
    in.jpeg_ms = t1.ms();
    return in;
}

static void writeScreen(const parallax::LiveScan& scan, const std::string& path, double yaw) {
    const ExportFrame exportFrame(yaw);
    MeshOut m;
    for (const auto& p : scan.Pieces()) {
        const parallax::Mesh mesh = p.second.Joined();
        const unsigned first = (unsigned)(m.v.size() / 3);
        for (size_t i = 0; i < mesh.vertices.size(); ++i) {
            const double w[3] = {mesh.vertices[i].x, mesh.vertices[i].y, mesh.vertices[i].z};
            double e[3];
            exportFrame.apply(w, e);
            for (double x : e) m.v.push_back((float)x);
            for (int k = 0; k < 3; ++k) m.c.push_back(mesh.colours[i][k]);
        }
        for (const glm::uvec3& t : mesh.triangles) m.triangle(first + t.x, first + t.y, first + t.z);
    }
    m.writeObj(path);
}

static size_t screenTriangles(const parallax::LiveScan& scan) {
    size_t n = 0;
    for (const auto& p : scan.Pieces()) for (const parallax::Mesh& m : p.second.blocks) n += m.triangles.size();
    return n;
}

// What the app does while scanning and for Undo, without its files and its screen.
static int liveApp(Dataset& ds, const std::string& out, const parallax::Settings& settings, int count, int width, int height,
                   const parallax::Camera& last, bool undo) {
    parallax::LiveScan scan(settings);
    std::vector<double> fuse_ms, pack_ms, show_ms, preview_kb, pieces, late_ms;
    std::vector<std::string> previews;
    int kept = 0;
    double most_mb = 0;
    for (int i = 0; i < count; ++i) {
        const Input in = readInput(ds, i, last, width, height);
        if (!in.ok) continue;
        Clock t0;
        std::vector<parallax::BlockMesh> changes = scan.Fuse(in.depth, in.colour, in.pose);
        const double fuse = t0.ms() + in.points_ms;
        if (changes.empty()) continue;
        Clock t1;
        previews.push_back(parallax::LiveScan::Pack(changes));
        scan.Remember(kept++, changes);
        pack_ms.push_back(t1.ms());
        const uint64_t version = scan.Version();
        Clock t2;
        scan.Show(changes);
        show_ms.push_back(t2.ms());
        size_t uploads = 0;
        for (const auto& p : scan.Pieces()) uploads += p.second.version > version;
        pieces.push_back((double)uploads);
        fuse_ms.push_back(fuse);
        if (i >= count * 3 / 4) late_ms.push_back(fuse);
        preview_kb.push_back(previews.back().size() / 1024.0);
        most_mb = std::max(most_mb, scan.MemoryBytes() / 1048576.0);
    }
    writeScreen(scan, out + ".live.obj", ds.ReadYaw());
    Json j;
    j.num("res", settings.voxel); j.num("frames", count); j.num("kept", kept);
    j.num("pieces", (double)scan.Pieces().size()); j.num("triangles", (double)screenTriangles(scan)); j.num("map_mb", most_mb);
    j.stats("fuse_mesh_ms", fuse_ms); j.stats("late_fuse_mesh_ms", late_ms); j.stats("pack_ms", pack_ms); j.stats("show_ms", show_ms);
    j.stats("preview_kb", preview_kb); j.stats("changed_pieces", pieces);
    double all_kb = 0;
    for (double x : preview_kb) all_kb += x;
    j.num("previews_mb", all_kb / 1024);
    if (undo) {
        Clock t0;
        std::vector<parallax::BlockMesh> changes = scan.LookBack(kept - 11, [&](int f) { return previews[f]; });
        j.num("look_back_10_ms", t0.ms());
        scan.Show(changes);
        Clock t1;
        changes = scan.LookBack(-1, [&](int f) { return previews[f]; });
        scan.Show(changes);
        changes = scan.LookBack(kept / 2, [&](int f) { return previews[f]; });
        j.num("look_back_half_ms", t1.ms());
        const size_t before = (scan.Show(changes), screenTriangles(scan));
        double jpeg = 0, points = 0, fuse = 0;
        Clock t2;
        scan.StartAgain();
        for (int i = 0; i <= kept / 2; ++i) {
            const Input in = readInput(ds, i, last, width, height);
            jpeg += in.jpeg_ms;
            points += in.points_ms;
            Clock t3;
            if (in.ok) scan.FuseAgain(in.depth, in.colour, in.pose);
            fuse += t3.ms();
        }
        Clock t4;
        std::vector<parallax::BlockMesh> all = scan.FinishAgain(kept / 2 + 1);
        j.num("undo_finish_ms", t4.ms());
        scan.HideAll();
        scan.Show(all);
        j.num("undo_frames", kept / 2 + 1); j.num("undo_s", t2.ms() / 1000); j.num("undo_jpeg_s", jpeg / 1000);
        j.num("undo_fuse_s", fuse / 1000); j.num("undo_points_s", points / 1000);
        j.num("triangles_before_undo", (double)before); j.num("triangles_after_undo", (double)screenTriangles(scan));
    }
    j.write(out + ".live.json");
    return 0;
}

static Rgb reduce(const Rgb& in, int s) {
    if (s <= 1) return in;
    Rgb out;
    out.width = in.width / s;
    out.height = in.height / s;
    out.data.resize((size_t)out.width * out.height * 3);
    for (int y = 0; y < out.height; ++y)
        for (int x = 0; x < out.width; ++x)
            for (int k = 0; k < 3; ++k)
                out.data[3 * ((size_t)y * out.width + x) + k] = in.data[3 * ((size_t)y * s * in.width + x * s) + k];
    return out;
}

int main(int argc, char** argv) {
    auto a = parseArgs(argc, argv);
    auto num = [&](const char* k, double d) { return a.count(k) ? atof(a[k].c_str()) : d; };
    if (!a.count("dataset") || !a.count("out")) {
        fprintf(stderr, "usage: eval_parallax --dataset DIR --out PREFIX [--res 0.015]  ...\n");
        return 2;
    }
    Dataset ds(a["dataset"]);
    const std::string out = a["out"];
    int count = 0, width = 0, height = 0;
    double cx0, cy0, fx0, fy0;
    if (!ds.ReadState(count, width, height, cx0, cy0, fx0, fy0)) { fprintf(stderr, "no state.txt\n"); return 1; }

    parallax::Settings settings;
    settings.voxel = (float)num("res", 0.015);
    settings.truncation = (float)num("trunc-m", 0);
    settings.max_weight = (float)num("max-weight", settings.max_weight);
    settings.max_depth = (float)num("far", 7);
    settings.sure_depth = (float)num("sure-depth", 0);
    settings.clear_space = num("clear-space", 1) != 0;
    settings.min_piece_vertices = (int)num("noise", num("app", 0) ? 9 : 1);
    settings.max_blocks = (size_t)num("max-blocks", num("app", 0) ? 40000 : 0);
    if (num("frames", 0) > 0) count = std::min(count, (int)num("frames", 0));
    if (num("app", 0)) {
        settings.max_depth = (float)num("far", 4);
        return liveApp(ds, out, settings, count, width, height, {(float)fx0, (float)fy0, (float)cx0, (float)cy0}, num("undo", 0) != 0);
    }
    parallax::Engine engine(settings);

    const bool live = num("live", 0) != 0, threaded = num("threaded", 0) != 0;
    const int colourScale = (int)num("colour-scale", 1), repeat = (int)num("align", 0) ? 2 : (int)num("repeat", 1), holdOut = (int)num("hold-out", 0);
    const int holdGap = (int)num("hold-gap", 1);
    FILE* csv = live ? fopen((out + ".csv").c_str(), "w") : nullptr;
    if (csv) fprintf(csv, "pass,frame,points_ms,integrate_ms,mesh_ms,changed_blocks,map_blocks,triangles\n");

    std::atomic<bool> stop{false};
    std::atomic<long long> background{0};
    std::thread mesher;
    if (threaded) mesher = std::thread([&] {
        while (!stop) {
            auto changed = engine.MeshChangedBlocks();
            for (auto& b : changed) background += (long long)b.mesh.triangles.size();
            if (changed.empty()) std::this_thread::yield();
        }
    });

    std::vector<std::thread> load;
    for (int i = 0; i < (int)num("load", 0); ++i) load.emplace_back([&stop] {
        volatile double x = 1;
        while (!stop) x = x * 1.0000001 + 1e-9;
    });

    std::vector<double> points_ms, integrate_ms, mesh_ms, live_ms, mesh_late, integrate_late;
    int fused = 0, skipped = 0;
    parallax::Mesh model;
    double points = 0, pixels = 0, ms_fuse = 0;
    size_t max_changed = 0;
    for (int pass = 0; pass < repeat; ++pass) for (int i = 0; i < count; ++i) {
        if (pass && !i && num("align", 0)) { model = engine.FullMesh(); engine.Clear(); }
        if (holdOut) {
            const int phase = i % holdOut;
            if (phase <= holdGap || phase >= holdOut - holdGap) continue;
        }
        Mat4 pose;
        if (!ds.HasPose(i) || !ds.HasPointCloud(i) || !ds.ReadColorPose(i, pose)) { skipped++; continue; }
        std::vector<Point> pts = ds.ReadPointCloud(i);
        const FrameInfo info = ds.ReadFrameInfo(i);
        parallax::Camera camera{(float)fx0, (float)fy0, (float)cx0, (float)cy0};
        if (info.count == 6) camera = {(float)info.v[4], (float)info.v[5], (float)info.v[2], (float)info.v[3]};
        Rgb image;
        const bool have = num("colour", 1) != 0 && readJpeg(ds.FileName(i, ".jpg"), image) && image.width == width && image.height == height;
        if (have) image = reduce(image, colourScale);
        glm::mat4 cameraToWorld;
        for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) cameraToWorld[c][r] = pose.m[c][r];

        parallax::ColourImage colour;
        if (have) {
            const float s = 1.0f / colourScale;
            colour.camera = {camera.fx * s, camera.fy * s, camera.cx * s, camera.cy * s};
            colour.data = image.data.data();
            colour.width = image.width;
            colour.height = image.height;
            colour.stride = image.width * 3;
        }
        Clock t0;
        parallax::DepthMap depth = parallax::DepthFromPoints((const glm::vec4*)pts.data(), pts.size(), camera);
        if (pass && num("align", 0)) parallax::AlignToModel(depth, model, cameraToWorld);
        const double p = t0.ms();
        Clock t1;
        engine.Integrate(depth, colour, cameraToWorld);
        const double f = t1.ms();
        double m = 0;
        size_t changedBlocks = 0, triangles = 0;
        if (live && !threaded) {
            Clock t2;
            auto changed = engine.MeshChangedBlocks();
            m = t2.ms();
            for (auto& b : changed) triangles += b.mesh.triangles.size();
            changedBlocks = changed.size();
        }
        points += (double)pts.size();
        for (float d : depth.depth) pixels += d > 0;
        ms_fuse += p + f;
        points_ms.push_back(p); integrate_ms.push_back(f); mesh_ms.push_back(m); live_ms.push_back(p + f + m);
        if (pass == repeat - 1 && i >= count * 3 / 4) { mesh_late.push_back(m); integrate_late.push_back(p + f); }
        max_changed = std::max(max_changed, changedBlocks);
        if (csv) fprintf(csv, "%d,%d,%.3f,%.3f,%.3f,%zu,%zu,%zu\n", pass, i, p, f, m, changedBlocks, engine.BlockCount(), triangles);
        fused++;
    }
    stop = true;
    if (mesher.joinable()) mesher.join();
    for (std::thread& t : load) t.join();
    if (csv) fclose(csv);

    Clock tm;
    const parallax::Mesh mesh = engine.FullMesh((float)num("min-piece-area", 0.005));
    const double ms_mesh = tm.ms();
    const Memory memory = processMemory();
    if (num("no-mesh-files", 0) == 0) {
        const ExportFrame exportFrame(ds.ReadYaw());
        MeshOut m;
        for (size_t i = 0; i < mesh.vertices.size(); ++i) {
            const double w[3] = {mesh.vertices[i].x, mesh.vertices[i].y, mesh.vertices[i].z};
            double e[3];
            exportFrame.apply(w, e);
            for (double x : e) m.v.push_back((float)x);
            const glm::u8vec4 c = mesh.colours[i];
            for (int k = 0; k < 3; ++k) m.c.push_back(c.a ? c[k] : 200);
        }
        for (auto& t : mesh.triangles) m.triangle(t.x, t.y, t.z);
        m.writePly(out + ".ply");
        m.writeObj(out + ".obj");
    }
    size_t uncoloured = 0;
    for (auto& c : mesh.colours) uncoloured += c.a == 0;

    Json j;
    j.str("engine", "parallax");
    j.str("dataset", a["dataset"]);
    j.num("res", settings.voxel); j.num("truncation", settings.truncation); j.num("max_weight", settings.max_weight);
    j.num("frames", count); j.num("fused", fused); j.num("skipped", skipped);
    j.num("points", points); j.num("depth_pixels", pixels);
    j.num("blocks", (double)engine.BlockCount()); j.num("engine_mb", engine.MemoryBytes() / 1048576.0);
    j.num("vertices", (double)mesh.vertices.size()); j.num("triangles", (double)mesh.triangles.size());
    j.num("uncoloured_vertices", (double)uncoloured);
    j.num("ms_fuse", ms_fuse); j.num("ms_mesh", ms_mesh); j.num("max_changed_blocks", (double)max_changed);
    j.stats("points_ms", points_ms); j.stats("integrate_ms", integrate_ms); j.stats("mesh_ms", mesh_ms);
    j.stats("live_ms", live_ms); j.stats("late_fuse_ms", integrate_late); j.stats("late_mesh_ms", mesh_late);
    j.num("background_triangles", (double)background);
    j.num("peak_private_mb", memory.peak_private_mb);
    j.write(out + ".json");
    printf("parallax res %.3f trunc %.3f: %d/%d frames, %zu tris, %.0f ms fuse, %.0f ms mesh, %.1f MB\n", settings.voxel,
           settings.truncation, fused, count, mesh.triangles.size(), ms_fuse, ms_mesh, engine.MemoryBytes() / 1048576.0);
    return 0;
}
