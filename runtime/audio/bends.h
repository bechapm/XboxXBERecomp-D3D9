#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

// What a wall's edge and the walls round about leave of a sound that has a wall before it, found with rays of our own
// through the level's triangles: how it bends round the nearest edge, and how much of it reaches the listener off one
// surface both can see. Metres throughout. One thread at a time but for Clear and Hit
namespace audio::bends {

using Vec = std::array<float, 3>;

class Level {
public:
    struct Triangle {
        Vec a, ab, ac;
        float absorbs;  // of the middle band
    };
    void Build(std::vector<Triangle> triangles);
    void SetDoors(std::vector<Triangle> doors) { doors_ = std::move(doors); }
    bool Empty() const { return triangles_.empty(); }

    bool Clear(const Vec& from, const Vec& to) const;
    // the first surface within reach along a unit direction: how far, and which triangle; null for none
    const Triangle* Hit(const Vec& from, const Vec& along, float reach, float& distance) const;

private:
    struct Node {
        Vec low, high;
        uint32_t first, count;  // count 0: children at first and first + 1
    };
    void Split(uint32_t node, uint32_t depth);
    std::vector<Triangle> triangles_, doors_;
    std::vector<Node> nodes_;
};

struct Bend {
    bool found = false;
    Vec at{};          // the edge it bends round
    float length = 0;  // from the sound to the listener by it
    float keeps[3]{};  // of the low, middle and high band, next to the same way with no wall
};
Bend Round(const Level& level, const Vec& ear, const Vec& sound);

// the amplitude of the sound's first bounces at the listener, next to the sound with nothing between
float Bounced(const Level& level, const Vec& ear, const Vec& sound);

}  // namespace audio::bends
