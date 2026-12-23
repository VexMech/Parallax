#ifndef GL_BLOCKBUFFERS_H
#define GL_BLOCKBUFFERS_H

#include <unordered_map>
#include <EGL/egl.h>

#include <live.h>

#include "gl/renderer.h"

namespace oc {

    /**
     * GPU buffers for the pieces of the live scan (review P1).
     *
     * The scan used to be drawn from client-side arrays, so every piece's vertices,
     * normals, colours and faces went to the GPU again in every frame (and up to three
     * more times per frame with pose correction). Now each piece gets one VBO
     * (positions, normals, colours one after the other) and one IBO, uploaded only when
     * that piece changes (LiveScan::Piece::version) and deleted when the piece goes away
     * (checked when LiveScan::Version changes).
     *
     * GL thread only. Draw/Prune are called with render_mutex_ held, as the scan's
     * pieces are. If the EGL context changes (the old one and its buffers are gone),
     * the cache forgets its buffer names without deleting them.
     */
    class BlockBuffers {
    public:
        /** Call once per pass before Draw: handles a new EGL context and removed pieces. */
        void Prune(const parallax::LiveScan& scan);
        /** Draws one piece with the current shader, uploading it first if it changed. */
        void Draw(const parallax::BlockIndex& index, const parallax::LiveScan::Piece& piece, GLRenderer* renderer);
        /** Unbinds the buffers, so later client-array draws work. Call after the Draws. */
        void Finish();
        /** Forgets every buffer name without deleting it: call when a new EGL context was
         *  created (onSurfaceCreated); the old context's buffers are gone with it. Prune
         *  also compares the current context, as a second guard. */
        void Reset();

        /** Statistics since the last TakeStats (for the once-per-second draw log). */
        struct Stats { int draws = 0; int uploads = 0; size_t uploadBytes = 0; size_t blocks = 0; };
        Stats TakeStats();

    private:
        struct Entry {
            uint64_t version = 0;
            GLuint vbo = 0;
            GLuint ibo = 0;
            GLsizei count = 0;      // indices
            uint32_t vertices = 0;
        };

        void Delete(Entry& entry);

        std::unordered_map<parallax::BlockIndex, Entry, parallax::BlockHash> cache_;
        uint64_t version_ = 0;
        Stats stats_;
        EGLContext context_ = EGL_NO_CONTEXT;
    };
}

#endif
