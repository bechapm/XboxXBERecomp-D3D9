// Sound bent round an edge and bounced off a wall (bends.h)
#include "audio/bends.h"

#include <algorithm>
#include <cmath>

namespace audio::bends {
namespace {

Vec Add(const Vec& a, const Vec& b, float k = 1) { return {a[0] + b[0] * k, a[1] + b[1] * k, a[2] + b[2] * k}; }
Vec Sub(const Vec& a, const Vec& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
float Dot(const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec Cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float Length(const Vec& a) { return std::sqrt(Dot(a, a)); }
Vec Unit(const Vec& a) {
    float l = Length(a);
    return l > 1e-6f ? Vec{a[0] / l, a[1] / l, a[2] / l} : Vec{0, 1, 0};
}

constexpr float kSkin = 0.01f;  // a ray starts and ends this far off what it runs between

// how far along the ray the triangle is, under `most`; negative: missed
float Meet(const Level::Triangle& t, const Vec& from, const Vec& along, float most) {
    Vec p = Cross(along, t.ac);
    float det = Dot(t.ab, p);
    if (std::fabs(det) < 1e-9f) return -1;
    Vec s = Sub(from, t.a);
    float u = Dot(s, p) / det;
    if (u < 0 || u > 1) return -1;
    Vec q = Cross(s, t.ab);
    float v = Dot(along, q) / det;
    if (v < 0 || u + v > 1) return -1;
    float d = Dot(t.ac, q) / det;
    return d > kSkin && d < most ? d : -1;
}

}  // namespace

void Level::Build(std::vector<Triangle> triangles) {
    triangles_ = std::move(triangles);
    nodes_.clear();
    if (triangles_.empty()) return;
    nodes_.reserve(triangles_.size());
    nodes_.push_back({{}, {}, 0, uint32_t(triangles_.size())});
    Split(0, 0);
}

void Level::Split(uint32_t node, uint32_t depth) {
    uint32_t first = nodes_[node].first, count = nodes_[node].count;
    Vec low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    for (uint32_t i = first; i < first + count; i++) {
        const Triangle& t = triangles_[i];
        for (int k = 0; k < 3; k++) {
            float b = t.a[k] + t.ab[k], c = t.a[k] + t.ac[k];
            low[k] = std::min({low[k], t.a[k], b, c});
            high[k] = std::max({high[k], t.a[k], b, c});
        }
    }
    nodes_[node].low = low;
    nodes_[node].high = high;
    if (count <= 4 || depth >= 40) return;
    Vec size = Sub(high, low);
    int axis = size[0] > size[1] ? (size[0] > size[2] ? 0 : 2) : (size[1] > size[2] ? 1 : 2);
    uint32_t half = count / 2;
    auto middle = [axis](const Triangle& t) { return 3 * t.a[axis] + t.ab[axis] + t.ac[axis]; };
    std::nth_element(triangles_.begin() + first, triangles_.begin() + first + half, triangles_.begin() + first + count,
                     [&](const Triangle& a, const Triangle& b) { return middle(a) < middle(b); });
    uint32_t left = uint32_t(nodes_.size());
    nodes_.push_back({{}, {}, first, half});
    nodes_.push_back({{}, {}, first + half, count - half});
    nodes_[node].first = left;
    nodes_[node].count = 0;
    Split(left, depth + 1);
    Split(left + 1, depth + 1);
}

const Level::Triangle* Level::Hit(const Vec& from, const Vec& along, float reach, float& distance) const {
    const Triangle* met = nullptr;
    float most = reach;
    for (const Triangle& t : doors_)
        if (float d = Meet(t, from, along, most); d > 0) most = d, met = &t;
    if (!nodes_.empty()) {
        Vec over;
        for (int k = 0; k < 3; k++) over[k] = 1 / (std::fabs(along[k]) > 1e-12f ? along[k] : 1e-12f);
        uint32_t stack[64];
        int n = 0;
        stack[n++] = 0;
        while (n) {
            const Node& node = nodes_[stack[--n]];
            float in = 0, out = most;
            for (int k = 0; k < 3; k++) {
                float a = (node.low[k] - from[k]) * over[k], b = (node.high[k] - from[k]) * over[k];
                in = std::max(in, std::min(a, b) - 1e-3f);
                out = std::min(out, std::max(a, b) + 1e-3f);
            }
            if (in > out) continue;
            if (!node.count) {
                stack[n++] = node.first;
                stack[n++] = node.first + 1;
                continue;
            }
            for (uint32_t i = node.first; i < node.first + node.count; i++)
                if (float d = Meet(triangles_[i], from, along, most); d > 0) most = d, met = &triangles_[i];
        }
    }
    distance = most;
    return met;
}

bool Level::Clear(const Vec& from, const Vec& to) const {
    Vec d = Sub(to, from);
    float length = Length(d), at;
    return length <= 2 * kSkin || !Hit(from, Unit(d), length - kSkin, at);
}

// The edge is looked for beside the straight line: from where the line first meets a wall, from where it last leaves
// one and from half way between, out in eight directions until a point is seen from both ends, then back to the nearest
// such point. What an edge takes is Maekawa's: 10 log(3 + 20 N) dB, N the detour in half waves, and kSoft of that is
// taken, as with the ways round (Steam Audio's own loss at a bend was more than a doorway sounds like)
constexpr float kSoft = 0.6f;
constexpr float kBand[3] = {400, 2500, 10000};  // Hz
constexpr float kOut[] = {0.25f, 0.6f, 1.2f, 2.4f, 4.8f, 8.0f};

Bend Round(const Level& level, const Vec& ear, const Vec& sound) {
    Bend best;
    Vec d = Sub(sound, ear);
    float straight = Length(d), near_end, far_end;
    if (straight < 0.1f) return best;
    Vec along = Unit(d);
    if (!level.Hit(ear, along, straight, near_end)) return best;
    if (!level.Hit(sound, {-along[0], -along[1], -along[2]}, straight, far_end)) return best;
    far_end = std::max(straight - far_end, near_end);
    Vec side = Unit(std::fabs(along[1]) > 0.95f ? Cross(along, {1, 0, 0}) : Cross(along, {0, 1, 0})), up = Cross(side, along);
    float planes[3] = {near_end, far_end, 0.5f * (near_end + far_end)};
    int n = far_end - near_end < 0.1f ? 1 : 3;
    for (int p = 0; p < n; p++) {
        Vec foot = Add(ear, along, planes[p]);
        for (int k = 0; k < 8; k++) {
            float angle = float(k) * 0.78539816f;
            Vec way = Add(Vec{side[0] * std::cos(angle), side[1] * std::cos(angle), side[2] * std::cos(angle)}, up, std::sin(angle));
            auto length = [&](float out) {
                return std::hypot(planes[p], out) + std::hypot(straight - planes[p], out);
            };
            auto seen = [&](float out) {
                Vec at = Add(foot, way, out);
                return level.Clear(ear, at) && level.Clear(sound, at);
            };
            float blocked = 0;
            for (float out : kOut) {
                if (best.found && length(blocked) >= best.length) break;
                if (!seen(out)) {
                    blocked = out;
                    continue;
                }
                float open = out;
                for (int halve = 0; halve < 5; halve++) {
                    float half = 0.5f * (blocked + open);
                    (seen(half) ? open : blocked) = half;
                }
                if (!best.found || length(open) < best.length) {
                    best.found = true;
                    best.length = length(open);
                    best.at = Add(foot, way, open);
                }
                break;
            }
        }
    }
    for (int b = 0; best.found && b < 3; b++) {
        float half_waves = 2 * (best.length - straight) * kBand[b] / 343;
        best.keeps[b] = std::pow(10.0f, -kSoft * 10 * std::log10(3 + 20 * half_waves) / 20);
    }
    return best;
}

// Rays from the listener all round, and from what each meets one to the sound: a surface both see gives back what it
// does not absorb, evenly over its half sphere. The sum of 4/n (1 - absorbed) cos / r^2 of them, next to the straight
// sound's 1 / d^2
float Bounced(const Level& level, const Vec& ear, const Vec& sound) {
    constexpr int kRays = 64;
    float straight = Length(Sub(sound, ear)), sum = 0;
    for (int i = 0; i < kRays; i++) {
        float y = 1 - 2 * (float(i) + 0.5f) / kRays, flat = std::sqrt(1 - y * y), turn = float(i) * 2.39996323f;
        Vec along{flat * std::cos(turn), y, flat * std::sin(turn)};
        float far_off;
        const Level::Triangle* t = level.Hit(ear, along, 60, far_off);
        if (!t) continue;
        Vec at = Add(ear, along, far_off - 2 * kSkin), to = Sub(sound, at);
        float r = std::max(Length(to), 0.5f);
        Vec face = Unit(Cross(t->ab, t->ac)), toward = Unit(to);
        // the side of it the listener sees is the side that has to face the sound
        float facing = Dot(face, toward) * (Dot(face, along) > 0 ? -1.0f : 1.0f);
        if (facing <= 0 || !level.Clear(at, sound)) continue;
        sum += 4.0f / kRays * (1 - t->absorbs) * facing / (r * r);
    }
    return std::sqrt(std::min(sum * straight * straight, 1.0f));
}

}  // namespace audio::bends
