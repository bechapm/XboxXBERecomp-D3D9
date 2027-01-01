// How well runtime/audio/bounces.cpp carries a sound round a real level's walls, with no game running: a level written
// by XBE_ACOUSTICS_DUMP=<folder> is flooded with steps of kStep from a sound's place, which gives every place a player
// could stand its true way there, and each place the sound is hidden from is then looked at as the game would.
//
//   waytest <file.tris> <x> <y> <z> [more places, metres as the log's level places times its scale]
//
// Build: any C++20 compiler, main.cpp and runtime/audio/bounces.cpp, with runtime on the include path, optimised.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <queue>
#include <random>
#include <unordered_map>

#include "audio/bounces.h"

using namespace audio::bounces;

namespace {
constexpr float kStep = 0.8f, kFar = 24;  // metres
constexpr int kSide = 61;                 // cells
float Apart(const Vec& a, const Vec& b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); }

// from one cell to the next, and a little past both: a cell on a wall as thin as a sheet joins neither of its sides
bool Open(const Level& level, Vec a, Vec b) {
    for (size_t k = 0; k < 3; k++) {
        float past = 0.02f * (b[k] - a[k]);
        a[k] -= past, b[k] += past;
    }
    return level.Clear(a, b, kAtPoint, kAtPoint);
}

struct Tally {
    int n = 0, none = 0, way = 0;
    double level = 0;
    std::vector<float> levels;
};

struct Flood {
    std::vector<float> length = std::vector<float>(kSide * kSide * kSide, -1.0f);
    Vec middle;
    Vec At(int x, int y, int z) const {
        return {middle[0] + float(x - kSide / 2) * kStep, middle[1] + float(y - kSide / 2) * kStep, middle[2] + float(z - kSide / 2) * kStep};
    }
};

Flood Fill(const Level& level, const Vec& from) {
    Flood f;
    f.middle = from;
    using Item = std::pair<float, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
    std::vector<float> best(f.length.size(), 1e30f);
    int start = (kSide / 2 * kSide + kSide / 2) * kSide + kSide / 2;
    best[size_t(start)] = 0;
    open.push({0, start});
    while (!open.empty()) {
        auto [length, cell] = open.top();
        open.pop();
        if (f.length[size_t(cell)] >= 0) continue;
        f.length[size_t(cell)] = length;
        int x = cell % kSide, y = cell / kSide % kSide, z = cell / kSide / kSide;
        Vec here = f.At(x, y, z);
        for (int dz = -1; dz <= 1; dz++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy, nz = z + dz;
                    if ((!dx && !dy && !dz) || nx < 0 || ny < 0 || nz < 0 || nx >= kSide || ny >= kSide || nz >= kSide) continue;
                    int next = (nz * kSide + ny) * kSide + nx;
                    if (f.length[size_t(next)] >= 0) continue;
                    float to = length + kStep * std::sqrt(float(dx * dx + dy * dy + dz * dz));
                    Vec there = f.At(nx, ny, nz);
                    if (to >= best[size_t(next)] || Apart(there, from) > kFar || !Open(level, here, there)) continue;
                    best[size_t(next)] = to;
                    open.push({to, next});
                }
    }
    return f;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) return std::puts("waytest <file.tris> <x> <y> <z> ..."), 1;
    std::vector<Level::Triangle> triangles;
    if (FILE* in = std::fopen(argv[1], "rb")) {
        Level::Triangle t;
        while (std::fread(&t, sizeof t, 1, in) == 1) triangles.push_back(t);
        std::fclose(in);
    }
    Level level;
    std::printf("%zu triangles\n", triangles.size());
    level.Build(std::move(triangles));
    std::mt19937 random(1);
    std::vector<Vec> sounds;
    for (int i = 2; i + 2 < argc; i += 3) sounds.push_back({float(std::atof(argv[i])), float(std::atof(argv[i + 1])), float(std::atof(argv[i + 2]))});
    // by how much longer the true way is than the straight line
    constexpr float kLonger[] = {1.15f, 1.5f, 2.5f, 1e9f};
    const char* kNames[] = {"way under 1.15x straight", "1.15 to 1.5x", "1.5 to 2.5x", "over 2.5x", "no way (cut off)"};
    Tally all[5];
    double looked = 0, longest = 0;
    int looks = 0, in_sight = 0, offs = 0;
    double off = 0;
    // where it is heard from: as one direction, the mean of all, and by its strongest arrival, how often that is within 30
    // degrees of the sound itself, through what hides it; and the share of its energy that is
    int aimed = 0, mean_at = 0, first_at = 0, several = 0;
    double through = 0;
    uint32_t seed = 1;
    constexpr int kLots = 12;  // paths averaged as the game does when nothing moves
    size_t given = sounds.size();
    for (size_t s = 0; s < sounds.size(); s++) {
        Vec sound = sounds[s];
        Flood flood = Fill(level, sound);
        std::vector<std::pair<Vec, float>> stand;
        for (int z = 0; z < kSide; z++)
            for (int y = 0; y < kSide; y++)
                for (int x = 0; x < kSide; x++) {
                    Vec at = flood.At(x, y, z);
                    float down, up;
                    if (Apart(at, sound) > kFar || Apart(at, sound) < 1.5f) continue;
                    // a floor a player's height below, and room over the head
                    if (!level.Hit(at, {0, -1, 0}, 2.0f, down) || down < 1.2f || level.Hit(at, {0, 1, 0}, 0.2f, up)) continue;
                    stand.push_back({at, flood.length[size_t((z * kSide + y) * kSide + x)]});
                }
        std::shuffle(stand.begin(), stand.end(), random);
        // mostly places with a way there, and some cut off
        std::stable_partition(stand.begin(), stand.end(), [](const auto& p) { return p.second >= 0; });
        size_t ways = size_t(std::count_if(stand.begin(), stand.end(), [](const auto& p) { return p.second >= 0; }));
        if (stand.size() > ways + 100) stand.resize(ways + 100);
        if (ways > 300) stand.erase(stand.begin() + 300, stand.begin() + ptrdiff_t(ways));
        // from each place given, three more reached from it
        if (s < given)
            for (int more = 0; const auto& [at, length] : stand)
                if (length > 0 && more++ < 3) sounds.push_back(at);
        int none = 0, near_ones = 0;
        for (const auto& [ear, length] : stand) {
            if (level.Clear(ear, sound)) {
                in_sight++;
                continue;
            }
            auto began = std::chrono::steady_clock::now();
            Bounced sum;
            float one = 0;
            for (int lot = 0; lot < kLots; lot++) {
                Bounced b = Trace(level, ear, sound, 0.6f, seed);
                sum.Toward(b, 1.0f / float(lot + 1));
                if (lot < 4) one += b.energy[1] / 4;
            }
            double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count() / kLots;
            looked += ms, longest = std::max(longest, ms), looks++;
            float straight = Apart(ear, sound), keeps = std::sqrt(sum.energy[1]);
            std::array<Arrival, kArrivals> arrivals;
            if (size_t n = Arrivals(sum, arrivals); n && keeps > 0.03f) {
                Vec to, mean{};
                for (size_t k = 0; k < 3; k++) to[k] = (sound[k] - ear[k]) / Apart(ear, sound);
                for (const Side& s : sum.sides)
                    for (size_t k = 0; k < 3; k++) mean[k] += s.from[k];
                auto toward = [&](const Vec& d) {
                    return (d[0] * to[0] + d[1] * to[1] + d[2] * to[2]) / std::max(Apart(d, {}), 1e-9f) > 0.8660254f;
                };
                aimed++, mean_at += toward(mean), first_at += toward(arrivals[0].from), several += n > 1;
                for (size_t k = 0; k < n; k++)
                    if (toward(arrivals[k].from)) through += arrivals[k].energy[1] / sum.energy[1];
            }
            if (keeps > 0.1f) off += std::fabs(10 * std::log10(std::max(one, 1e-6f) / sum.energy[1])), offs++;
            int k = 4;
            if (length >= 0)
                for (k = 0; length > kLonger[k] * straight; k++) {}
            Tally& t = all[k];
            t.n++;
            t.way += keeps > 0.1f;
            if (keeps < 0.01f) t.none++;
            t.levels.push_back(20 * std::log10(std::max(keeps, 0.001f)));
            if (k < 2) near_ones++, none += keeps < 0.01f;
        }
        std::printf("sound %.2f %.2f %.2f: %zu places, short ways %d, %d of them heard by nothing\n", sound[0], sound[1], sound[2],
                    stand.size(), near_ones, none);
    }
    std::printf("in sight %d, hidden %d, a lot of paths %.2f ms, %.2f at most; four next to twelve, %.1f dB off where it is over -20 dB\n", in_sight, looks,
                looks ? looked / looks : 0, longest, offs ? off / offs : 0);
    if (aimed)
        std::printf("%d heard; within 30 degrees of the sound through what hides it: their one mean direction %d%%, their strongest "
                    "arrival %d%%, %.0f%% of the energy; more than one arrival %d%%\n", aimed, 100 * mean_at / aimed,
                    100 * first_at / aimed, 100 * through / aimed, 100 * several / aimed);
    for (int k = 0; k < 5; k++) {
        Tally& t = all[k];
        if (!t.n) continue;
        std::sort(t.levels.begin(), t.levels.end());
        auto at = [&](double q) { return t.levels[size_t(q * double(t.levels.size() - 1))]; };
        std::printf("%-26s %6d places, over -20 dB %3d%%, nothing at %3d%%; middle band dB: worst tenth %.1f, middle %.1f, best tenth %.1f\n",
                    kNames[k], t.n, 100 * t.way / t.n, 100 * t.none / t.n, at(0.1), at(0.5), at(0.9));
    }
}
