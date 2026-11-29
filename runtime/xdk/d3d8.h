#pragma once
#include <atomic>
#include <mutex>

#include "gpu/state.h"

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();
// the game's full-screen passes over its own finished frame (a soften, a glow, a grade: the draws with the frame
// buffer at stage 0) drawn only up to this many a frame, in the order drawn; -1 every one, 0 none
inline std::atomic<int> g_frame_passes{-1};
// the vertical blank thread's count, and whether that thread runs
inline std::atomic<uint32_t> g_blank_count{0};
inline std::atomic<bool> g_blanking{false};
// the blank count now, to take before looking at what the title's blank callback counts
inline uint32_t BlankSeen() { return g_blank_count.load(); }
// sleeps until the blank count is no longer `seen` (BlankSeen), for a title that polls it in a loop: taken before
// the title's own count was found unmoved, a blank in between is not slept through
inline void WaitBlank(uint32_t seen) {
    if (g_blanking.load(std::memory_order_relaxed)) g_blank_count.wait(seen);
}
// a title's look at an indexed draw before it is made: its index count and indices, where the vertex its index 0
// names has its positions (v1, the base vertex added) and their stride; a title mending a model's data in guest
// memory does it here
inline void (*g_indexed_draw_hook)(uint32_t count, uint32_t indices, uint32_t positions, uint32_t stride) = nullptr;

}  // namespace d3d
