// Sound bent round an edge and bounced off a wall (bends.h)
#include "audio/bends.h"

#include <algorithm>
#include <cmath>
#include <iterator>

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

// The listener and a sound may stand on a surface, so a ray starts and ends this far off them. A bend stands in the air:
// a ray runs this far past it, or a point on a wall as thin as a sheet would be seen from both its sides (a level's
// walls are such sheets, and the test sound came through them nearly whole, 27 Dec 2026)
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
    float least = start == kOnWall ? kSkin : start == kInAir ? -kSkin : 0, most = length + (end == kOnWall ? -kSkin : end == kInAir ? kSkin : 0);
    return most <= least || length < 1e-4f || !Hit(from, Unit(d), most, at, least);
}

// The way round one edge is looked for beside the straight line first: from where the line first meets a wall, from where
// it last leaves one and from half way between, out in eight directions until a point is seen from both ends, then back
// to the nearest such point. Where that finds none (a wall as thick as a room, a corridor's corner, a sound behind a
// machine) the points along rays sent all round from both ends are tried, one bend and then two, the shortest way first,
// and the way found is pulled tight round its corners. What the edges take is Maekawa's: 10 log(3 + 20 N) dB, N the detour
// in half waves, and kSoft of that is taken, as with Steam Audio's ways (its own loss at a bend was more than a doorway
// sounds like)
constexpr float kSoft = 0.6f;
constexpr float kBand[3] = {400, 2500, 10000};  // Hz
// and no more than this, dB: further round, the rooms on the way fill in what an edge in the open would take
constexpr float kMostLoss[3] = {5, 8, 12};
constexpr float kOut[] = {0.25f, 0.6f, 1.2f, 2.4f, 4.8f, 8.0f};
constexpr int kRays = 96;        // all round, from the listener and from the sound
constexpr float kReach = 40;     // metres, of those rays
constexpr float kAlong[] = {0.25f, 0.55f, 0.9f};  // where along each a bend is tried
constexpr int kTries = 160;      // pairs of points looked between, the shortest first
constexpr float kMost = 0.6f;    // of the bounces: a hidden sound stays quieter than one in sight in the hardest room

struct Fan {
    struct Ray {
        Vec along;
        float reach;
        const Level::Triangle* met;
    } rays[kRays];
};

void Send(const Level& level, const Vec& from, Fan& fan) {
    for (int i = 0; i < kRays; i++) {
        float y = 1 - 2 * (float(i) + 0.5f) / kRays, flat = std::sqrt(1 - y * y), turn = float(i) * 2.39996323f;
        Fan::Ray& ray = fan.rays[i];
        ray.along = {flat * std::cos(turn), y, flat * std::sin(turn)};
        ray.met = level.Hit(from, ray.along, kReach, ray.reach);
    }
}

// the point drawn in towards the straight line between its neighbours, as far as both still see it
Vec Pull(const Level& level, const Vec& before, const Vec& at, const Vec& after, End first, End last) {
    Vec line = Sub(after, before);
    float whole = Dot(line, line);
    Vec foot = Add(before, line, whole > 1e-6f ? std::clamp(Dot(Sub(at, before), line) / whole, 0.0f, 1.0f) : 0.0f);
    float seen = 0, hidden = 1;
    for (int halve = 0; halve < 6; halve++) {
        float half = 0.5f * (seen + hidden);
        Vec p = Add(at, Sub(foot, at), half);
        (level.Clear(before, p, first, kInAir) && level.Clear(p, after, kInAir, last) ? seen : hidden) = half;
    }
    return Add(at, Sub(foot, at), seen);
}

bool Beside(const Level& level, const Vec& ear, const Vec& sound, float straight, Bend& best) {
    float near_end, far_end;
    Vec along = Unit(Sub(sound, ear));
    if (!level.Hit(ear, along, straight, near_end)) return false;
    if (!level.Hit(sound, {-along[0], -along[1], -along[2]}, straight, far_end)) return false;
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
                return level.Clear(ear, at, kOnWall, kInAir) && level.Clear(at, sound, kInAir, kOnWall);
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
    return best.found;
}

bool Through(const Level& level, const Vec& ear, const Vec& sound, const Fan& from_ear, const Fan& from_sound, Bend& best) {
    constexpr int kPoints = kRays * int(std::size(kAlong));
    struct Try {
        float length;
        int a, b;  // points of the listener's and the sound's; -1 for none
    };
    static thread_local std::vector<Try> tries;
    static thread_local std::vector<Vec> ears, sounds;
    static thread_local std::vector<float> to_ear, to_sound;
    ears.resize(kPoints), sounds.resize(kPoints), to_ear.resize(kPoints), to_sound.resize(kPoints);
    tries.clear();
    for (int i = 0, n = 0; i < kRays; i++)
        for (float part : kAlong) {
            const Fan::Ray &a = from_ear.rays[i], &b = from_sound.rays[i];
            to_ear[size_t(n)] = a.reach * part, to_sound[size_t(n)] = b.reach * part;
            ears[size_t(n)] = Add(ear, a.along, a.reach * part), sounds[size_t(n)] = Add(sound, b.along, b.reach * part);
            tries.push_back({to_ear[size_t(n)] + Length(Sub(sound, ears[size_t(n)])), n, -1});
            tries.push_back({to_sound[size_t(n)] + Length(Sub(ear, sounds[size_t(n)])), -1, n});
            n++;
        }
    auto shorter = [](const Try& x, const Try& y) { return x.length < y.length; };
    // the ends of a try, seen from one another
    auto clear = [&](const Try& t) {
        return level.Clear(t.a < 0 ? ear : ears[size_t(t.a)], t.b < 0 ? sound : sounds[size_t(t.b)], t.a < 0 ? kOnWall : kInAir,
                           t.b < 0 ? kOnWall : kInAir);
    };
    std::sort(tries.begin(), tries.end(), shorter);
    Try one{1e30f, -1, -1}, two{1e30f, -1, -1};
    for (const Try& t : tries)
        if (clear(t)) {
            one = t;
            break;
        }
    // two bends only where they would be clearly shorter than the one
    tries.clear();
    float under = std::min(one.length * 0.8f, 4 * kReach);
    for (int a = 0; a < kPoints; a++)
        for (int b = 0; b < kPoints; b++) {
            Vec d = Sub(ears[size_t(a)], sounds[size_t(b)]);
            float ends = to_ear[size_t(a)] + to_sound[size_t(b)];
            if (ends < under && Dot(d, d) < (under - ends) * (under - ends)) tries.push_back({ends + Length(d), a, b});
        }
    // a spread of them, not the shortest kTries: those lie side by side and all meet the same wall
    size_t keep = std::min<size_t>(tries.size(), kTries * 24);
    if (keep) {
        std::partial_sort(tries.begin(), tries.begin() + ptrdiff_t(keep), tries.end(), shorter);
        size_t every = std::max<size_t>(1, keep / kTries);
        for (size_t i = 0; i < keep; i += every)
            if (clear(tries[i])) {
                two = tries[i];
                break;
            }
    }
    if (one.length > 1e29f && two.length > 1e29f) return false;
    if (two.length < one.length) {
        Vec p = ears[size_t(two.a)], q = sounds[size_t(two.b)];
        for (int pass = 0; pass < 3; pass++) {
            p = Pull(level, ear, p, q, kOnWall, kInAir);
            q = Pull(level, p, q, sound, kInAir, kOnWall);
        }
        best.at = p;
        best.length = Length(Sub(p, ear)) + Length(Sub(q, p)) + Length(Sub(sound, q));
    } else {
        Vec p = Pull(level, ear, one.a < 0 ? sounds[size_t(one.b)] : ears[size_t(one.a)], sound, kOnWall, kOnWall);
        best.at = p;
        best.length = Length(Sub(p, ear)) + Length(Sub(sound, p));
    }
    return best.found = true;
}

// What the listener's rays meet and the sound sees gives back what it does not absorb, evenly over its half sphere: the
// sum of 4/n (1 - absorbed) cos / r^2 of them, next to the straight sound's 1 / d^2
void Bounced(const Level& level, const Vec& ear, const Vec& sound, float straight, const Fan& fan, Bounce& out) {
    float sum[3] = {};
    for (const Fan::Ray& ray : fan.rays) {
        if (!ray.met) continue;
        Vec at = Add(ear, ray.along, ray.reach - kSkin), to = Sub(sound, at);
        float r = std::max(Length(to), 0.5f);
        Vec face = Unit(Cross(ray.met->ab, ray.met->ac));
        // the side of it the listener sees is the side that has to face the sound
        float facing = Dot(face, Unit(to)) * (Dot(face, ray.along) > 0 ? -1.0f : 1.0f);
        if (facing <= 0 || !level.Clear(at, sound, kAtPoint, kOnWall)) continue;
        float part = 4.0f / kRays * facing / (r * r);
        for (int b = 0; b < 3; b++) sum[b] += part * (1 - ray.met->absorbs[b]);
        out.from = Add(out.from, ray.along, part);
    }
    out.from = Unit(out.from);
    for (int b = 0; b < 3; b++) out.keeps[b] = std::min(std::sqrt(sum[b]) * straight, kMost);
}

Heard Look(const Level& level, const Vec& ear, const Vec& sound) {
    Heard out;
    float straight = Length(Sub(sound, ear));
    if (straight < 0.1f || level.Empty()) return out;
    static thread_local Fan from_ear, from_sound;
    Send(level, ear, from_ear);
    Bounced(level, ear, sound, straight, from_ear, out.bounce);
    if (!Beside(level, ear, sound, straight, out.bend)) {
        Send(level, sound, from_sound);
        Through(level, ear, sound, from_ear, from_sound, out.bend);
    }
    for (int b = 0; out.bend.found && b < 3; b++) {
        float half_waves = 2 * std::max(out.bend.length - straight, 0.0f) * kBand[b] / 343;
        out.bend.keeps[b] = std::pow(10.0f, -std::min(kSoft * 10 * std::log10(3 + 20 * half_waves), kMostLoss[b]) / 20);
    }
    return out;
}

}  // namespace audio::bends
