// Sound bounced off a level's walls (bounces.h)
#include "audio/bounces.h"

#include <algorithm>
#include <cmath>

namespace audio::bounces {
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

// The listener and a sound may stand on a surface, so a ray starts and ends this far off them, and a bounce this far off
// its own surface
constexpr float kSkin = 0.02f;

// how far along the ray the triangle is, past `least` and under `most`; negative: missed
float Meet(const Level::Triangle& t, const Vec& from, const Vec& along, float least, float most) {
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
    return d > least && d < most ? d : -1;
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

const Level::Triangle* Level::Hit(const Vec& from, const Vec& along, float reach, float& distance, float least) const {
    const Triangle* met = nullptr;
    float most = reach;
    for (const Triangle& t : doors_)
        if (float d = Meet(t, from, along, least, most); d > 0) most = d, met = &t;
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
                if (float d = Meet(triangles_[i], from, along, least, most); d > 0) most = d, met = &triangles_[i];
        }
    }
    distance = most;
    return met;
}

bool Level::Clear(const Vec& from, const Vec& to, End start, End end) const {
    Vec d = Sub(to, from);
    float length = Length(d), at;
    float least = start == kOnWall ? kSkin : 0, most = length - (end == kOnWall ? kSkin : 0);
    return most <= least || length < 1e-4f || !Hit(from, Unit(d), most, at, least);
}

// Paths are sent from both ends and joined. The sound's go out all round and on from surface to surface, each losing what
// it absorbs and leaving it any way over its half sphere, more often straight out than along it; every place they meet
// is a small sound of its own from then on. The listener's rays give the surfaces that can be heard, and each is joined to
// the sound itself and to some of those places, where nothing lies between. All of it is energy next to the straight
// sound's, 1 / d^2. Paths longer than the straight line by kLate are left to the room's echo
constexpr int kRays = 64;         // a lot, from each end
constexpr int kBounces = 8;       // of the sound's
constexpr int kJoined = 12;        // places each of the listener's surfaces is joined to
constexpr float kReach = 60;      // metres, of a ray
constexpr float kLate = 34;       // metres, 100 ms
constexpr float kClosest = 1.0f;  // two places nearer than this are heard as if this far apart

struct Place {
    Vec at, face;
    float kept[3];    // of what the path set out with
    float travelled;  // to here
    int bounce;       // 0 for the first
};

// directions as even over the sphere as so few can be, and the nearest to one
const std::array<Vec, kSides>& Sides() {
    static const std::array<Vec, kSides> sides = [] {
        std::array<Vec, kSides> s;
        for (size_t i = 0; i < kSides; i++) {
            float y = 1 - 2 * (float(i) + 0.5f) / kSides, flat = std::sqrt(1 - y * y), turn = float(i) * 2.39996323f;
            s[i] = {flat * std::cos(turn), y, flat * std::sin(turn)};
        }
        return s;
    }();
    return sides;
}
size_t SideOf(const Vec& along) {
    size_t best = 0;
    float most = -2;
    for (size_t i = 0; i < kSides; i++)
        if (float d = Dot(along, Sides()[i]); d > most) most = d, best = i;
    return best;
}

void Bounced::Toward(const Bounced& one, float share) {
    for (size_t b = 0; b < 3; b++) energy[b] += (one.energy[b] - energy[b]) * share;
    for (size_t i = 0; i < kSides; i++) {
        Side& to = sides[i];
        const Side& s = one.sides[i];
        for (size_t b = 0; b < 3; b++) {
            to.energy[b] += (s.energy[b] - to.energy[b]) * share;
            to.from[b] += (s.from[b] - to.from[b]) * share;
        }
        to.travelled += (s.travelled - to.travelled) * share;
    }
}

constexpr float kTogether = 0.70710678f;  // 45 degrees: sides this near the strongest are heard as one with it
constexpr float kLeast = 0.06f;           // of all the energy: an arrival with less is left to the others
size_t Arrivals(const Bounced& bounced, std::array<Arrival, kArrivals>& out) {
    bool used[kSides] = {};
    size_t n = 0;
    float whole = 0, got[3] = {};
    for (const Side& s : bounced.sides) whole += s.energy[1];
    while (n < kArrivals) {
        size_t best = kSides;
        for (size_t i = 0; i < kSides; i++)
            if (!used[i] && bounced.sides[i].energy[1] > 0 && (best == kSides || bounced.sides[i].energy[1] > bounced.sides[best].energy[1]))
                best = i;
        if (best == kSides) break;
        Vec middle = Unit(bounced.sides[best].from), from{};
        Arrival a;
        for (size_t i = 0; i < kSides; i++) {
            const Side& s = bounced.sides[i];
            if (used[i] || s.energy[1] <= 0 || (i != best && Dot(Unit(s.from), middle) < kTogether)) continue;
            used[i] = true;
            for (size_t b = 0; b < 3; b++) a.energy[b] += s.energy[b];
            from = Add(from, s.from);
            a.travelled += s.travelled;
        }
        if (n && a.energy[1] < kLeast * whole) break;
        a.travelled /= a.energy[1];
        a.from = Unit(from);
        for (size_t b = 0; b < 3; b++) got[b] += a.energy[b];
        out[n++] = a;
    }
    for (size_t k = 0; k < n; k++)
        for (size_t b = 0; b < 3; b++)
            if (got[b] > 0) out[k].energy[b] *= bounced.energy[b] / got[b];
    return n;
}

Bounced Trace(const Level& level, const Vec& ear, const Vec& sound, float size, uint32_t& random) {
    Bounced out;
    if (level.Empty()) return out;
    auto next = [&] {  // xorshift, 0 to 1
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return float(random >> 8) * (1.0f / 16777216.0f);
    };
    auto round = [&](int i, float turned, float raised) {
        float y = 1 - 2 * (float(i) + raised) / kRays, flat = std::sqrt(std::max(1 - y * y, 0.0f));
        float turn = float(i) * 2.39996323f + turned * 6.2831853f;
        return Vec{flat * std::cos(turn), y, flat * std::sin(turn)};
    };
    auto meet = [&](const Vec& from, const Vec& along, float least, Place& p) {
        float reach;
        const Level::Triangle* met = level.Hit(from, along, kReach, reach, least);
        if (!met) return false;
        p.face = Unit(Cross(met->ab, met->ac));
        if (Dot(p.face, along) > 0) p.face = {-p.face[0], -p.face[1], -p.face[2]};
        p.at = Add(Add(from, along, reach), p.face, kSkin);
        p.travelled += reach;
        for (int b = 0; b < 3; b++) p.kept[b] *= 1 - met->absorbs[b];
        return true;
    };
    float straight = std::max(Length(Sub(sound, ear)), 0.5f), most = straight + kLate;
    // the sound's paths
    static thread_local std::vector<Place> places;
    places.clear();
    float turned = next(), raised = next();
    for (int i = 0; i < kRays; i++) {
        // the sound is a ball, as it is to the walls
        Vec from = Add(sound, {next() * 2 - 1, next() * 2 - 1, next() * 2 - 1}, size * 0.577f);
        if (!level.Clear(sound, from, kAtPoint, kAtPoint)) from = sound;
        Vec along = round(i, turned, raised);
        Place p{{}, {}, {1, 1, 1}, 0, 0};
        for (; p.bounce < kBounces && meet(from, along, 0.0f, p) && p.travelled < most; p.bounce++) {
            places.push_back(p);
            Vec side = Unit(std::fabs(p.face[1]) > 0.9f ? Cross(p.face, {1, 0, 0}) : Cross(p.face, {0, 1, 0})), up = Cross(side, p.face);
            float a = next() * 6.2831853f, u = next(), w = std::sqrt(u);
            along = Add(Add(Add({}, side, w * std::cos(a)), up, w * std::sin(a)), p.face, std::sqrt(1 - u));
            from = p.at;
        }
    }
    auto hear = [&](const Vec& along, float part, const float* one, const float* two, float travelled) {
        Side& side = out.sides[SideOf(along)];
        float brings[3];
        for (int b = 0; b < 3; b++) {
            brings[b] = part * one[b] * (two ? two[b] : 1.0f);
            out.energy[b] += brings[b];
            side.energy[b] += brings[b];
        }
        side.from = Add(side.from, along, brings[1]);
        side.travelled += travelled * brings[1];
    };
    // one bounce, found from either end: half of each
    for (const Place& p : places) {
        if (p.bounce) continue;
        Vec to = Sub(ear, p.at);
        float r = Length(to), facing = Dot(p.face, Unit(to));
        if (facing <= 0 || p.travelled + r > most || !level.Clear(p.at, ear, kAtPoint, kOnWall)) continue;
        r = std::max(r, kClosest);
        Vec back = Unit(to);
        hear({-back[0], -back[1], -back[2]}, 0.5f * 4 / kRays * facing * straight * straight / (r * r), p.kept, nullptr, p.travelled + r);
    }
    turned = next(), raised = next();
    for (int i = 0; i < kRays; i++) {
        Vec along = round(i, turned, raised);
        Place p{{}, {}, {1, 1, 1}, 0, 0};
        if (!meet(ear, along, 0.01f, p) || p.travelled > most) continue;
        Vec to = Sub(sound, p.at);
        float r = Length(to), facing = Dot(p.face, Unit(to));
        if (facing > 0 && p.travelled + r < most && level.Clear(p.at, sound, kAtPoint, kOnWall)) {
            r = std::max(r, kClosest);
            hear(along, 0.5f * 4 / kRays * facing * straight * straight / (r * r), p.kept, nullptr, p.travelled + r);
        }
        if (places.empty()) continue;
        for (int join = 0; join < kJoined; join++) {
            const Place& q = places[std::min(size_t(next() * float(places.size())), places.size() - 1)];
            to = Sub(q.at, p.at);
            r = Length(to);
            Vec unit = Unit(to);
            facing = Dot(p.face, unit);
            float leaving = -Dot(q.face, unit);
            if (facing <= 0 || leaving <= 0 || p.travelled + r + q.travelled > most || !level.Clear(p.at, q.at, kAtPoint, kAtPoint)) continue;
            r = std::max(r, kClosest);
            hear(along, 16.0f / kRays / kRays * float(places.size()) / kJoined * facing * leaving * straight * straight / (r * r), p.kept, q.kept,
                 p.travelled + r + q.travelled);
        }
    }
    return out;
}

}  // namespace audio::bounces
