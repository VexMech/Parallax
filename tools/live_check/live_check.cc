// Runs the app's own native code for the live scan and the model after it (lib3dscanner.so) on a phone or emulator, without
// ARCore: a stored dataset is scanned again frame by frame, with look back, Undo and Clear, while another thread reads
// the mesh as the screen does. Built and started by run.ps1. Exit code 0 = everything as expected.
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <map>
#include <thread>
#include <dirent.h>
#include <malloc.h>
#include <sys/stat.h>
#include <tuple>
#include <unistd.h>

#include <data/file3d.h>
#include <data/image.h>
#include <postproc/rebuild.h>
#include <postproc/texturize.h>
#include <thread/reconstr.h>

using namespace oc;

static int failures = 0;
#define CHECK(condition) \
    do { if (!(condition)) { failures++; printf("  FAILED line %d: %s\n", __LINE__, #condition); } } while (0)

static double Now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static void Print(const char* what, std::vector<double> ms) {
    if (ms.empty()) return;
    std::sort(ms.begin(), ms.end());
    printf("%s: median %.1f ms, p90 %.1f ms, max %.1f ms (%zu)\n", what, ms[ms.size() / 2], ms[ms.size() * 9 / 10], ms.back(), ms.size());
}

// The shape on the screen, block by block (colours pass through a JPEG once more after Undo).
using Shape = std::map<std::tuple<int, int, int>, std::vector<glm::vec3>>;
static Shape Screen(Reconstruction& r) {
    Shape shape;  // no lock: only this thread changes the scan
    for (const auto& p : r.scan->Pieces())
        for (int i = 0; i < 8; ++i) {
            const parallax::Mesh& m = p.second.blocks[i];
            std::vector<glm::vec3>& corners = shape[std::make_tuple(2 * p.first.x + (i & 1), 2 * p.first.y + (i >> 1 & 1), 2 * p.first.z + (i >> 2))];
            for (const glm::uvec3& t : m.triangles) for (int k = 0; k < 3; ++k) corners.push_back(m.vertices[t[k]]);
        }
    for (auto it = shape.begin(); it != shape.end();) it = it->second.empty() ? shape.erase(it) : std::next(it);
    return shape;
}

// One frame, as App::OnDrawFrame hands it over; on this thread instead of the worker.
static double Scan(Reconstruction& r, Dataset& from, int i) {
    double info[6] = {0};
    CHECK(from.ReadFrameInfo(i, info) == 6);
    Image* image = new Image(from.GetFileName(i, ".jpg"));
    const float w = image->GetWidth(), h = image->GetHeight();
    r.binder_.Acquire();
    delete r.frame_image;
    r.frame_image = image;
    r.frame_pose = from.ReadPose(i);
    r.frame_viewmat = r.frame_pose[OPENGL_CAMERA];
    r.frame_calibration = glm::mat4(0);
    r.frame_calibration[0][0] = 2 * (float)info[4] / w;
    r.frame_calibration[1][1] = 2 * (float)info[5] / h;
    r.frame_calibration[2][0] = 1 - 2 * (float)info[2] / w;
    r.frame_calibration[2][1] = 1 - 2 * (float)info[3] / h;
    r.frame_distortion.assign(3, 0.0f);
    r.frame_timestamp = info[0];
    r.frame_sparse = false;
    r.frame_points = from.ReadPointCloud(i);
    for (glm::vec4& p : r.frame_points) p = glm::vec4(glm::vec3(r.frame_pose[COLOR_CAMERA] * glm::vec4(glm::vec3(p), 1)), p.w);
    const double t0 = Now();
    r.RunJob(Reconstruction::RECONSTRUCTION);  // gives binder_ back
    return Now() - t0;
}

static int Frames(Reconstruction& r) {
    int count = 0, w, h;
    double x;
    r.dataset->ReadState(count, w, h, x, x, x, x);
    return count;
}

// Most memory (MB) since the last call. Resident, so with the libraries.
static double PeakMemory() {
    double kb = 0;
    char line[256];
    if (FILE* file = fopen("/proc/self/status", "r")) {
        while (fgets(line, sizeof(line), file)) sscanf(line, "VmHWM: %lf", &kb);
        fclose(file);
    }
    if (FILE* file = fopen("/proc/self/clear_refs", "w")) {
        fputs("5", file);
        fclose(file);
    }
    return kb / 1024;
}

static double Memory() {  // now (MB), after giving back what is free
    mallopt(M_PURGE, 0);
    double kb = 0;
    char line[256];
    if (FILE* file = fopen("/proc/self/status", "r")) {
        while (fgets(line, sizeof(line), file)) sscanf(line, "VmRSS: %lf", &kb);
        fclose(file);
    }
    return kb / 1024;
}

// The model after the scan: our mesh, then the photos on it. Kept in `folder` for run.ps1 -Results.
static void Textures(Reconstruction& r, const std::string& folder) {
    mkdir(folder.c_str(), 0755);
    std::string error;
    RebuildOptions rebuild;
    rebuild.output = folder + "/mesh.obj";
    double t0 = Now(), before = Memory();
    PeakMemory();
    CHECK(Rebuild(&r, rebuild, &error));
    printf("rebuild: %.1f s, %.0f MB before, at most %.0f MB\n", (Now() - t0) / 1000, before, PeakMemory());
    r.binder_.Acquire();  // as App::Texturize
    r.render_mutex_.lock();
    r.scan->Clear();
    r.render_mutex_.unlock();
    r.binder_.Release();
    const std::string broken = r.dataset->GetFileName(3, ".jpg");
    for (int run = 0; run < 4; ++run) {
        const std::string output = folder + (run == 0 ? "/model.obj" : run == 1 ? "/poisson.obj" : run == 2 ? "/single.obj" : "/broken.obj");
        TextureOptions options;
        options.poisson = run == 1;
        options.max_pages = run == 2 ? 1 : 4;
        options.simplify = run == 3 ? 10 : 1;
        if (run == 3) {  // as stored by an old version, and with a broken photo
            truncate(broken.c_str(), 5000);
            for (int i = 0; i < Frames(r); ++i) {
                double info[6];
                CHECK(r.dataset->ReadFrameInfo(i, info) == 6);
                const std::string time = std::to_string(info[0]);
                CHECK(Dataset::WriteFile(r.dataset->GetFileName(i, ".tms"), time.c_str(), time.size()));
            }
        }
        const int errors = Errors::Count();
        std::string last;
        std::map<std::string, int> steps;
        std::string memory, step;  // the most in each step
        double most = 0;
        int shown = 0;
        before = Memory();
        PeakMemory();
        t0 = Now();
        CHECK(Texturize(r.dataset, rebuild.output, output, options, [&](const std::string& text) {
            last = text;
            const std::string now = text.substr(0, text.find(' '));
            ++steps[now];
            if (now == "ANALYSE") {  // counts up; with many photos some numbers are left out
                int done = 0, count = 0;
                sscanf(text.c_str(), "ANALYSE %d/%d", &done, &count);
                CHECK(done > shown && done <= count && count == 2 * Frames(r));
                shown = done;
            }
            if (now == step) return;
            const double peak = PeakMemory();
            if (!step.empty()) memory += " " + step + " " + std::to_string((int)peak), most = std::max(most, peak);
            step = now;
        }) == Textured::kGood);
        printf("textures (%s): %.1f s, %.0f MB before, at most %.0f MB:%s\n", output.c_str(), (Now() - t0) / 1000, before, most, memory.c_str());
        CHECK(Errors::Count() == errors + (run == 3) && last.empty());
        CHECK(shown == 2 * Frames(r) && steps["UNWRAP"] == 1 && steps["CONVERT"] == 1 && steps["IMAGE"] > 0);
        // as the app's viewer and export read it
        std::vector<Mesh> parts;
        File3d(output, false).ReadModel(INT_MAX, parts);
        size_t corners = 0;
        for (Mesh& m : parts) {
            if (m.vertices.empty()) continue;
            corners += m.vertices.size();
            CHECK(m.image && m.image->GetWidth() == 2048 && m.image->GetHeight() == 2048);
            CHECK(m.uv.size() == m.vertices.size() && m.normals.size() == m.vertices.size());
        }
        CHECK(corners > 1000);
        printf("  %zu triangles, %zu pages\n", corners / 3, parts.size() - 1);
        CHECK((int)parts.size() - 1 <= options.max_pages);
        for (Mesh& m : parts) m.Destroy();
    }
    TextureOptions options;
    const auto quiet = [](const std::string&) {};
    CHECK(Texturize(r.dataset, folder + "/none.obj", folder + "/x.obj", options, quiet) == Textured::kNone);
    CHECK(Texturize(r.dataset, rebuild.output, folder + "/none/x.obj", options, quiet) == Textured::kNone);
    if (Frames(r) < 100) {  // textures that say nothing must not replace the scan
        const auto photos = [&](const std::string& from, const std::string& to) {
            for (int i = 0; i < Frames(r); ++i) CHECK(!rename((r.dataset->GetFileName(i, ".jpg") + from).c_str(), (r.dataset->GetFileName(i, ".jpg") + to).c_str()));
        };
        photos("", ".away");
        CHECK(Texturize(r.dataset, rebuild.output, folder + "/x.obj", options, quiet) == Textured::kNone);
        photos(".away", "");
        options.page_size = 128;
        options.max_pages = 1;
        options.simplify = 10;
        const std::string few = folder + "/few.obj";
        CHECK(Texturize(r.dataset, rebuild.output, few, options, quiet) == Textured::kCoarse && access(few.c_str(), F_OK) == 0);
    }
    CHECK(access((folder + "/x.obj").c_str(), F_OK) != 0);
    // nothing but models, materials and textures is left
    DIR* files = opendir(folder.c_str());
    while (dirent* file = readdir(files)) {
        const std::string name = file->d_name;
        CHECK(name[0] == '.' || name.find("closed") == std::string::npos);
    }
    closedir(files);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);  // line by line, also through adb
    if (argc < 3) { fprintf(stderr, "live_check DATASET OUTPUT_DIR [voxel 0.04]\n"); return 2; }
    Dataset from(argv[1]);
    int n = 0, w, h;
    double x;
    from.ReadState(n, w, h, x, x, x, x);
    Reconstruction& r = *new Reconstruction();
    r.Setup(argc > 3 ? atof(argv[3]) : 0.04, 0.01, 4, 9, false, false, true, argv[2]);

    std::atomic<bool> done{false};
    double waited = 0;
    std::thread screen([&] {
        std::map<std::tuple<int, int, int>, uint64_t> uploaded;
        while (!done) {
            const double t0 = Now();
            r.render_mutex_.lock();
            waited = std::max(waited, Now() - t0);
            for (const auto& p : r.scan->Pieces()) {
                uint64_t& version = uploaded[std::make_tuple(p.first.x, p.first.y, p.first.z)];
                if (version != p.second.version) CHECK(!p.second.Joined().triangles.empty());
                version = p.second.version;
            }
            r.render_mutex_.unlock();
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });

    printf("%d frames\n", n);
    std::vector<Shape> shapes;
    std::vector<double> ms;
    for (int i = 0; i < n; ++i) {
        ms.push_back(Scan(r, from, i));
        shapes.push_back(Screen(r));
        CHECK(r.frame_index == i);
    }
    Print("frame job", ms);
    CHECK(Frames(r) == n && !shapes.back().empty());

    ms.clear();
    int at = n - 1;
    for (int step : {-1, -10, 10, -10, -10, 1, INT_MAX, -n / 2, INT_MAX, INT_MIN / 2, 1, INT_MAX, -n / 2}) {
        const double t0 = Now();
        r.PreviewChange(step);
        ms.push_back(Now() - t0);
        at = (int)std::max(-1L, std::min((long)n - 1, (long)at + step));
        CHECK(r.frame_index == at);
        CHECK(Screen(r) == (at < 0 ? Shape() : shapes[at]));
    }
    Print("look back", ms);

    // a frame that comes during a look back: the whole scan is on the screen again, and Undo has nothing to do
    r.PreviewChange(INT_MAX);
    r.PreviewChange(-n / 2);
    r.Undo(true, true);
    CHECK(Frames(r) == n - n / 2 && r.frame_index == n - n / 2 - 1);
    for (int i = n - n / 2; i < n; ++i) {
        r.PreviewChange(-i / 2);
        Scan(r, from, i);
        CHECK(r.frame_index == i && Screen(r) == shapes[i]);
    }
    r.Undo(true, true);
    CHECK(Frames(r) == n && Screen(r) == shapes[n - 1]);
    r.PreviewChange(-n / 2);
    at = r.frame_index;

    const int kept = at + 1;
    double t0 = Now();
    r.Undo(true, true);
    printf("Undo to %d frames: %.1f s\n", kept, (Now() - t0) / 1000);
    CHECK(Frames(r) == kept && r.frame_index == at && r.progress_.empty());
    CHECK(Screen(r) == shapes[at]);
    for (int i = kept; i < n; ++i) Scan(r, from, i);
    CHECK(Frames(r) == n && Screen(r) == shapes[n - 1]);

    // point cloud export, and the model when the rebuild failed
    for (bool colours : {true, false}) {
        r.Undo(false, colours);
        CHECK(Frames(r) == n && Screen(r) == shapes[n - 1]);
        std::vector<Mesh> parts = r.ExportScan();
        size_t corners = 0, grey = 0, vertices = 0;
        for (const Mesh& m : parts) {
            corners += m.indices.size();
            vertices += m.vertices.size();
            CHECK(m.colors.size() == m.vertices.size());
            for (unsigned c : m.colors) grey += (c & 0xffffff) == 0xc8c8c8;
        }
        size_t expected = 0;
        for (const auto& s : shapes[n - 1]) expected += s.second.size();
        CHECK(corners == expected);
        CHECK(colours ? grey < vertices / 10 : grey == vertices);
    }

    size_t own = 0;  // the copies for the checks here: most of the memory so far
    for (Shape& shape : shapes) for (const auto& s : shape) own += s.second.capacity() * sizeof(glm::vec3);
    printf("live scan, Undo: at most %.0f MB, of that %.0f MB of this test\n", PeakMemory(), own / 1048576.0);
    shapes.resize(5);
    Textures(r, std::string(argv[2]) + "/model");

    // back to the start, then a new scan; the same with Clear
    r.PreviewChange(INT_MIN / 2);
    r.Undo(true, true);
    CHECK(Frames(r) == 0 && Screen(r).empty() && r.frame_index == -1);
    for (int i = 0; i < 5; ++i) Scan(r, from, i);
    CHECK(Frames(r) == 5 && Screen(r) == shapes[4]);
    r.binder_.Acquire();
    r.render_mutex_.lock();
    r.frame_index = -1;
    r.scan->Clear();
    r.frames.Clear(r.dataset);
    r.render_mutex_.unlock();
    r.binder_.Release();
    CHECK(Frames(r) == 0 && Screen(r).empty());
    r.Undo(true, true);
    CHECK(Screen(r).empty());
    Scan(r, from, 7);
    CHECK(Frames(r) == 1 && !Screen(r).empty());

    // a frame whose files are cut off is left out, one without a picture is not
    for (int i = 8; i < 12; ++i) Scan(r, from, i);
    r.dataset->Flush();
    remove(r.dataset->GetFileName(1, ".jpg").c_str());
    remove(r.dataset->GetFileName(2, ".pcl").c_str());
    truncate(r.dataset->GetFileName(3, ".pcl").c_str(), 1000);
    truncate(r.dataset->GetFileName(4, ".bin").c_str(), 1000);
    const int errors = Errors::Count();
    r.PreviewChange(-1);
    r.PreviewChange(1);
    CHECK(Errors::Count() == errors);
    r.Undo(false, true);
    CHECK(!Screen(r).empty() && Errors::Count() == errors + 3);

    done = true;
    screen.join();
    printf("longest wait of the screen for the scan: %.1f ms\n", waited);
    printf(failures ? "%d check(s) FAILED\n" : "all checks passed\n", failures);
    fflush(stdout);
    _exit(failures ? 1 : 0);  // the app's threads never end
}
