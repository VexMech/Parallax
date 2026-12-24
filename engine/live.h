// The scan while it is being made: the map, its mesh in pieces for the screen, and undo. Overview: README.md.
//
// Threads: Pieces(), Version(), Show(), HideAll() and Clear() belong to the screen, under one lock of the caller.
// Everything but Pieces() and Version() is called by one thread at a time; what is not in the list needs no lock,
// so the screen never waits for fusing or meshing.
// SPDX-FileCopyrightText: 2026 Parallax contributors
// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <functional>
#include <string>

#include "engine.h"

namespace parallax {

class LiveScan {
public:
    // What is drawn at once: 2x2x2 blocks. Its corner is at index * 2 * kSide * voxel.
    struct Piece {
        uint64_t version = 0;  // another number after every change, in no other piece or scan
        Mesh blocks[8];
        Mesh Joined() const;
    };
    using PieceMap = std::unordered_map<BlockIndex, Piece, BlockHash>;

    explicit LiveScan(const Settings& settings) : settings_(settings), engine_(new Engine(settings)) {}
    float Voxel() const { return settings_.voxel; }
    const Engine& Map() const { return *engine_; }

    // Fuses one frame and returns the new meshes of the blocks it changed. Empty: it had no depth in range, or
    // changed nothing, and need not be kept.
    std::vector<BlockMesh> Fuse(const DepthMap& depth, const ColourImage& colour, const glm::mat4& camera_to_world);

    // Undo. Every kept frame has a number (0, 1, 2 ...); the caller stores Pack(its changes) under that number.
    void Remember(int frame, const std::vector<BlockMesh>& changes);
    static std::string Pack(const std::vector<BlockMesh>& changes);
    static std::vector<BlockMesh> Unpack(const std::string& bytes);

    // A look back: what to Show() so that the screen is as it was after `frame` (-1: before the first one), or
    // forward again. `read` gives the stored bytes of a frame. The map itself does not change.
    std::vector<BlockMesh> LookBack(int frame, const std::function<std::string(int)>& read);

    // To go back for good, the map is made again from the frames that are kept: StartAgain(), FuseAgain() for each
    // of them, FinishAgain(their number), then HideAll() and Show() what that returned.
    void StartAgain();
    void FuseAgain(const DepthMap& depth, const ColourImage& colour, const glm::mat4& camera_to_world);
    std::vector<BlockMesh> FinishAgain(int frames);

    void Clear();

    // The screen.
    void Show(std::vector<BlockMesh>& changes);  // hands back the meshes that were there, to be freed without the lock
    void HideAll();
    const PieceMap& Pieces() const { return pieces_; }
    uint64_t Version() const { return version_; }  // another number after every change of a piece

    size_t MemoryBytes() const { return engine_->MemoryBytes(); }

private:
    struct Past {
        std::vector<glm::ivec2> changed;  // in which frames: from .x to .y
        int shown = -1;                   // the frame whose mesh is on the screen
        int Before(int frame) const;      // the last change until then, or -1
    };
    void Collect();

    const Settings settings_;
    std::unique_ptr<Engine> engine_;
    std::unordered_map<BlockIndex, Past, BlockHash> past_;
    std::unordered_map<BlockIndex, Mesh, BlockHash> again_;
    int uncollected_ = 0;
    PieceMap pieces_;
    uint64_t version_ = 0;
};

}  // namespace parallax
