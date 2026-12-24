#ifndef THREAD_RECONSTRUCTION_H
#define THREAD_RECONSTRUCTION_H

#include <atomic>
#include <memory>
#include <mutex>

#include <data/dataset.h>
#include <data/frames.h>
#include <editor/selector.h>
#include <live.h>
#include <position.h>
#include <tango/retango.h>
#include <thread/errors.h>
#include <thread/scene.h>
#include <thread/worker.h>

#include <opencv2/core.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/imgcodecs.hpp>

namespace oc {

    /** One frame of a dataset, as the engine needs it. */
    struct StoredFrame {
        parallax::Camera camera;    // of the colour image, whose pose the depth shares
        glm::mat4 pose;             // camera to world
        parallax::DepthMap depth;
        /** False: the frame has no pose or no points (the process was killed while writing them).
         *  `last` is the camera of the dataset's state, for datasets without one for each frame. */
        bool Read(Dataset* dataset, int index, const parallax::Camera& last);
    };

    class Reconstruction {
    public:
        enum ReconstructionThread { DUMMY, POSE_CORRECTION, RECONSTRUCTION, POSITION_CHECK };

        struct CVDescription {
            std::vector< cv::KeyPoint > keypoints;
            cv::Mat descriptors;
        };

        Reconstruction();
        void AddPoses();
        CVDescription DetectFeatures(Image* frame);
        double GetAccuracy(std::vector<cv::DMatch>& matches, Reconstruction::CVDescription& a, Reconstruction::CVDescription& b);
        /** The live mesh as a model, one part for each piece. Call with render_mutex_ taken. */
        std::vector<Mesh> ExportScan();
        /** The camera of the frame_* fields. */
        parallax::Camera GetCamera();
        std::string GetEvent();
        /** What long work after the scan (or Undo) is doing now, "" for nothing; from any thread. */
        void SetProgress(std::string value);
        /** Shows the scan as it was that many frames earlier (negative) or later. */
        void PreviewChange(int frames);
        void RenderGL(glm::mat4 matrix);
        /** GL thread: creates the pose-correction renderer (w x h render target). False if
         *  its FBO cannot be made; pose correction is then turned off. */
        bool EnsurePoseRenderer(int w, int h);
        void Setup(double res, double dmin, double dmax, int noise, bool holesFilling,
                   bool poseCorrection, bool clearing, std::string dataset_path);
        void SetPhotoMode(bool on);
        /** Records or not, because the user said so: the scan does not go on by itself any more. */
        void SetRecording(bool on);
        /** The camera is not where it was, or ARCore does not know where: stops recording. With `can_check` it goes
         *  on by itself as soon as POSITION_CHECK jobs find that the position is right. Call with binder_ and
         *  render_mutex_ taken. */
        void PositionLost(bool can_check);
        /** The app goes to the background: the same. Takes binder_ itself. */
        void Pause(bool can_check);
        /** Runs one frame job on the worker. Call with binder_ taken; the job gives
         *  it back when it ends (or Start does, if the frame has to be dropped). */
        void Start(ReconstructionThread thread);
        /** Body of a frame job, on the worker thread. Gives binder_ back. */
        void RunJob(ReconstructionThread thread);
        /** Fuses the frames of the dataset again. fromUser: leaves out the frames after the one shown
         *  (PreviewChange), for good. Without colours the mesh is grey, which is faster. */
        void Undo(bool fromUser, bool colours);

    private:
        void FuseDataset(bool colours);

    public:
        //objects
        Dataset* dataset;
        Retango depth;
        Scene scene;
        std::unique_ptr<parallax::LiveScan> scan;   // never null; what needs which lock: live.h
        ScanFrames frames;
        //synchronisation
        // binder_: the right to use the frame_* fields, the scan's voxel map and the
        // dataset. Taken by the GL thread for a frame and given back by the worker
        // (see FrameToken); everybody else takes and gives it back on one thread.
        // Lock order: binder_, then render_mutex_, then event_mutex_, then
        // progress_mutex_ (guards progress_ only).
        FrameToken binder_;
        std::mutex render_mutex_;
        std::mutex event_mutex_;
        std::mutex progress_mutex_;
        // One persistent reconstruction thread; binder_ keeps it to one frame job at a time.
        // Never deleted (see Worker).
        Worker* worker_;
        //frame data
        glm::mat4 frame_calibration;
        std::vector<float> frame_distortion;
        glm::mat4 frame_viewmat;
        Image* frame_image = 0;
        std::vector<glm::vec4> frame_points;
        std::vector<glm::mat4> frame_pose;
        double frame_timestamp;
        bool frame_sparse;
        bool holes_filling;
        bool photo_mode;
        bool pose_correction;
        std::atomic<bool> t3dr_is_running_;
        //was recording when the position was lost: goes on once it is sure (never together with the above)
        std::atomic<bool> waiting_;
        parallax::PositionCheck position_check;     // binder_
        //tracking
        std::string event_;
        std::string progress_;
        std::atomic<bool> recording_changed;        // not by the user: Main has to show it
        std::atomic<bool> paused;
        std::atomic<bool> tracked;
        std::atomic<bool> lost;
        char pose_feedback[1024];
        //pose correction
        Selector selector;
        GLRenderer* renderer = nullptr;
        Image* rendered_depth = 0;
        Image* rendered_image = 0;
        Image* request_image = 0;
        float request_distance;
        bool request_newprojection;
        std::vector<glm::mat4> request_matrix;
        //the last frame of the scan that is on the screen, -1: none
        int frame_index = -1;
    };
}
#endif