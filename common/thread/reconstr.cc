#include <android/log.h>
#include <time.h>
#include <climits>
#include <sstream>
#include <unistd.h>

#include <arcore/service.h>
#include <thread/reconstr.h>

namespace oc {

    cv::Ptr< cv::ORB > detector = cv::ORB::create();
    cv::Ptr< cv::ORB > extractor = cv::ORB::create();
    cv::BFMatcher matcher( cv::NORM_HAMMING2, true );

    Reconstruction* g_reconstruction = nullptr;

    // The voxel map takes at most about 256 MB of memory (6 KB per block): beyond that the parts farthest from the
    // camera wait in a temporary file. Nothing is lost, so stored datasets are processed with it too.
    const size_t kMaxBlocks = 40000;

    // The frame jobs below run on the reconstruction worker (Reconstruction::RunJob)
    // while it holds binder_; RunJob gives binder_ back after they return.

    void ProcessReconstruction();

    // An image as the engine reads it. Its data starts with the bottom row.
    parallax::ColourImage ColourOf(Image* image, const parallax::Camera& camera) {
        parallax::ColourImage colour;
        colour.camera = camera;
        colour.width = image->GetWidth();
        colour.height = image->GetHeight();
        colour.pixel_bytes = 4;
        colour.stride = -colour.width * 4;
        colour.data = image->GetData() + (size_t)(colour.height - 1) * colour.width * 4;
        colour.extend = true;   //the depth image shows more than the colour image
        return colour;
    }

    // The points of the frame in the camera frame.
    std::vector<glm::vec4> CameraPoints(const Reconstruction& r) {
        std::vector<glm::vec4> points;
        const glm::mat4 world2camera = glm::inverse(r.frame_pose[COLOR_CAMERA]);
        points.reserve(r.frame_points.size());
        for (const glm::vec4& p : r.frame_points)
            points.emplace_back(glm::vec3(world2camera * glm::vec4(glm::vec3(p), 1.0f)), p.w);
        return points;
    }

    // Goes on recording if the camera is where ARCore says; fuses nothing.
    void ProcessPositionCheck() {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        Reconstruction* r = g_reconstruction;
        const std::vector<glm::vec4> points = CameraPoints(*r);
        const parallax::DepthMap depth = parallax::DepthFromPoints(points.data(), points.size(), r->GetCamera());
        const bool sure = r->position_check.Add(r->scan->Map(), depth, r->frame_pose[COLOR_CAMERA]);
        if (sure) {
            r->waiting_ = false;
            r->t3dr_is_running_ = true;
            r->recording_changed = true;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        __android_log_print(ANDROID_LOG_INFO, "3DScanPosition",
                            "overlap %.2f, agreement %.2f, elsewhere %.2f: %s, %.0f ms", r->position_check.overlap,
                            r->position_check.agreement, r->position_check.elsewhere, sure ? "sure, recording" : "not sure",
                            (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) * 1e-6);
    }

    void ProcessDummy() {
        // Not scanning: hold the token for 100 ms so the GL thread refreshes the
        // frame fields (camera image, pose) at about 10 Hz instead of every frame.
        usleep(100000);
    }

    void ProcessPoseCorrection() {

        double best_accuracy = INT_MAX;
        glm::mat4 orig_mat = g_reconstruction->frame_viewmat;
        glm::mat4 best_mat = g_reconstruction->frame_viewmat;
        Reconstruction::CVDescription camera = g_reconstruction->DetectFeatures(g_reconstruction->request_image);
        Reconstruction::CVDescription render = g_reconstruction->DetectFeatures(g_reconstruction->rendered_image);
        g_reconstruction->request_newprojection = false;

        //validate continuity
        if (camera.keypoints.empty() || render.keypoints.empty()) {
            ProcessReconstruction();
            return;
        }

        //convert points into 3D
        std::vector<glm::vec3> points3d;
        float w = g_reconstruction->request_image->GetWidth();
        float h = g_reconstruction->request_image->GetHeight();
        // static_meshes_ and the camera are also used by the GL thread
        std::unique_lock<std::mutex> render_lock(g_reconstruction->render_mutex_);
        glm::mat4 projection = g_reconstruction->scene.renderer->camera.projection;
        if (g_reconstruction->scene.static_meshes_.empty()) {
            glm::mat4 screen2world = glm::inverse(g_reconstruction->frame_pose[SCREEN_CAMERA]);
            for (cv::KeyPoint& p : render.keypoints) {
                glm::vec4 depth = g_reconstruction->rendered_depth->GetColorRGBA(p.pt.x, p.pt.y);
                float x = 2.0f * p.pt.x / w - 1.0f;
                float y = 2.0f * p.pt.y / h - 1.0f;
                float z = (depth.r + depth.g + depth.b) / 255.0f * 2.0f;
                glm::vec4 v = screen2world * glm::vec4(x, y, z, 1.0f);
                points3d.emplace_back(v / fabs(v.w));
            }
        } else {
            std::vector<glm::vec2> points2d;
            for (cv::KeyPoint& p : render.keypoints) {
                points2d.emplace_back(p.pt.x, h - p.pt.y);
            }
            points3d = g_reconstruction->selector.Transform(g_reconstruction->scene.static_meshes_,
                                                            g_reconstruction->frame_pose[SCREEN_CAMERA],
                                                            points2d);
        }
        render_lock.unlock();

        std::vector<cv::DMatch> allMatches, matches;
        matcher.match(camera.descriptors, render.descriptors, allMatches);
        for (cv::DMatch& m : allMatches) {
            cv::Point2f p1 = camera.keypoints[m.queryIdx].pt;
            cv::Point2f p2 = render.keypoints[m.trainIdx].pt;
            float dx = p1.x - p2.x;
            float dy = p1.y - p2.y;
            float diff = sqrt(dx * dx + dy * dy);
            if (diff < 10) {
                matches.push_back(m);
            }
        }

        while (true) {
            while (true) {

                //get next matrix
                if (g_reconstruction->request_matrix.empty()) {
                    break;
                }
                glm::mat4 matrix = g_reconstruction->request_matrix[0];
                g_reconstruction->request_matrix.erase(g_reconstruction->request_matrix.begin());

                //reproject CV descriptors
                glm::mat4 m = projection * matrix;
                for (int i = 0; i < points3d.size(); i++) {
                    glm::vec4 v = m * glm::vec4(points3d[i], 1);
                    v /= fabs(v.w);
                    v = 0.5f * v + 0.5f;
                    render.keypoints[i].pt.x = v.x * w;
                    render.keypoints[i].pt.y = v.y * h;
                }

                //determine pose accuracy
                double accuracy = g_reconstruction->GetAccuracy(matches, camera, render);

                //decision on better pose
                if (best_accuracy > accuracy) {
                    best_accuracy = accuracy;
                    best_mat = matrix;
                }
            }

            //apply value
            g_reconstruction->frame_pose = ARCoreService::GetPose(g_reconstruction->frame_calibration, best_mat);
            g_reconstruction->frame_viewmat = best_mat;

            //next steps
            if ((g_reconstruction->request_distance > 0.0005f) && (best_accuracy != INT_MAX)) {
                g_reconstruction->request_distance *= 0.25f;
                g_reconstruction->AddPoses();
            } else {
                break;
            }
        }

        /*
        g_reconstruction->event_mutex_.lock();
        sprintf(g_reconstruction->pose_feedback, "%f", best_accuracy);
        g_reconstruction->event_mutex_.unlock();
        usleep(1000000);
         */


        //start reconstruction
        if (best_accuracy > 3.0f) {
            g_reconstruction->frame_pose = ARCoreService::GetPose(g_reconstruction->frame_calibration, orig_mat);
            g_reconstruction->frame_viewmat = orig_mat;
        }
        ProcessReconstruction();
    }

    void ProcessReconstruction() {

        //quit if there is nothing to be processed
        if (g_reconstruction->frame_points.empty()) {
            return;
        }

        //per-stage timing of one fused frame (logcat tag 3DScanJob): what limits the fusion rate
        struct timespec job_t0;
        clock_gettime(CLOCK_MONOTONIC, &job_t0);
        double job_ms[6] = {0};
        int job_stage = 0;
        auto job_mark = [&]() {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            job_ms[job_stage++] = (t.tv_sec - job_t0.tv_sec) * 1e3 + (t.tv_nsec - job_t0.tv_nsec) * 1e-6;
        };

        Reconstruction* r = g_reconstruction;
        const glm::mat4 pose = r->frame_pose[COLOR_CAMERA];
        r->frame_pose[OPENGL_CAMERA] = r->frame_viewmat;

        //points in the camera frame, for phones without a depth image with estimated ones
        std::vector<glm::vec4> points;
        if (r->frame_sparse) {
            r->depth.ADD(r->frame_points, pose, r->frame_image);
            points = r->depth.Points();
        } else {
            points = CameraPoints(*r);
        }
        const parallax::Camera camera = r->GetCamera();
        const parallax::DepthMap depth = parallax::DepthFromPoints(points.data(), points.size(), camera);
        job_mark(); //0: depth image

        std::vector<parallax::BlockMesh> changes = r->scan->Fuse(depth, ColourOf(r->frame_image, camera), pose);
        if (changes.empty()) {
            return;
        }
        job_mark(); //1: fusion and mesh

        //confirm that frame is in dataset
        r->dataset->WriteDistortion(r->frame_distortion);
        r->frames.Add(r->frame_image, r->frame_timestamp, camera, r->frame_pose, r->dataset);
        job_mark(); //2: texture frame (JPEG, sharpness, pose files)

        //in memory: GetLatestIndex reads state.txt, which would wait for the queued writes
        const int index = r->frames.GetLastAdded();
        r->dataset->WritePreview(index, parallax::LiveScan::Pack(changes));
        std::vector<Component> holes;
        if (r->holes_filling) holes = FindHoles(changes);
        //a frame that comes during a look back ends it: first show the scan up to the frame before
        std::vector<parallax::BlockMesh> latest;
        if (r->frame_index != index - 1)
            latest = r->scan->LookBack(index - 1, [r](int i) { return r->dataset->ReadPreview(i); });
        r->scan->Remember(index, changes);
        {
            std::lock_guard<std::mutex> render_lock(r->render_mutex_);
            r->scan->Show(latest);
            r->scan->Show(changes);
            r->frame_index = index;
        }
        job_mark(); //3: preview file, show

        r->dataset->WritePointCloud(index, points);
        job_mark(); //4: point cloud file

        //postprocess pointcloud
        if (r->frame_sparse) {
            r->depth.RES(r->scan->Voxel());
            r->depth.UPD(r->frame_image, pose, true);
            if (r->holes_filling) r->depth.ADD(holes, pose, false);
        }
        job_mark(); //5: post-process
        __android_log_print(ANDROID_LOG_INFO, "3DScanJob",
                            "frame %d: %d points, total %.0f ms = depth %.1f, fusion %.1f, "
                            "texture frame %.0f, show %.1f, pcl %.0f, post %.0f; writer queue %d; map %.0f MB",
                            index, (int)points.size(), job_ms[5], job_ms[0], job_ms[1] - job_ms[0],
                            job_ms[2] - job_ms[1], job_ms[3] - job_ms[2], job_ms[4] - job_ms[3], job_ms[5] - job_ms[4],
                            r->dataset->Pending(), r->scan->MemoryBytes() / 1048576.0);

        //photo mode
        if (g_reconstruction->photo_mode) {
            g_reconstruction->t3dr_is_running_ = false;
        }

        g_reconstruction->request_newprojection = true;
    }

    Reconstruction::Reconstruction() : scan(new parallax::LiveScan(parallax::Settings())) {
        dataset = nullptr;
        // Capacity 2, not 1: a job gives binder_ back just before it returns, so the GL
        // thread can post the next frame while the worker still counts the old job as
        // running. binder_ still allows only one frame in flight.
        worker_ = new Worker("3dr-worker", 2);
        recording_changed = false;
        waiting_ = false;
        paused = true;
        tracked = false;
        lost = false;
        photo_mode = false;
        request_newprojection = true;
        t3dr_is_running_ = false;

        sprintf(pose_feedback, "");
        g_reconstruction = this;
        selector.Init(360, 640);
    }

    void Reconstruction::AddPoses() {
        float m = request_distance;
        float step = request_distance * 0.25f;
        for (float x = -m; x <= m; x += step) {
            for (float y = -m; y <= m; y += step) {
                for (float z = -m; z <= m; z += step) {
                    if ((fabs(x) > 0) || (fabs(y) > 0) || (fabs(z) > 0)) {
                        if (fabs(x) + fabs(y) + fabs(z) < request_distance * 1.5f) {
                            glm::mat4 mat = frame_viewmat;
                            mat[3][0] += x;
                            mat[3][1] += y;
                            mat[3][2] += z;
                            request_matrix.push_back(mat);
                        }
                    }
                }
            }
        }
    }

    Reconstruction::CVDescription Reconstruction::DetectFeatures(Image* frame) {
        cv::Mat mat(frame->GetHeight(), frame->GetWidth(), CV_8UC1);
        for (int x = 0; x < frame->GetWidth(); x++) {
            for (int y = 0; y < frame->GetHeight(); y++) {
                glm::ivec4 color = frame->GetColorRGBA(x, y);
                mat.at<uchar>(y, x) = (color.r + color.g + color.b) / 3;
            }
        }
        CVDescription output;
        detector->detect(mat, output.keypoints);
        if (!output.keypoints.empty()) {
            extractor->compute(mat, output.keypoints, output.descriptors);
        }
        return output;
    }

    double Reconstruction::GetAccuracy(std::vector<cv::DMatch>& matches, Reconstruction::CVDescription& a, Reconstruction::CVDescription& b) {
        std::vector<float> errors;
        for (cv::DMatch& m : matches) {
            cv::Point2f p1 = a.keypoints[m.queryIdx].pt;
            cv::Point2f p2 = b.keypoints[m.trainIdx].pt;
            float dx = p1.x - p2.x;
            float dy = p1.y - p2.y;
            float diff = sqrt(dx * dx + dy * dy);
            errors.push_back(diff);
        }
        double error = INT_MAX;
        if (!errors.empty()) {
            error = 0;
            int size = errors.size() / 2;
            std::sort(errors.begin(), errors.end());
            for (int i = 0; i < size; i++) {
                error += errors[i] / (float)size;
            }
        }
        return error;
    }

    parallax::Camera Reconstruction::GetCamera() {
        const float w = frame_image->GetWidth(), h = frame_image->GetHeight();
        const glm::mat4& m = frame_calibration;
        return {std::fabs(w * m[0][0] / 2.0f), std::fabs(h * m[1][1] / 2.0f),
                std::fabs(w * (1.0f - m[2][0]) / 2.0f), std::fabs(h * (1.0f - m[2][1]) / 2.0f)};
    }

    std::string Reconstruction::GetEvent() {
        event_mutex_.lock();
        std::string output = event_;
        if (strlen(pose_feedback) > 0)
            output = pose_feedback;

        if (lost)
            output = tracked ? "MT_LOST" : "MT_INIT";
        {
            std::lock_guard<std::mutex> progress_lock(progress_mutex_);
            if (!progress_.empty())
                output = progress_;
        }
        if (!GLSL::GetError().empty())
            output = GLSL::GetError();
        event_ = "";
        event_mutex_.unlock();
        return output;
    }

    void Reconstruction::SetProgress(std::string value) {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        progress_ = std::move(value);
    }

    void Reconstruction::PreviewChange(int frames) {
        binder_.Acquire();
        try {
            const int last = this->frames.GetLatestIndex(dataset);
            const int frame = (int)glm::clamp((long)frame_index + frames, -1L, (long)last);
            std::vector<parallax::BlockMesh> changes =
                    scan->LookBack(frame, [this](int i) { return dataset->ReadPreview(i); });
            std::lock_guard<std::mutex> render_lock(render_mutex_);
            scan->Show(changes);
            frame_index = frame;
        } catch (const std::exception& e) {   // mostly std::bad_alloc
            LOGE("Undo preview failed: %s", e.what());
            Errors::Report("undo preview", 0);
        }
        binder_.Release();
    }

    bool Reconstruction::EnsurePoseRenderer(int w, int h) {
        if (renderer)
            return true;
        renderer = new GLRenderer();
        if (!renderer->Init(scene.renderer->width, scene.renderer->height, w, h)) {
            //no render-to-texture: pose correction would compare blank images; the error
            //is reported (Errors), fuse without pose correction from now on
            delete renderer;
            renderer = nullptr;
            pose_correction = false;
            LOGE("Pose correction off: render-to-texture not available");
            return false;
        }
        return true;
    }

    void Reconstruction::RenderGL(glm::mat4 view) {
        int w = request_image->GetWidth();
        int h = request_image->GetHeight();
        if (!EnsurePoseRenderer(w, h))
            return;
        glClearColor(1, 1, 1, 1);
        renderer->Rtt(true);
        glViewport(0, 0, w, h);
        scene.CustomRender(frame_calibration * view);
        renderer->Rtt(false);

        if (rendered_image) {
            delete rendered_image;
        }
        rendered_image = renderer->ReadRtt(0, 0, w, h);
    }

    void Reconstruction::Setup(double res, double dmin, double dmax, int noise, bool holesFilling,
                               bool poseCorrection, bool clearing, std::string dataset_path) {
        holes_filling = holesFilling;
        pose_correction = poseCorrection;
        lost = true;

        binder_.Acquire();
        delete dataset;
        dataset = new Dataset(dataset_path);

        parallax::Settings settings;
        settings.voxel = (float)fabs(res);
        settings.min_depth = (float)dmin;
        settings.max_depth = (float)dmax;
        settings.clear_space = clearing;
        settings.min_piece_vertices = noise;
        settings.max_blocks = kMaxBlocks;
        std::unique_ptr<parallax::LiveScan> fresh(new parallax::LiveScan(settings));
        {
            std::lock_guard<std::mutex> render_lock(render_mutex_);
            scan.swap(fresh);
            frame_index = -1;
        }
        binder_.Release();
    }


    void Reconstruction::SetPhotoMode(bool on) {
        binder_.Acquire();
        photo_mode = on;
        waiting_ = false;
        binder_.Release();
    }

    void Reconstruction::SetRecording(bool on) {
        binder_.Acquire();
        t3dr_is_running_ = on;
        waiting_ = false;
        binder_.Release();
    }

    void Reconstruction::PositionLost(bool can_check) {
        position_check.Restart();
        //nothing scanned yet: any position is right
        if (!t3dr_is_running_ || (frame_index < 0))
            return;
        t3dr_is_running_ = false;
        waiting_ = can_check && !photo_mode;
        recording_changed = true;
        LOGI("Position lost%s", waiting_ ? ", waiting until it is sure again" : "");
        if (!waiting_) {
            std::lock_guard<std::mutex> event_lock(event_mutex_);
            sprintf(pose_feedback, "MT_JUMP");
        }
    }

    void Reconstruction::Pause(bool can_check) {
        binder_.Acquire();
        position_check.Restart();
        if (t3dr_is_running_ && can_check && !photo_mode)
            waiting_ = true;
        t3dr_is_running_ = false;
        binder_.Release();
    }

    void Reconstruction::Start(ReconstructionThread thread) {
        // binder_ is taken, so no other frame job is queued or will start.
        // If the job cannot be queued the frame is dropped and the token given back.
        if (!worker_->Post([this, thread] { RunJob(thread); })) {
            binder_.Release();
        }
    }

    void Reconstruction::RunJob(ReconstructionThread thread) {
        try {
            switch (thread) {
                case DUMMY:
                    ProcessDummy();
                    break;
                case POSE_CORRECTION:
                    ProcessPoseCorrection();
                    break;
                case RECONSTRUCTION:
                    ProcessReconstruction();
                    break;
                case POSITION_CHECK:
                    ProcessPositionCheck();
                    break;
            }
        } catch (const std::exception& e) {
            LOGE("Reconstruction job %d failed: %s", (int)thread, e.what());
            Errors::Report("reconstruction", (int)thread);
        } catch (...) {
            LOGE("Reconstruction job %d failed", (int)thread);
            Errors::Report("reconstruction", (int)thread);
        }
        binder_.Release();
    }

    bool StoredFrame::Read(Dataset* dataset, int index, const parallax::Camera& last) {
        //a frame without its pose would be fused at the origin
        if (!dataset->HasPose(index) || !dataset->HasPointCloud(index)) {
            Errors::Report("dataset: frame without pose or points", index);
            return false;
        }
        camera = last;
        double info[6];
        if (dataset->ReadFrameInfo(index, info) == 6)
            camera = {(float)info[4], (float)info[5], (float)info[2], (float)info[3]};
        pose = dataset->ReadPose(index)[COLOR_CAMERA];
        const std::vector<glm::vec4> points = dataset->ReadPointCloud(index);
        depth = parallax::DepthFromPoints(points.data(), points.size(), camera);
        return true;
    }

    void Reconstruction::Undo(bool fromUser, bool colours) {
        binder_.Acquire();
        try {
            const int last = this->frames.GetLatestIndex(dataset);
            if (!fromUser || (frame_index < last)) {
                for (int i = last; fromUser && (i > frame_index); i--)
                    frames.DeleteLast(dataset);
                FuseDataset(colours);
            }
        } catch (const std::exception& e) {   // mostly std::bad_alloc
            LOGE("Undo failed: %s", e.what());
            Errors::Report("undo", 0);
        }
        SetProgress("");
        request_newprojection = true;
        event_mutex_.lock();
        sprintf(pose_feedback, "");
        event_mutex_.unlock();
        binder_.Release();
    }

    void Reconstruction::FuseDataset(bool colours) {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        int count = 0, width = 0, height = 0;
        double cx = 0, cy = 0, fx = 0, fy = 0;
        dataset->ReadState(count, width, height, cx, cy, fx, fy);
        const parallax::Camera last{(float)fx, (float)fy, (float)cx, (float)cy};
        scan->StartAgain();
        for (int i = 0; i < count; i++) {
            std::ostringstream ss;
            ss << "CONVERT " << i + 1 << "/" << count + 1;
            SetProgress(ss.str());
            StoredFrame frame;
            if (!frame.Read(dataset, i, last))
                continue;
            parallax::ColourImage colour;
            std::unique_ptr<Image> image;
            if (colours) {
                image.reset(new Image(dataset->GetFileName(i, ".jpg")));
                if ((image->GetWidth() == width) && (image->GetHeight() == height))
                    colour = ColourOf(image.get(), frame.camera);
                else
                    Errors::Report("Undo frame image", i);   //unreadable: the depth still counts
            }
            scan->FuseAgain(frame.depth, colour, frame.pose);
        }
        std::vector<parallax::BlockMesh> all = scan->FinishAgain(count);
        {
            std::lock_guard<std::mutex> render_lock(render_mutex_);
            scan->HideAll();
            scan->Show(all);
            frame_index = count - 1;
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);
        LOGI("%d frames fused again in %.1f s, map %.0f MB", count,
             (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9, scan->MemoryBytes() / 1048576.0);
    }

    std::vector<Mesh> Reconstruction::ExportScan() {
        std::vector<Mesh> output;
        for (const auto& piece : scan->Pieces()) {
            const parallax::Mesh joined = piece.second.Joined();
            Mesh mesh;
            mesh.vertices = joined.vertices;
            for (const glm::u8vec4& c : joined.colours)
                mesh.colors.push_back(File3d::CodeColor(glm::ivec3(c)));
            for (const glm::uvec3& t : joined.triangles)
                mesh.indices.insert(mesh.indices.end(), {t.x, t.y, t.z});
            output.push_back(mesh);
        }
        return output;
    }
}
