#pragma once
#include <array>
#include <cstdint>
#include <vector>

// What a sound behind a wall sends the listener off the level's surfaces, traced along paths of our own through its
// triangles, bounce after bounce. Metres throughout, and one thread
namespace audio::bounces {

using Vec = std::array<float, 3>;

// what a ray's end is: what may stand on a surface, or exactly that point
enum End { kOnWall, kAtPoint };

class Level {
public:
    struct Triangle {
        Vec a, ab, ac;
        float absorbs[3];  // of the low, middle and high band
    };
    void Build(std::vector<Triangle> triangles);
    void SetDoors(std::vector<Triangle> doors) { doors_ = std::move(doors); }
    bool Empty() const { return triangles_.empty(); }

    bool Clear(const Vec& from, const Vec& to, End start = kOnWall, End end = kOnWall) const;
    // the first surface within reach along a unit direction: how far, and which triangle; null for none
    const Triangle* Hit(const Vec& from, const Vec& along, float reach, float& distance, float least = 0.01f) const;

private:
    struct Node {
        Vec low, high;
        uint32_t first, count;  // count 0: children at first and first + 1
    };
    void Split(uint32_t node, uint32_t depth);
    std::vector<Triangle> triangles_, doors_;
    std::vector<Node> nodes_;
};

// what one lot of paths found of the sound: its energy off the surfaces next to its energy straight and unblocked, by
// band, and the directions it comes from, each as long as its share. Lots are averaged; `random` goes from one to the next
struct Bounced {
    float energy[3]{};
    Vec from{};
};
Bounced Trace(const Level& level, const Vec& ear, const Vec& sound, float size, uint32_t& random);

}  // namespace audio::bounces
