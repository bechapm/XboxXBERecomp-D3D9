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
// band, in all and by the side it reaches the listener from (kSides directions spread over the sphere). A side's `from`
// is its directions added up, each as long as its share of the middle band, and `travelled` the paths' lengths by the
// same shares. Lots are averaged (Toward); `random` goes from one to the next
constexpr size_t kSides = 24;
struct Side {
    float energy[3]{};
    Vec from{};
    float travelled = 0;
};
struct Bounced {
    float energy[3]{};
    std::array<Side, kSides> sides{};
    void Toward(const Bounced& one, float share);
};
// The surfaces it is heard from: the sides next to one another put together, the strongest kArrivals of them, which share
// what the weaker ones had. One direction for all of it was wrong: the mean of the surfaces on both sides of the listener
// is neither, and mostly the wall the sound is behind (a player's report, 31 Dec 2026)
constexpr size_t kArrivals = 4;
struct Arrival {
    Vec from{};       // a unit direction from the listener
    float energy[3]{};
    float travelled = 0;  // metres
};
size_t Arrivals(const Bounced& bounced, std::array<Arrival, kArrivals>& out);
Bounced Trace(const Level& level, const Vec& ear, const Vec& sound, float size, uint32_t& random);

}  // namespace audio::bounces
