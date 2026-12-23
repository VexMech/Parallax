#include "gl/blockbuffers.h"

#include <cstdint>
#include <vector>

namespace oc {

    void BlockBuffers::Prune(const parallax::LiveScan& scan) {
        EGLContext current = eglGetCurrentContext();
        if (current != context_) {
            //buffers of another (destroyed) context: forget the names, nothing to delete
            cache_.clear();
            context_ = current;
            version_ = 0;
        }
        if (version_ == scan.Version())
            return;
        version_ = scan.Version();
        for (auto it = cache_.begin(); it != cache_.end();) {
            if (!scan.Pieces().count(it->first)) {
                Delete(it->second);
                it = cache_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void BlockBuffers::Draw(const parallax::BlockIndex& index, const parallax::LiveScan::Piece& piece, GLRenderer* renderer) {
        Entry& entry = cache_[index];
        if (entry.version != piece.version) {
            const parallax::Mesh mesh = piece.Joined();
            if (!entry.vbo)
                glGenBuffers(1, &entry.vbo);
            if (!entry.ibo)
                glGenBuffers(1, &entry.ibo);
            size_t v = sizeof(glm::vec3) * mesh.vertices.size();
            size_t c = sizeof(glm::u8vec4) * mesh.vertices.size();
            size_t f = sizeof(glm::uvec3) * mesh.triangles.size();
            glBindBuffer(GL_ARRAY_BUFFER, entry.vbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(v + v + c), nullptr, GL_STATIC_DRAW);
            glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)v, mesh.vertices.data());
            glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)v, (GLsizeiptr)v, mesh.normals.data());
            glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(v + v), (GLsizeiptr)c, mesh.colours.data());
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, entry.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)f, mesh.triangles.data(), GL_STATIC_DRAW);
            entry.version = piece.version;
            stats_.uploads++;
            stats_.uploadBytes += v + v + c + f;
            entry.count = (GLsizei)(mesh.triangles.size() * 3);
            entry.vertices = (uint32_t)mesh.vertices.size();
        }

        size_t v = sizeof(glm::vec3) * entry.vertices;
        GLSL::CurrentShader()->UniformMatrix("MVP", glm::value_ptr(renderer->camera.projection * renderer->camera.GetView()));
        glBindBuffer(GL_ARRAY_BUFFER, entry.vbo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, entry.ibo);
        //with a buffer bound, the attribute "pointers" are byte offsets into it
        GLSL::CurrentShader()->Attrib(reinterpret_cast<float*>((uintptr_t)0),
                                      reinterpret_cast<float*>((uintptr_t)v), 0,
                                      reinterpret_cast<unsigned int*>((uintptr_t)(v + v)));
        glDrawElements(GL_TRIANGLES, entry.count, GL_UNSIGNED_INT, nullptr);
        stats_.draws++;
    }

    BlockBuffers::Stats BlockBuffers::TakeStats() {
        Stats output = stats_;
        output.blocks = cache_.size();
        stats_ = Stats();
        return output;
    }

    void BlockBuffers::Reset() {
        cache_.clear();
        version_ = 0;
        context_ = eglGetCurrentContext();
    }

    void BlockBuffers::Finish() {
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    void BlockBuffers::Delete(Entry& entry) {
        if (entry.vbo)
            glDeleteBuffers(1, &entry.vbo);
        if (entry.ibo)
            glDeleteBuffers(1, &entry.ibo);
        entry.vbo = 0;
        entry.ibo = 0;
    }
}
