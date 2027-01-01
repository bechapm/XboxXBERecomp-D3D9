// Sound through the level (acoustics.h): Steam Audio's direct path, occlusion and transmission by material, run for
// every 3D sound the mixer is playing, on a thread of its own. Loaded from phonon.dll at run time, so a build or a
// player without it is unchanged.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "audio/acoustics.h"
#include "audio/audio.h"
#include "audio/bounces.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

#include "../../third_party/steamaudio/include/phonon.h"
#include "core/log.h"

namespace audio::acoustics {

namespace {

// Steam Audio's entry points, read from the library
#define IPL_FUNCS(X)                                                                                              \
    X(iplContextCreate) X(iplContextRelease) X(iplEmbreeDeviceCreate) X(iplSceneCreate) X(iplSceneRelease)      \
    X(iplSceneCommit) X(iplStaticMeshCreate) X(iplStaticMeshRelease) X(iplStaticMeshAdd) X(iplSimulatorCreate)    \
    X(iplStaticMeshRemove)                                                                                        \
    X(iplSimulatorSetScene) X(iplSimulatorCommit) X(iplSimulatorSetSharedInputs) X(iplSimulatorRunDirect)        \
    X(iplSourceCreate) X(iplSourceRelease) X(iplSourceAdd) X(iplSourceRemove) X(iplSourceSetInputs)               \
    X(iplSourceGetOutputs) X(iplHRTFCreate) X(iplBinauralEffectCreate) X(iplBinauralEffectRelease)                \
    X(iplBinauralEffectReset) X(iplBinauralEffectApply) X(iplSceneRetain)                                      \
    X(iplSimulatorRunReflections) X(iplReflectionEffectCreate) X(iplReflectionEffectApply)                       \
    X(iplReflectionEffectReset) X(iplAmbisonicsDecodeEffectCreate) X(iplAmbisonicsDecodeEffectApply)             \
    X(iplAmbisonicsDecodeEffectReset)
struct Api {
#define IPL_POINTER(name) decltype(&::name) name = nullptr;
    IPL_FUNCS(IPL_POINTER)
#undef IPL_POINTER
};
Api g_ipl;

static_assert(sizeof(Material) == sizeof(IPLMaterial), "Material is IPLMaterial");

constexpr auto kStep = std::chrono::milliseconds(15);  // a run of the rays, about once a frame
constexpr int64_t kStaleMs = 1000;                     // a sound not mixed for this long is let go
constexpr float kNear = 2.0f, kNearAside = 1.0f;                          // metres: a sound this close to the listener is never blocked,
                                                       // the listener's own steps and shots among them
// metres: a sound is a ball, partly hidden behind an edge, so a sound by a doorway or round a corner fades in rather
// than switching, the nearest thing to sound bending round an edge before paths through doorways (raised from 0.3 on
// 10 Nov 2026: a player heard the muffling come on too hard). Keep it under the game's raise plus a little, or the
// floor hides part of every sound
constexpr float kRadius = 0.6f;
constexpr int kSamples = 32;                           // points in that ball
constexpr int kSurfaces = 3;                           // walls between counted for transmission
// A blocked sound keeps only what its walls pass: one thin wall (a face of concrete, wood or glass) leaves a dull sound,
// a thick wall (two faces) or two walls next to nothing, and a sound with an opening near it is heard through the
// opening (Ways). There was a floor under it, the least of each band any blocked sound kept (-6, -10.5 and -16.5 dB),
// and with it a person was heard walking outside a closed brick building (player report, 11 Nov 2026). Under kSilent, nothing
constexpr float kSilent = 0.003f;  // -50 dB
constexpr float kFollow = 0.3f;  // each mix block moves this much of the way to the latest result, about 30 ms
// Steam Audio's transmission is a wall's own (a wood wall passes 1.4% of the middle band, concrete 0.2%), and all of
// it was under the floor there was: a listening check found a wood wall and a concrete one heard alike (31% and 30%,
// 10 Nov 2026). Raised to this power a face of wood keeps 5%, glass 11%, concrete 1.3%. At 0.4 (18, 29 and 8%) a sound in
// the next room was heard from where it is through the wall, and, first and as loud as its bounces, drew them to the
// same place (a player's report, 31 Dec 2026); its deep part still comes through (xdk/dsound.cpp, Muffled)
constexpr float kThin = 0.7f;
constexpr int64_t kYoung = 120;  // milliseconds
constexpr float kWayFollow = 0.15f;  // a way's place and level follow the latest result more slowly: ways switch
constexpr float kSameWay = 0.64f;    // 50 degrees: a surface this near a way's direction is the same way, moved
constexpr float kSpeedOfSound = 343;

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

struct Sound {
    float pos[3] = {};  // in the level's space
    float raw[3] = {};  // as the mixer gave it
    bool placed = false;
    int64_t seen = 0;
    float target[3] = {1, 1, 1};  // the rays' last result
    float heard[3] = {1, 1, 1};   // what the mixer was given, following target
    // its bounces (Ways): the surfaces they reach the listener from, each its direction in the level, how much of each
    // band it brings and how much later than the first; then what the mixer was given, following those. One keeps its
    // place while a surface near its direction goes on bringing some, and fades out where it is when none does
    struct Way {
        float from[3] = {}, gain[3] = {}, later = 0;
        float at[3] = {}, heard[3] = {};
        bool Lit() const { return heard[0] > 0 || heard[1] > 0 || heard[2] > 0; }
    } ways[kWays];
    bool Bounced() const {  // some surface brings it, by the latest result
        return std::any_of(ways, ways + kWays, [](const Way& w) { return w.gain[1] > 0; });
    }
    int64_t began = 0;  // when it was first mixed
};

std::mutex g_mutex;  // the members below
std::condition_variable g_wake;
std::vector<Door> g_doors;    // the closed ones, in the level (SetDoors)
uint64_t g_doors_list = 1;    // counts the lists given

std::unordered_map<uint32_t, Sound> g_sounds;
std::optional<Scene> g_pending;  // a level for the thread to build
bool g_scene = false;            // a level is built and in use
float g_meters = 1;
float g_raise = 0;  // the level's Scene::raise
bool g_started = false;
float g_listener[3] = {};  // in the level's space, as the mixer last gave it
float g_listener_raw[3] = {};  // and in the sounds' own space, so a new space moves it with no sound playing
bool g_hearing = false;  // SetHearing: the sounds heard from elsewhere than the game's listener
float g_hearing_pose[9] = {};  // place, front, top, in the sounds' space
float g_origin[3] = {}, g_axes[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  // the sounds' space in the level (SetSoundSpace)
bool g_test = false;   // a test sound is placed (PlaceTestSound)
float g_test_at[3] = {};  // where, in the level, before the level's raise
constexpr uint32_t kTestSound = 0xFFFFFFFEu;  // its id among the sounds

void ToLevel(const float in[3], float out[3]) {
    for (int i = 0; i < 3; i++) out[i] = g_origin[i] + in[0] * g_axes[i] + in[1] * g_axes[3 + i] + in[2] * g_axes[6 + i];
}

// The bass goes round the head's filter to both ears alike. A real head takes nothing from it: under a few hundred Hz a
// wave is far longer than a head is wide. The head's measured filters do: under 120 Hz they are 2 dB short of a sound
// ahead and up to 3.6 dB short in the very ear a sound at the side faces, and for a sound nearer than kHeadNear, where
// Steam Audio blends the filter with the plain sound, the two cancel: 13 dB short at 50 Hz and 7 at 100 (measured with an
// impulse, 27 Dec 2026, after a player's report that the mix was missing low end). A
// fourth order Linkwitz-Riley pair parts the two, and the bass is held back to meet the filter's output in step: with
// kBassLater every direction and distance is within 1.6 dB of whole under the split, 0.7 dB rms
constexpr double kBassSplit = 250;         // Hz
constexpr uint32_t kBassLater = 120;       // samples
struct Bass {
    double low[2][2] = {}, high[2][2] = {};  // two second order sections each
    float late[kBassLater] = {};
    uint32_t at = 0;
    void Split(float x, float& deep, float& rest) {
        static const double k = std::tan(3.14159265358979 * kBassSplit / 48000), n = 1 / (1 + 1.41421356237310 * k + k * k);
        static const double a1 = 2 * (k * k - 1) * n, a2 = (1 - 1.41421356237310 * k + k * k) * n;
        auto run = [](double in, double* z, double b0, double b1) {
            double y = b0 * in + z[0];
            z[0] = b1 * in - a1 * y + z[1];
            z[1] = b0 * in - a2 * y;
            return y;
        };
        double l = x, h = x;
        for (int s = 0; s < 2; s++) {
            l = run(l, low[s], k * k * n, 2 * k * k * n);
            h = run(h, high[s], n, -2 * n);
        }
        rest = float(h);
        deep = late[at];
        late[at] = float(l);
        at = (at + 1) % kBassLater;
    }
};
// Headphones (Ears). The head is Steam Audio's own, made by the thread when headphones are first asked for; each sound's
// filter is made, run and let go under g_ears_mutex, by the mixer's thread but for Forget
constexpr uint32_t kFrame = 480;        // frames in a block: 10 ms, what the output asks for
constexpr float kHeadNear = 0.5f;       // metres: nearer than this a sound moves into the head
constexpr int64_t kEarRestMs = 60;      // a filter not run for this long starts clean: the sound began again
constexpr int64_t kEarStaleMs = 2000;   // and one not run for this long is let go
std::atomic<bool> g_headphones{false};
std::atomic<IPLContext> g_context{nullptr};
std::atomic<IPLHRTF> g_hrtf{nullptr};
std::atomic<float> g_scale{1.0f};  // metres in one unit, as g_meters, for the mixer's thread
struct Ear {
    IPLBinauralEffect effect = nullptr;
    int64_t used = 0;
    Bass bass;
};
std::mutex g_ears_mutex;
std::unordered_map<uint64_t, Ear> g_ears;  // by sound and image
int64_t g_ears_swept = 0;

// The room (RoomAnswer). 4096 rays of 32 bounces from the listener, for two seconds of sound: the first 200 ms, the early
// echoes, are kept as traced (first order Ambisonics), the rest is our own hall (Hall) ringing as long as the trace
// measured, with Steam Audio's hybrid reverb kept out, and under the open sky the far echoes the trace found (Echoes)
constexpr int kRoomRays = 4096;
constexpr int kRoomBounces = 32;
constexpr int kRoomDiffuse = 32;
constexpr float kRoomSeconds = 2.0f;
// traced: Steam Audio's reverb, which followed, was fitted to the traced part's end and came out 30 dB short at 100 ms
constexpr float kRoomTraced = 0.2f;
constexpr int kRoomIr = int(kRoomSeconds * 48000);
// between traces: four a second follow a listener at a run (a room's echo changes over metres, not steps), and at 100
// the traces took a third of a processor on a PC (12 ms each on four threads, 10 Nov 2026)
constexpr int64_t kRoomRestMs = 250;
// How loud the room answers. Traced as it is, a room's answer to a sound made at the listener has the room's size in
// it and the floor under the listener's feet: a bare concrete room of 300 m3 answers 9 dB over the sound itself, most
// of it the floor's and ceiling's first echo, and a hall of 45,000 m3 1 dB over, 94% of it the floor. A game's mix has
// no room for the first, and a step's echo in the second was lost under its music (both heard in play, 10 Nov 2026).
// So: surfaces within kRoomNear of the listener give no first echo (Steam Audio's irradianceMinDistance, which drops
// them: measured), since the sounds answered are not at the listener's feet. And each trace is measured, an impulse
// run through it for a second, and its two parts fitted apart. The reverberation, later than 80 ms, is brought to
// kRoomWet of the sound for a room that rings kRoomRing seconds, and more or less as it rings longer or shorter,
// whatever its size, as a game's reverb presets are (their level is how loud a reverb starts, so its energy goes with
// its length). The early echoes are raised by no more than kRoomEarlyRaise and to no more than kRoomEarly of the
// sound: a carpeted room, nearly all early echo, stays dry. One gain for both, tried first, let a nave's
// reverberation swing 10 dB from one place in it to the next by how near its walls were (10 Nov 2026). Neither part
// is raised under the open sky (kRoomSky): a few faint echoes off a hut and distant cliffs came up 10 to 15 dB to
// stand in for a reverberation there is not, and how much of the answer comes late does not tell the open air from a
// nave (11% to 25% outdoors, 27% to 90% in a nave, 13% in a crypt)
constexpr float kRoomNear = 3.0f;    // metres
// (-4 dB, all of the ring's length in the level and the echoes raised up to 12 dB was "way too overpowering" in a nave
// with the music off, player report, 12 Nov 2026: now -9, half the length's dB, and 6)
constexpr float kRoomWet = -9.0f;    // dB at level 1
constexpr float kRoomRing = 1.5f;    // seconds
constexpr float kRoomEarly = -3.0f;  // dB at level 1
constexpr float kRoomEarlyRaise = 6.0f;  // dB
constexpr float kRoomFitMin = -24.0f, kRoomFitMax = 30.0f;
constexpr float kRoomRingMin = 0.3f, kRoomRingMax = 6.0f;  // seconds a room is taken to ring, for the fit
// Steam Audio's first order binaural decode adds its virtual speakers' heads up alike at low frequencies: next to the
// speaker decode a room came out 11 dB louder under 250 Hz, 4 dB at 1 kHz and 5 dB quieter at 2 kHz (measured, 10 Nov
// 2026), and a footstep's echo in a nave was heard as a thump under 1 kHz and no tail. A shelf takes the lows back down
constexpr float kRoomHeadLow = -9.0f;    // dB, under the shelf
constexpr float kRoomHeadShelf = 700.0f; // Hz, its middle
// How open the place is: rays from the listener toward kRoomSky directions over and round it (the zenith, and rings
// of 8 at 20 and 70 degrees up), that meet nothing within kRoomSkyFar. Only the zenith and the steep ring count: a
// roof is what makes a room, and in a valley the cliffs stop the lower rays (beside a hut in Siberia, open sky
// overhead, 2 of 17 rays at 15 and 50 degrees got out, 11 Nov 2026). Open at kRoomOpenNone of them no longer has its
// echo raised at all, and at kRoomOpenAll and under, all of it. A nave or a crypt is closed in every direction. A roof
// straight overhead (the zenith's ray stopped) counts the rest half
constexpr int kRoomSky = 17;
// How high the roof is: points straight up at these heights, the lowest a ray cannot reach is the roof. Under a roof
// a room rings at least kRoomRingHigh seconds a metre of it: a cathedral's gallery under a roof 26 m up traced 0.8 s,
// its sound let out through the high windows the level leaves open, where the nave beside it, 40 m, traced 4.6 s
// (11 Nov 2026). A low room's own trace is longer than this, so it changes nothing there
constexpr float kRoomRoofs[] = {3, 6, 10, 15, 20, 25, 30, 40};
constexpr int kRoomRoof = int(std::size(kRoomRoofs));
constexpr float kRoomRingHigh = 0.08f;  // seconds a metre
constexpr float kRoomSkyFar = 50.0f;  // metres
constexpr float kRoomOpenAll = 0.12f, kRoomOpenNone = 0.4f;
// how closed a place is, 0 under the open sky to 1 under a roof (kRoomOpenAll, kRoomOpenNone)
float Closed(float open) {
    float c = std::clamp((kRoomOpenNone - open) / (kRoomOpenNone - kRoomOpenAll), 0.0f, 1.0f);
    return c * c * (3 - 2 * c);
}
// Under the open sky there is no reverberation, but there are echoes: a shot heard off cliffs and a dam a second or two
// later (player report, 11 Nov 2026: a sniper shot in Siberia's valley sounded as it did indoors). The trace measured (Fit) is
// kept for two seconds, and its strongest moments later than kRoomTraced, up to kEchoTaps of them (10 ms each) within kEchoRange
// of the strongest, become echoes of their own: the sound again, at that delay, from that direction, duller (kEchoDull).
// Physically a cliff 100 m off answers 30 dB or more under the shot, unheard in a game's mix, so they are brought to
// kRoomOpenEcho of the sound, raised by no more than kRoomOpenRaise; as much less as the place is closed (a roof's
// room has its hall instead). With one gain for the whole trace a hut's wall beside the listener held them down, and
// keeping surfaces 12 m off out of the trace took the cliffs' echoes down 15 dB too (a test scene, 11 Nov 2026)
constexpr int kEchoTaps = 12;
constexpr float kEchoRange = 24.0f;      // dB
constexpr float kEchoDull = 3000.0f;     // Hz
constexpr float kRoomOpenEcho = -12.0f;  // dB at level 1, all of them
constexpr float kRoomOpenRaise = 24.0f;  // dB
constexpr int kEchoMax = int(kRoomSeconds * 48000);
struct Echoes {
    int n = 0;
    int delay[kEchoTaps] = {};
    float gain[kEchoTaps] = {};
    float dir[kEchoTaps][3] = {};  // in the level's axes, toward where it comes from
};
constexpr int kRoomFitBlocks = int(kRoomSeconds * 100);  // of 10 ms: the trace, and its echoes (Echoes)
constexpr int kRoomFitLate = 100;    // the reverberation is fitted in its first second
constexpr int kRoomFitEarly = 8;
constexpr int64_t kRoomFitMs = 2000; // measured again this often, or when the listener has moved kRoomFitMove metres
constexpr float kRoomFitMove = 1.5f;
constexpr float kRoomSpeakers = 0.47f;  // Steam Audio's speaker decode of a room is 6.6 dB over its head's (measured)
std::atomic<bool> g_room{false};
std::atomic<float> g_room_level{0.5f};
std::atomic<float> g_tails{1.0f};  // how much of a recording's own echo is kept (SetTails)
std::atomic<bool> g_room_traced{false};  // the level in use has a trace
std::atomic<float> g_room_ms{0};
std::atomic<float> g_room_fit{0};   // the gain that fits the last trace measured, at level 1: its early echoes
std::atomic<float> g_room_hall{0};  // and the hall's (Hall), at level 1
std::atomic<float> g_room_least{0};  // the least the hall rings, for the roof's height (kRoomRingHigh)
Echoes g_room_echoes;                 // under g_mutex: the open air's echoes (Fit), at level 1
std::atomic<uint32_t> g_room_echoes_set{0};
std::atomic<IPLSource> g_room_source{nullptr};  // the listener, in the room's own simulator; made once, never let go
std::atomic<IPLReflectionEffect> g_room_effect{nullptr};
std::atomic<IPLAmbisonicsDecodeEffect> g_room_decode{nullptr};
std::condition_variable g_room_wake;
std::optional<IPLScene> g_room_scene;  // under g_mutex: a level for the room's thread, its own hold on it; null, none
std::optional<IPLScene> g_room_doors;  // under g_mutex: the same level built again with its closed doors (Doors)

std::atomic<bool> g_paths{[] {
    const char* v = std::getenv("XBE_ACOUSTICS_PATHS");
    return !(v && (std::strcmp(v, "0") == 0 || std::strcmp(v, "off") == 0));
}()};
std::atomic<bool> g_on{false};
std::atomic<float> g_strength{1.0f};
std::atomic<int> g_state{0};  // 0 not tried, 1 loaded, -1 unavailable
int64_t g_alternate = [] {  // XBE_ACOUSTICS_ALTERNATE: milliseconds on, then as many off
    const char* v = std::getenv("XBE_ACOUSTICS_ALTERNATE");
    return v ? int64_t(std::atof(v) * 1000) : 0;
}();
std::atomic<int64_t> g_alternate_set{-1};  // Alternate's, when it has been called
// XBE_ACOUSTICS_LOG=1: where the listener is, the sounds' space and how many sounds are blocked, every five seconds; a
// number above 1 is the milliseconds between
int64_t g_log = [] {
    const char* v = std::getenv("XBE_ACOUSTICS_LOG");
    int64_t ms = v ? std::atoll(v) : 0;
    return ms <= 0 ? 0 : ms == 1 ? 5000 : ms;
}();

bool Env(const char* name, bool& value) {
    const char* v = std::getenv(name);
    if (!v || !*v) return false;
    value = !(std::strcmp(v, "0") == 0 || std::strcmp(v, "off") == 0);
    return true;
}

bool LoadPhonon() {
#ifdef _WIN32
    HMODULE lib = ::LoadLibraryW(L"phonon.dll");
    auto find = [lib](const char* name) { return reinterpret_cast<void*>(GetProcAddress(lib, name)); };
#else
    void* lib = dlopen("libphonon.so", RTLD_NOW | RTLD_LOCAL);
    auto find = [lib](const char* name) { return dlsym(lib, name); };
#endif
    if (!lib) {
        LOGR("acoustics: Steam Audio (phonon) is not beside the executable, sounds play as before");
        return false;
    }
#define IPL_FIND(name)                                                        \
    g_ipl.name = reinterpret_cast<decltype(g_ipl.name)>(find(#name));         \
    if (!g_ipl.name) {                                                        \
        LOGR("acoustics: Steam Audio has no %s, sounds play as before", #name); \
        return false;                                                         \
    }
    IPL_FUNCS(IPL_FIND)
#undef IPL_FIND
    return true;
}

// what the thread owns
struct Simulation {
    IPLContext context = nullptr;
    IPLEmbreeDevice embree = nullptr;
    IPLSceneType type = IPL_SCENETYPE_DEFAULT;
    IPLSimulator simulator = nullptr;
    IPLScene scene = nullptr;
    IPLStaticMesh mesh = nullptr;
    // the level as built (Build), kept to build it again with the closed doors in it (Doors)
    std::vector<IPLVector3> base_vertices;
    std::vector<IPLTriangle> base_triangles;
    std::vector<IPLint32> base_material;
    std::vector<IPLMaterial> base_materials;
    uint64_t doors_built = 0;  // the list the scene was made with (g_doors_list), 0: none
    std::unordered_map<uint32_t, IPLSource> sources;
    bool head_tried = false;
};

void IPLCALL Log(IPLLogLevel level, const char* message) {
    if (level == IPL_LOGLEVEL_ERROR || level == IPL_LOGLEVEL_WARNING) LOGR("acoustics: Steam Audio: %s", message);
}

bool Open(Simulation& s) {
    if (!LoadPhonon()) return false;
    IPLContextSettings cs{};
    cs.version = STEAMAUDIO_VERSION;
    cs.logCallback = Log;
    cs.simdLevel = IPL_SIMDLEVEL_AVX2;
    if (g_ipl.iplContextCreate(&cs, &s.context) != IPL_STATUS_SUCCESS) {
        LOGR("acoustics: Steam Audio did not start, sounds play as before");
        return false;
    }
    IPLEmbreeDeviceSettings es{};
    if (g_ipl.iplEmbreeDeviceCreate(s.context, &es, &s.embree) == IPL_STATUS_SUCCESS) s.type = IPL_SCENETYPE_EMBREE;
    IPLSimulationSettings ss{};
    ss.flags = IPL_SIMULATIONFLAGS_DIRECT;
    ss.sceneType = s.type;
    ss.maxNumOcclusionSamples = kSamples;
    ss.maxOrder = 1;
    ss.samplingRate = 48000;
    ss.frameSize = 480;
    if (g_ipl.iplSimulatorCreate(s.context, &ss, &s.simulator) != IPL_STATUS_SUCCESS) {
        LOGR("acoustics: Steam Audio's simulator did not start, sounds play as before");
        return false;
    }
    LOGR("acoustics: Steam Audio %u.%u.%u, %s rays", STEAMAUDIO_VERSION_MAJOR, STEAMAUDIO_VERSION_MINOR,
         STEAMAUDIO_VERSION_PATCH, s.type == IPL_SCENETYPE_EMBREE ? "Embree" : "built-in");
    g_context = s.context;
    return true;
}

// the head for headphones, Steam Audio's own, once
void MakeHead(Simulation& s) {
    if (s.head_tried) return;
    s.head_tried = true;
    IPLAudioSettings as{48000, IPLint32(kFrame)};
    IPLHRTFSettings hs{};
    hs.type = IPL_HRTFTYPE_DEFAULT;
    hs.volume = 1.0f;
    hs.normType = IPL_HRTFNORMTYPE_NONE;
    IPLHRTF hrtf = nullptr;
    if (g_ipl.iplHRTFCreate(s.context, &as, &hs, &hrtf) != IPL_STATUS_SUCCESS) {
        LOGR("acoustics: Steam Audio's head did not load, headphones sound as before");
        return;
    }
    g_hrtf = hrtf;
    LOGR("acoustics: Steam Audio's head is ready, for headphones and the room");
}

// The level built again with the closed doors in it (SetDoors), two triangles a door of its own material, and handed to
// the simulator and the room's thread in place of the last. A whole scene a change: a door mesh removed from the scene
// and another added, by one commit or two, left no door blocking anything (13 Nov 2026, Embree). The level's ways stay
// as worked out, and are checked against the new scene. A door with a corner that is not a number is left out
void Doors(Simulation& s, const std::vector<Door>& doors, uint64_t list, float meters) {
    std::vector<IPLVector3> vertices = s.base_vertices;
    std::vector<IPLTriangle> triangles = s.base_triangles;
    std::vector<IPLint32> material = s.base_material;
    std::vector<IPLMaterial> materials = s.base_materials;
    size_t in = 0;
    for (const Door& d : doors) {
        bool fine = true;
        for (const auto& c : d.corner) fine = fine && std::isfinite(c[0] + c[1] + c[2]);
        if (!fine) continue;
        IPLint32 v = IPLint32(vertices.size()), m = IPLint32(materials.size());
        for (const auto& c : d.corner) vertices.push_back({c[0] * meters, c[1] * meters, c[2] * meters});
        triangles.push_back({{v, v + 1, v + 2}});
        triangles.push_back({{v, v + 2, v + 3}});
        material.push_back(m);
        material.push_back(m);
        IPLMaterial made;
        std::memcpy(&made, &d.made, sizeof made);
        materials.push_back(made);
        in++;
    }
    IPLSceneSettings ss{};
    ss.type = s.type;
    ss.embreeDevice = s.embree;
    IPLStaticMeshSettings ms{};
    ms.numVertices = IPLint32(vertices.size());
    ms.numTriangles = IPLint32(triangles.size());
    ms.numMaterials = IPLint32(materials.size());
    ms.vertices = vertices.data();
    ms.triangles = triangles.data();
    ms.materialIndices = material.data();
    ms.materials = materials.data();
    IPLScene scene = nullptr;
    IPLStaticMesh mesh = nullptr;
    int64_t began = NowMs();
    if (g_ipl.iplSceneCreate(s.context, &ss, &scene) != IPL_STATUS_SUCCESS ||
        g_ipl.iplStaticMeshCreate(scene, &ms, &mesh) != IPL_STATUS_SUCCESS) {
        if (scene) g_ipl.iplSceneRelease(&scene);
        s.doors_built = list;  // not tried again until the list changes
        LOGR("acoustics: the level could not be built with its doors, they block nothing");
        return;
    }
    g_ipl.iplStaticMeshAdd(mesh, scene);
    g_ipl.iplSceneCommit(scene);
    g_ipl.iplSimulatorSetScene(s.simulator, scene);
    g_ipl.iplSimulatorCommit(s.simulator);
    if (s.mesh) g_ipl.iplStaticMeshRelease(&s.mesh);
    if (s.scene) g_ipl.iplSceneRelease(&s.scene);
    s.mesh = mesh;
    s.scene = scene;
    s.doors_built = list;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_room_doors && *g_room_doors) g_ipl.iplSceneRelease(&*g_room_doors);
        g_room_doors = g_ipl.iplSceneRetain(scene);
    }
    if (g_log)
        LOGR("acoustics: %zu closed doors in the scene (%zu given), built in %lld ms", in, doors.size(),
             static_cast<long long>(NowMs() - began));
}

// the level built and handed to the simulator, the one before let go; false for an empty level
bool Build(Simulation& s, const Scene& level) {
    IPLScene scene = nullptr;
    IPLStaticMesh mesh = nullptr;
    size_t tris = level.triangles.size() / 3;
    if (tris && !level.materials.empty()) {
        IPLSceneSettings ss{};
        ss.type = s.type;
        ss.embreeDevice = s.embree;
        std::vector<IPLVector3> vertices(level.vertices.size() / 3);
        for (size_t i = 0; i < vertices.size(); i++)
            vertices[i] = {level.vertices[i * 3] * level.meters, level.vertices[i * 3 + 1] * level.meters,
                           level.vertices[i * 3 + 2] * level.meters};
        // a surface that passes all of every band (a grate, a fence, a foliage card) is left out: in the rays it would
        // still stop a way round and the sky (kRoomSky), and in the room's trace it would answer as a perfect mirror
        std::vector<IPLTriangle> triangles;
        std::vector<IPLint32> material;
        triangles.reserve(tris);
        material.reserve(tris);
        for (size_t t = 0; t < tris; t++) {
            IPLint32 m = t < level.material.size() ? IPLint32(level.material[t]) : 0;
            if (m < 0 || size_t(m) >= level.materials.size()) m = 0;
            const Material& made = level.materials[size_t(m)];
            if (made.transmission[0] >= 0.999f && made.transmission[1] >= 0.999f && made.transmission[2] >= 0.999f)
                continue;
            IPLTriangle tri{};
            for (int k = 0; k < 3; k++) tri.indices[k] = IPLint32(level.triangles[t * 3 + k]);
            triangles.push_back(tri);
            material.push_back(m);
        }
        tris = triangles.size();
        std::vector<IPLMaterial> materials(level.materials.size());
        std::memcpy(materials.data(), level.materials.data(), materials.size() * sizeof(IPLMaterial));
        IPLStaticMeshSettings ms{};
        ms.numVertices = IPLint32(vertices.size());
        ms.numTriangles = IPLint32(triangles.size());
        ms.numMaterials = IPLint32(materials.size());
        ms.vertices = vertices.data();
        ms.triangles = triangles.data();
        ms.materialIndices = material.data();
        ms.materials = materials.data();
        if (g_ipl.iplSceneCreate(s.context, &ss, &scene) != IPL_STATUS_SUCCESS ||
            g_ipl.iplStaticMeshCreate(scene, &ms, &mesh) != IPL_STATUS_SUCCESS) {
            LOGR("acoustics: %s: Steam Audio could not take the level, sounds play as before", level.name);
            if (scene) g_ipl.iplSceneRelease(&scene);
            scene = nullptr;
        } else {
            g_ipl.iplStaticMeshAdd(mesh, scene);
            g_ipl.iplSceneCommit(scene);
            s.base_vertices = std::move(vertices);
            s.base_triangles = std::move(triangles);
            s.base_material = std::move(material);
            s.base_materials = std::move(materials);
        }
    }
    g_ipl.iplSimulatorSetScene(s.simulator, scene);
    g_ipl.iplSimulatorCommit(s.simulator);
    if (s.mesh) g_ipl.iplStaticMeshRelease(&s.mesh);
    s.doors_built = 0;
    if (!scene) {
        s.base_vertices.clear();
        s.base_triangles.clear();
        s.base_material.clear();
        s.base_materials.clear();
    }
    if (s.scene) g_ipl.iplSceneRelease(&s.scene);
    s.mesh = mesh;
    s.scene = scene;
    if (scene)
        LOGR("acoustics: %s: %zu triangles, %zu materials", level.name, tris, level.materials.size());
    return scene != nullptr;
}

IPLCoordinateSpace3 At(const float p[3], float meters) {
    IPLCoordinateSpace3 c{};
    c.right = {1, 0, 0};
    c.up = {0, 1, 0};
    c.ahead = {0, 0, -1};
    c.origin = {p[0] * meters, p[1] * meters, p[2] * meters};
    return c;
}

// What a wall takes from a sound is heard again off the level's surfaces, traced for each hidden sound along paths of our
// own (bounces.h). The room's echo alone did not bring it: it is fed the sound as the walls leave it, so a sound a step
// behind a corner had nothing left to bounce (a player's report, 27 Dec 2026). A sound first looked at gets kFirstLots of
// paths at once and one more a run of the rays, averaged over kLots while nothing moves and over kLotsMoving while the
// listener or the sound does; past kTraceTime the rest wait for the next run
constexpr int kFirstLots = 4;
constexpr int kLots = 48, kLotsMoving = 12;
constexpr float kJump = 2.0f;          // metres: a move this long starts the average again
constexpr int64_t kTraceTime = 6;      // milliseconds
constexpr float kMostBounced = 0.7f;   // -3 dB: a hard corridor sends back more than the straight sound would be, and the
                                       // wall still has to be heard
struct Traced {
    bounces::Bounced mean;
    int lots = 0;
    bounces::Vec ear{}, sound{};
    uint64_t doors = 0;
};
void HandLevel(bounces::Level& rays, const std::vector<IPLVector3>& vertices, const std::vector<IPLTriangle>& triangles,
               const std::vector<IPLint32>& material, const std::vector<IPLMaterial>& materials) {
    std::vector<bounces::Level::Triangle> out;
    out.reserve(triangles.size());
    for (size_t t = 0; t < triangles.size(); t++) {
        const IPLVector3 &a = vertices[size_t(triangles[t].indices[0])], &b = vertices[size_t(triangles[t].indices[1])],
                         &c = vertices[size_t(triangles[t].indices[2])];
        out.push_back({{a.x, a.y, a.z}, {b.x - a.x, b.y - a.y, b.z - a.z}, {c.x - a.x, c.y - a.y, c.z - a.z},
                       {}});
        std::copy_n(materials[size_t(material[t])].absorption, 3, out.back().absorbs);
    }
    // for tools/waytest: the level's triangles as the rays have them, a file a level
    if (const char* folder = std::getenv("XBE_ACOUSTICS_DUMP")) {
        static int levels = 0;
        std::string path = std::string(folder) + "/level" + std::to_string(++levels) + ".tris";
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(out.data(), sizeof out[0], out.size(), f);
            std::fclose(f);
            LOGR("acoustics: %zu triangles written to %s", out.size(), path.c_str());
        }
    }
    rays.Build(std::move(out));
}
void HandDoors(bounces::Level& rays, const std::vector<Door>& doors, float meters) {
    std::vector<bounces::Level::Triangle> out;
    for (const Door& d : doors) {
        bool fine = true;
        for (const auto& c : d.corner) fine = fine && std::isfinite(c[0] + c[1] + c[2]);
        for (int t = 1; fine && t < 3; t++) {
            bounces::Level::Triangle tri{};
            for (int k = 0; k < 3; k++) {
                tri.a[k] = d.corner[0][k] * meters;
                tri.ab[k] = d.corner[t][k] * meters - tri.a[k];
                tri.ac[k] = d.corner[t + 1][k] * meters - tri.a[k];
            }
            std::copy_n(d.made.absorption, 3, tri.absorbs);
            out.push_back(tri);
        }
    }
    rays.SetDoors(std::move(out));
}

struct Job {
    uint32_t id;
    float pos[3];
    bool beside;
};


// The shelf on a binaural room (kRoomHeadLow), one per ear: first order, unity above it
struct Shelf {
    float b0 = 1, b1 = 0, a1 = 0, x1 = 0, y1 = 0;
    Shelf() {
        float g = std::pow(10.0f, kRoomHeadLow / 20), c = 2.0f * 48000;
        float pole = 2 * 3.14159265f * kRoomHeadShelf / std::sqrt(g), zero = pole * g;  // middle at kRoomHeadShelf
        b0 = (c + zero) / (c + pole);
        b1 = (zero - c) / (c + pole);
        a1 = (pole - c) / (c + pole);
    }
    void Reset() { x1 = y1 = 0; }
    void Run(float* x, uint32_t n) {
        for (uint32_t i = 0; i < n; i++) {
            float y = b0 * x[i] + b1 * x1 - a1 * y1;
            x1 = x[i];
            y1 = y;
            x[i] = y;
        }
    }
};

// A hall's reverberation, after the traced part, in place of Steam Audio's own, which a player heard as a spring reverb in
// a nave (11 Nov 2026). Sixteen delay lines of 23 to 64 ms fed back through a Hadamard matrix, each with a short
// all-pass of its own, each losing 60 dB in the time the trace says the room rings, in Steam Audio's three bands (under
// 800 Hz, to 8 kHz, over: a shelf each side), their lengths swayed a few samples so no line rings at a pitch, behind
// four all-passes that smear an attack into a wash and 50 ms before it starts. Its two ears are two orthogonal sums of
// the lines, so they do not agree. Eight lines and no all-pass in them repeated themselves every 23 ms (an impulse's
// tail 0.3 like itself 23 ms on; this 0.09), and rang 0.66 s for 0.6 and 2.49 s for 2.5 (measured)
constexpr int kHallLines = 16;
struct Hall {
    static constexpr int kLen[kHallLines] = {1117, 1229, 1361, 1453, 1559, 1693, 1801, 1931,
                                             2053, 2179, 2309, 2447, 2591, 2731, 2903, 3061};  // samples at 48 kHz
    static constexpr int kInner[kHallLines] = {113, 149, 191, 223, 271, 307, 349, 397,
                                               131, 167, 211, 241, 283, 331, 367, 419};  // each line's all-pass
    static constexpr int kSmear[4] = {211, 331, 499, 653};
    static constexpr float kSmearGain = 0.6f;
    static constexpr int kPre = 2400;  // samples: 50 ms
    static constexpr int kMask = 4095;
    static constexpr float kSway = 12.0f;  // samples
    float line[kHallLines][kMask + 1] = {};
    float smear[4][1024] = {};
    float pre[kMask + 1] = {};
    int w = 0, sw[4] = {};
    float mid[kHallLines] = {}, low[kHallLines] = {}, high[kHallLines] = {};  // gains: the line's, and shelves' next to it
    float lo[kHallLines] = {}, hi[kHallLines] = {};
    float osc_c[kHallLines] = {}, osc_s[kHallLines] = {}, rot_c[kHallLines] = {}, rot_s[kHallLines] = {};
    float rt[3] = {-1, -1, -1};
    float inner[kHallLines][512] = {};
    int iw = 0;
    Hall() {
        for (int j = 0; j < kHallLines; j++) {
            float hz = 0.31f + 0.08f * j, a = 2 * 3.14159265f * hz / 48000;
            rot_c[j] = std::cos(a);
            rot_s[j] = std::sin(a);
            osc_c[j] = std::cos(1.7f * j);
            osc_s[j] = std::sin(1.7f * j);
        }
    }
    void Reset() {
        std::memset(line, 0, sizeof line);
        std::memset(smear, 0, sizeof smear);
        std::memset(pre, 0, sizeof pre);
        std::memset(inner, 0, sizeof inner);
        std::fill(lo, lo + kHallLines, 0.0f);
        std::fill(hi, hi + kHallLines, 0.0f);
    }
    // the room's reverberation times, low, middle and high (Steam Audio's reverbTimes), and the least it rings for its
    // height (kRoomRingHigh)
    void Set(const float times[3], float least = 0) {
        float t[3];
        for (int b = 0; b < 3; b++) {
            t[b] = std::isfinite(times[b]) ? times[b] : 0.0f;
            t[b] = std::clamp(std::max(t[b], b == 2 ? 0.8f * least : least), kRoomRingMin, kRoomRingMax);
        }
        t[2] = std::min(t[2], t[1]);  // the highs never ring longer than the middle (and the loop stays under 1)
        bool same = true;
        for (int b = 0; b < 3; b++) same = same && std::fabs(t[b] - rt[b]) < 0.01f * t[b];
        if (same) return;
        std::copy(t, t + 3, rt);
        for (int j = 0; j < kHallLines; j++) {
            float g[3];
            for (int b = 0; b < 3; b++) g[b] = std::pow(10.0f, -3.0f * kLen[j] / (t[b] * 48000));
            mid[j] = g[1];
            low[j] = g[0] / g[1] - 1;
            high[j] = g[2] / g[1] - 1;
        }
    }
    void Run(const float* in, float* left, float* right, uint32_t n) {
        const float kLow = 1 - std::exp(-2 * 3.14159265f * 800 / 48000), kHigh = 1 - std::exp(-2 * 3.14159265f * 8000 / 48000);
        for (uint32_t i = 0; i < n; i++) {
            float x = pre[(w - kPre) & kMask];
            pre[w] = in[i];
            for (int k = 0; k < 4; k++) {
                float out = smear[k][(sw[k] - kSmear[k]) & 1023];
                float v = x - kSmearGain * out;
                smear[k][sw[k]] = v;
                sw[k] = (sw[k] + 1) & 1023;
                x = out + kSmearGain * v;
            }
            float s[kHallLines];
            for (int j = 0; j < kHallLines; j++) {
                float c = osc_c[j] * rot_c[j] - osc_s[j] * rot_s[j];
                osc_s[j] = osc_s[j] * rot_c[j] + osc_c[j] * rot_s[j];
                osc_c[j] = c;
                float back = float(w) - (float(kLen[j]) + kSway * (1 + osc_s[j]));
                int i0 = int(std::floor(back));
                float frac = back - float(i0);
                float y = line[j][i0 & kMask] * (1 - frac) + line[j][(i0 + 1) & kMask] * frac;
                float o = inner[j][(iw - kInner[j]) & 511], v = y - 0.5f * o;
                inner[j][iw] = v;
                y = o + 0.5f * v;
                y *= mid[j];
                lo[j] += kLow * (y - lo[j]);
                y += low[j] * lo[j];
                hi[j] += kHigh * (y - hi[j]);
                y += high[j] * (y - hi[j]);
                s[j] = y;
            }
            float ol = 0, orr = 0;
            for (int j = 0; j < kHallLines; j++) {
                ol += s[j];
                orr += (j & 1) ? -s[j] : s[j];
            }
            left[i] = ol * 0.25f;
            right[i] = orr * 0.25f;
            for (int h = 1; h < kHallLines; h <<= 1)  // Hadamard
                for (int a = 0; a < kHallLines; a += 2 * h)
                    for (int b = a; b < a + h; b++) {
                        float u = s[b], v = s[b + h];
                        s[b] = u + v;
                        s[b + h] = u - v;
                    }
            for (int j = 0; j < kHallLines; j++) line[j][w] = s[j] * 0.25f + ((j & 1) ? -x : x);
            w = (w + 1) & kMask;
            iw = (iw + 1) & 511;
            if ((w & 1023) == 0)  // the oscillators kept on their circle
                for (int j = 0; j < kHallLines; j++) {
                    float m = 1 / std::sqrt(osc_c[j] * osc_c[j] + osc_s[j] * osc_s[j]);
                    osc_c[j] *= m;
                    osc_s[j] *= m;
                }
        }
    }
};

// The room's thread: a simulator of its own with the listener as its one source, so a trace never holds up the rays for
// the sounds. Started when a room is first wanted; the levels reach it as the rays' thread builds them
// A trace measured: an impulse through it and through the head, the energy of what comes back in the first second at
// an ear next to the impulse itself, in dB, and how much of it comes later than 80 ms. The gains that fit it, its
// early echoes' (returned) and its reverberation's next to them (`tail`), by how `open` the place is (kRoomWet)
struct Fitted {
    float gain = 1, hall = 0, answered = -120, late = 0, early_db = 0, hall_db = -120, echo_db = -120;
    Echoes echoes;
};
Fitted Fit(IPLReflectionEffect probe, IPLAmbisonicsDecodeEffect ears, IPLSource source, float open, float least) {
    Fitted fit;
    IPLSimulationOutputs out{};
    g_ipl.iplSourceGetOutputs(source, IPL_SIMULATIONFLAGS_REFLECTIONS, &out);
    IPLReflectionEffectParams params = out.reflections;
    params.type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
    params.numChannels = 4;
    params.irSize = kRoomIr;
    for (float& eq : params.eq) eq *= 1e-4f;  // Steam Audio's own reverb kept out (0 silences the trace too: measured)
    static float impulse[kFrame], ambi[4][kFrame], heard[2][kFrame];  // the room's thread alone
    static Hall hall;
    float* in_channels[1] = {impulse};
    float* ambi_channels[4] = {ambi[0], ambi[1], ambi[2], ambi[3]};
    float* ear_channels[2] = {heard[0], heard[1]};
    IPLAudioBuffer in{1, IPLint32(kFrame), in_channels};
    IPLAudioBuffer room{4, IPLint32(kFrame), ambi_channels};
    IPLAudioBuffer two{2, IPLint32(kFrame), ear_channels};
    IPLAmbisonicsDecodeEffectParams dp{};
    dp.order = 1;
    dp.hrtf = g_hrtf;
    dp.orientation.right = {1, 0, 0};
    dp.orientation.up = {0, 1, 0};
    dp.orientation.ahead = {0, 0, -1};
    dp.binaural = IPL_TRUE;
    // the trace, then the hall at 1 (measured once: an effect run again on the same trace is silent, so one run)
    g_ipl.iplReflectionEffectReset(probe);
    g_ipl.iplAmbisonicsDecodeEffectReset(ears);
    hall.Reset();
    hall.Set(params.reverbTimes, least);
    Shelf shelf[2];
    double first = 0, rest = 0, rings_late = 0, heard_all = 0, w_all = 0;
    static double w_energy[kRoomFitBlocks], w_when[kRoomFitBlocks], w_dir[kRoomFitBlocks][3];
    const int traced_blocks = int(kRoomTraced * 100);
    for (int b = 0; b < kRoomFitBlocks; b++) {
        std::fill(impulse, impulse + kFrame, 0.0f);
        if (!b) impulse[0] = 1;
        g_ipl.iplReflectionEffectApply(probe, &params, &in, &room, nullptr);
        g_ipl.iplAmbisonicsDecodeEffectApply(ears, &dp, &room, &two);
        shelf[0].Run(heard[0], kFrame);
        shelf[1].Run(heard[1], kFrame);
        double sum = 0;
        for (uint32_t i = 0; i < kFrame; i++)
            sum += 0.5 * (double(heard[0][i]) * heard[0][i] + double(heard[1][i]) * heard[1][i]);
        // the mixer keeps the trace to kRoomTraced; what comes after it is looked through for echoes
        if (b < kRoomFitEarly) first += sum;
        else if (b < traced_blocks) rest += sum;
        heard_all += sum;
        double e = 0, when = 0, dir[3] = {};
        for (uint32_t i = 0; i < kFrame; i++) {
            float w = ambi[0][i];
            e += double(w) * w;
            when += double(w) * w * (double(b) * kFrame + i);
            dir[0] -= double(w) * ambi[1][i];
            dir[1] += double(w) * ambi[2][i];
            dir[2] -= double(w) * ambi[3][i];
        }
        w_all += e;
        w_energy[b] = e;
        w_when[b] = e > 0 ? when / e : double(b) * kFrame;
        for (int k = 0; k < 3; k++) w_dir[b][k] = dir[k];
        if (b >= kRoomFitLate) continue;
        hall.Run(impulse, heard[0], heard[1], kFrame);
        if (b >= kRoomFitEarly)
            for (uint32_t i = 0; i < kFrame; i++)
                rings_late += 0.5 * (double(heard[0][i]) * heard[0][i] + double(heard[1][i]) * heard[1][i]);
    }
    double all = first + rest;
    if (!std::isfinite(all) || all < 1e-12) return fit;
    fit.answered = float(10 * std::log10(all));
    fit.late = float(rest / all);
    float closed = Closed(open);
    // Closed: the reverberation as it starts, kRoomWet, more as it rings longer (60 dB in the time it rings, the three
    // bands' mean, taken off for its first 80 ms), is the hall's and the traced echoes' after 80 ms together. The early
    // echoes are raised by no more than kRoomEarlyRaise and to no more than kRoomEarly
    float rings = 0;
    for (int b = 0; b < 3; b++) rings += std::max(params.reverbTimes[b], b == 2 ? 0.8f * least : least) / 3;
    rings = std::isfinite(rings) ? std::clamp(rings, kRoomRingMin, kRoomRingMax) : kRoomRingMin;
    float echoes = float(10 * std::log10(std::max(first, 1e-12)));
    float wet = kRoomWet + 5 * std::log10(rings / kRoomRing) - 60 * (kRoomFitEarly * 0.01f) / rings;
    float early = std::min(kRoomEarly - echoes, kRoomEarlyRaise);
    // under the open sky not raised (cut, as a too loud room is, they still are)
    if (early > 0) early *= closed;
    early = std::clamp(early, kRoomFitMin, kRoomFitMax);
    // the hall brings what comes after 80 ms to `wet`, as much as is left; it keeps at least the traced echoes' own
    // share (a small room's late part is nearly all traced echo, and it should still ring on): the echoes come down
    double want = std::pow(10.0, wet / 10) * closed;
    double gain2 = std::pow(10.0, early / 10), traced2 = gain2 * rest;
    double hall2 = rings_late > 1e-12 ? (want - traced2) / rings_late : 0;
    if (closed > 0 && rings_late > 1e-12 && hall2 * rings_late < 0.5 * want) {
        hall2 = 0.5 * want / rings_late;
        gain2 = std::min(gain2, 0.5 * want / std::max(rest, 1e-12));
        early = std::clamp(float(10 * std::log10(std::max(gain2, 1e-12))), kRoomFitMin, kRoomFitMax);
    }
    hall2 = std::max(hall2, 0.0);
    // the open air's echoes: the strongest moments after kRoomTraced, as heard at an ear (the trace's W next to what the
    // head heard of all of it)
    double ear = w_all > 1e-15 ? heard_all / w_all : 0, strongest = 0, heard_echoes = 0;
    for (int b = traced_blocks; b < kRoomFitBlocks; b++) strongest = std::max(strongest, w_energy[b]);
    bool taken[kRoomFitBlocks] = {};
    Echoes& distant = fit.echoes;
    while (closed < 1 && strongest > 0 && distant.n < kEchoTaps) {
        int best = -1;
        for (int b = traced_blocks; b < kRoomFitBlocks; b++)
            if (!taken[b] && (b == 0 || !taken[b - 1]) && (b + 1 >= kRoomFitBlocks || !taken[b + 1]) &&
                (best < 0 || w_energy[b] > w_energy[best]))
                best = b;
        if (best < 0 || w_energy[best] < strongest * std::pow(10.0, -kEchoRange / 10)) break;
        taken[best] = true;
        int k = distant.n++;
        distant.delay[k] = std::clamp(int(w_when[best]), 0, kEchoMax - 1);
        distant.gain[k] = float(std::sqrt(2 * w_energy[best] * ear));  // a pan's two ears share it
        heard_echoes += w_energy[best] * ear;
        double len = std::sqrt(w_dir[best][0] * w_dir[best][0] + w_dir[best][1] * w_dir[best][1] + w_dir[best][2] * w_dir[best][2]);
        for (int c = 0; c < 3; c++) distant.dir[k][c] = len > 1e-20 ? float(w_dir[best][c] / len) : 0.0f;
    }
    if (heard_echoes > 1e-9) {
        double raise = std::min(std::pow(10.0, kRoomOpenEcho / 10) / heard_echoes, std::pow(10.0, kRoomOpenRaise / 10));
        double g = std::sqrt(raise * (1 - closed));
        for (int k = 0; k < distant.n; k++) distant.gain[k] *= float(g);
        fit.echo_db = float(10 * std::log10(heard_echoes * raise * (1 - closed)));
    } else {
        distant.n = 0;
    }
    fit.early_db = early;
    fit.hall_db = hall2 > 0 ? float(10 * std::log10(hall2 * rings_late)) : -120.0f;
    fit.gain = std::pow(10.0f, early / 20);
    fit.hall = float(std::sqrt(std::min(hall2, 1e6)));
    return fit;
}

void RunRoom(IPLContext context, IPLSceneType type) {
    IPLSimulationSettings ss{};
    ss.flags = IPLSimulationFlags(IPL_SIMULATIONFLAGS_REFLECTIONS | IPL_SIMULATIONFLAGS_DIRECT);
    ss.sceneType = type;
    ss.reflectionType = IPL_REFLECTIONEFFECTTYPE_HYBRID;
    ss.maxNumRays = kRoomRays;
    ss.numDiffuseSamples = kRoomDiffuse;
    ss.maxDuration = kRoomSeconds;
    ss.maxOrder = 1;
    // the listener twice, one for the mixer and one to measure (a trace serves one effect only), and the sky's points
    ss.maxNumSources = 2 + kRoomSky + kRoomRoof;
    ss.numThreads = int(std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u));
    ss.samplingRate = 48000;
    ss.frameSize = IPLint32(kFrame);
    IPLSimulator simulator = nullptr;
    IPLSource source = nullptr, twin = nullptr;
    IPLSourceSettings so{};
    so.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
    IPLAudioSettings as{48000, IPLint32(kFrame)};
    IPLReflectionEffectSettings rs{};
    rs.type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
    rs.irSize = kRoomIr;
    rs.numChannels = 4;
    IPLReflectionEffect effect = nullptr, probe = nullptr;  // the mixer's, and one to measure a trace with (Fit)
    IPLAmbisonicsDecodeEffect probe_ears = nullptr;
    if (g_ipl.iplSimulatorCreate(context, &ss, &simulator) != IPL_STATUS_SUCCESS ||
        g_ipl.iplSourceCreate(simulator, &so, &source) != IPL_STATUS_SUCCESS ||
        g_ipl.iplSourceCreate(simulator, &so, &twin) != IPL_STATUS_SUCCESS ||
        g_ipl.iplReflectionEffectCreate(context, &as, &rs, &effect) != IPL_STATUS_SUCCESS ||
        g_ipl.iplReflectionEffectCreate(context, &as, &rs, &probe) != IPL_STATUS_SUCCESS) {
        LOGR("acoustics: Steam Audio's room did not start, sounds have no echo of their rooms");
        return;
    }
    g_ipl.iplSourceAdd(source, simulator);
    g_ipl.iplSourceAdd(twin, simulator);
    // how open the place is (kRoomSky): points far off over and round the listener, and whether a ray reaches them
    IPLSource sky[kRoomSky] = {};
    float sky_dir[kRoomSky][3] = {{0, 1, 0}};
    IPLSourceSettings sky_settings{};
    sky_settings.flags = IPL_SIMULATIONFLAGS_DIRECT;
    for (int k = 0; k < kRoomSky; k++) {
        if (k) {
            float up = (k <= 8 ? 20.0f : 70.0f) * 3.14159265f / 180, round = float(k % 8) * 3.14159265f / 4;
            sky_dir[k][0] = std::cos(up) * std::cos(round);
            sky_dir[k][1] = std::sin(up);
            sky_dir[k][2] = std::cos(up) * std::sin(round);
        }
        if (g_ipl.iplSourceCreate(simulator, &sky_settings, &sky[k]) == IPL_STATUS_SUCCESS)
            g_ipl.iplSourceAdd(sky[k], simulator);
    }
    IPLSource roof[kRoomRoof] = {};  // kRoomRoofs
    for (IPLSource& r : roof)
        if (g_ipl.iplSourceCreate(simulator, &sky_settings, &r) == IPL_STATUS_SUCCESS) g_ipl.iplSourceAdd(r, simulator);
    g_ipl.iplSimulatorCommit(simulator);
    IPLScene scene = nullptr;
    bool said = false;
    int64_t fitted = 0;  // when the trace was last measured, 0: not for this level
    float open = 0;      // how open the place was then (kRoomSky)
    float high = 0;      // and how high its roof (kRoomRoofs), 0 for none
    char rays_seen[kRoomSky + 3] = {};  // for the log: which reach the sky, the zenith | 20 degrees up | 70
    float fitted_at[3] = {};
    for (;;) {
        std::optional<IPLScene> next, doors;
        float listener[3], meters;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_room_wake.wait_for(lock, std::chrono::milliseconds(kRoomRestMs));
            next.swap(g_room_scene);
            doors.swap(g_room_doors);  // always of the level last given (Build lets go of the one before's)
            std::memcpy(listener, g_listener, sizeof listener);
            meters = g_meters;
        }
        if (next) {
            g_room_traced = false;  // the mixer fades the last level's room out
            if (*next) {
                g_ipl.iplSimulatorSetScene(simulator, *next);
                g_ipl.iplSimulatorCommit(simulator);
            }
            if (scene) g_ipl.iplSceneRelease(&scene);
            scene = *next;
            said = false;
            fitted = 0;
        }
        if (doors) {  // the same level with its closed doors: traced from now on, the fit kept
            if (*doors && scene) {
                g_ipl.iplSimulatorSetScene(simulator, *doors);
                g_ipl.iplSimulatorCommit(simulator);
                g_ipl.iplSceneRelease(&scene);
                scene = *doors;
            } else if (*doors) {
                g_ipl.iplSceneRelease(&*doors);
            }
        }
        if (!scene || !g_room || !g_on) continue;
        // no listener yet: for its first seconds a level has it at the world's origin, often outside the level, and a
        // trace from there would be the level's first fit (a crypt read 18% open, 11 Nov 2026)
        if (listener[0] == 0 && listener[1] == 0 && listener[2] == 0) continue;
        if (!g_room_decode.load()) {  // the head decodes it, made by the rays' thread
            IPLHRTF hrtf = g_hrtf;
            if (!hrtf) continue;
            IPLAmbisonicsDecodeEffectSettings ds{};
            ds.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
            ds.hrtf = hrtf;
            ds.maxOrder = 1;
            IPLAmbisonicsDecodeEffect decode = nullptr;
            if (g_ipl.iplAmbisonicsDecodeEffectCreate(context, &as, &ds, &decode) != IPL_STATUS_SUCCESS ||
                g_ipl.iplAmbisonicsDecodeEffectCreate(context, &as, &ds, &probe_ears) != IPL_STATUS_SUCCESS) {
                LOGR("acoustics: Steam Audio's room has no decoder, sounds have no echo of their rooms");
                return;
            }
            g_room_decode = decode;
            g_room_effect = effect;
            g_room_source = source;
        }
        // traced from the listener to the listener: the room as a sound made where the listener stands is answered
        IPLSimulationSharedInputs shared{};
        shared.listener = At(listener, meters);
        shared.numRays = kRoomRays;
        shared.numBounces = kRoomBounces;
        shared.duration = kRoomSeconds;
        shared.order = 1;
        IPLSimulationInputs in{};
        in.flags = IPL_SIMULATIONFLAGS_REFLECTIONS;
        in.source = shared.listener;
        in.reverbScale[0] = in.reverbScale[1] = in.reverbScale[2] = 1.0f;
        // measured before the mixer first hears a level's room, then as the listener moves on; how open the place is
        // first, as it says how much is kept as traced
        float moved = 0;
        for (int k = 0; k < 3; k++) moved += (listener[k] - fitted_at[k]) * (listener[k] - fitted_at[k]);
        int64_t now = NowMs();
        bool refit = !fitted || now - fitted >= kRoomFitMs || std::sqrt(moved) * meters >= kRoomFitMove;
        if (refit) {
            // how open: the share of the sky's rays that meet nothing
            IPLSimulationSharedInputs at{};
            at.listener = shared.listener;
            g_ipl.iplSimulatorSetSharedInputs(simulator, IPL_SIMULATIONFLAGS_DIRECT, &at);
            for (int k = 0; k < kRoomSky; k++) {
                if (!sky[k]) continue;
                IPLSimulationInputs ray{};
                ray.flags = IPL_SIMULATIONFLAGS_DIRECT;
                ray.directFlags = IPL_DIRECTSIMULATIONFLAGS_OCCLUSION;
                ray.occlusionType = IPL_OCCLUSIONTYPE_RAYCAST;
                ray.source = shared.listener;
                ray.source.origin.x += sky_dir[k][0] * kRoomSkyFar;
                ray.source.origin.y += sky_dir[k][1] * kRoomSkyFar;
                ray.source.origin.z += sky_dir[k][2] * kRoomSkyFar;
                g_ipl.iplSourceSetInputs(sky[k], IPL_SIMULATIONFLAGS_DIRECT, &ray);
            }
            for (int k = 0; k < kRoomRoof; k++) {
                if (!roof[k]) continue;
                IPLSimulationInputs ray{};
                ray.flags = IPL_SIMULATIONFLAGS_DIRECT;
                ray.directFlags = IPL_DIRECTSIMULATIONFLAGS_OCCLUSION;
                ray.occlusionType = IPL_OCCLUSIONTYPE_RAYCAST;
                ray.source = shared.listener;
                ray.source.origin.y += kRoomRoofs[k];
                g_ipl.iplSourceSetInputs(roof[k], IPL_SIMULATIONFLAGS_DIRECT, &ray);
            }
            g_ipl.iplSimulatorRunDirect(simulator);
            open = 0;
            int steep = 0;
            std::memset(rays_seen, 0, sizeof rays_seen);
            for (int k = 0, c = 0; k < kRoomSky; k++) {
                IPLSimulationOutputs seen{};
                if (sky[k]) g_ipl.iplSourceGetOutputs(sky[k], IPL_SIMULATIONFLAGS_DIRECT, &seen);
                if (sky[k] && (k == 0 || k > 8)) {
                    open += seen.direct.occlusion;
                    steep++;
                }
                if (k == 1 || k == 9) rays_seen[c++] = '|';
                rays_seen[c++] = !sky[k] ? '?' : seen.direct.occlusion > 0.5f ? 'o' : '.';
            }
            open = steep ? open / float(steep) : 0;
            // a roof straight over the listener halves it: high windows let the steep rays out of a cathedral's
            // gallery (22% open, its hall gone, 11 Nov 2026), where a yard under the open sky has the zenith free
            if (sky[0] && rays_seen[0] == '.') open *= 0.5f;
            high = 0;
            if (sky[0] && rays_seen[0] == '.') {
                high = kRoomSkyFar;
                for (int k = 0; k < kRoomRoof; k++) {
                    IPLSimulationOutputs seen{};
                    if (!roof[k]) continue;
                    g_ipl.iplSourceGetOutputs(roof[k], IPL_SIMULATIONFLAGS_DIRECT, &seen);
                    if (seen.direct.occlusion < 0.5f) {
                        high = kRoomRoofs[k];
                        break;
                    }
                }
            }
        }
        shared.irradianceMinDistance = kRoomNear;
        in.hybridReverbTransitionTime = kRoomTraced;
        in.hybridReverbOverlapPercent = 0.25f;
        IPLSimulationInputs whole = in;  // the one measured keeps all of the trace, for its echoes (Fit)
        whole.hybridReverbTransitionTime = kRoomSeconds;
        int64_t began = NowMs();
        g_ipl.iplSimulatorSetSharedInputs(simulator, IPL_SIMULATIONFLAGS_REFLECTIONS, &shared);
        g_ipl.iplSourceSetInputs(source, IPL_SIMULATIONFLAGS_REFLECTIONS, &in);
        g_ipl.iplSourceSetInputs(twin, IPL_SIMULATIONFLAGS_REFLECTIONS, &whole);
        g_ipl.iplSimulatorRunReflections(simulator);
        float took = float(NowMs() - began);
        g_room_ms = took;
        if (refit) {
            float least = kRoomRingHigh * high;
            Fitted fit = Fit(probe, probe_ears, twin, open, least);
            g_room_least = least;
            g_room_fit = fit.gain;
            g_room_hall = fit.hall;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_room_echoes = fit.echoes;
            }
            g_room_echoes_set++;
            fitted = now;
            std::memcpy(fitted_at, listener, sizeof fitted_at);
            IPLSimulationOutputs out{};
            g_ipl.iplSourceGetOutputs(source, IPL_SIMULATIONFLAGS_REFLECTIONS, &out);
            if (!said)
                LOGR("acoustics: the room round the listener traced in %.0f ms, its reverb %.2f %.2f %.2f s", took,
                     out.reflections.reverbTimes[0], out.reflections.reverbTimes[1], out.reflections.reverbTimes[2]);
            if (!said || g_log)
                LOGR("acoustics: the room answers %.1f dB, %.0f%% of it late, %.0f%% open (%s), roof %.0f m; its echoes raised "
                     "%.1f dB, its hall at %.1f dB, %d far echoes at %.1f dB (strongest %d ms) (reverb %.2f %.2f %.2f s, "
                     "measured in %lld ms)",
                     fit.answered, fit.late * 100, open * 100, rays_seen, high, fit.early_db, fit.hall_db, fit.echoes.n, fit.echo_db,
                     fit.echoes.n ? fit.echoes.delay[0] / 48 : 0,
                     out.reflections.reverbTimes[0],
                     out.reflections.reverbTimes[1], out.reflections.reverbTimes[2],
                     static_cast<long long>(NowMs() - now));
            said = true;
        }
        g_room_traced = true;
    }
}

void Run() {
    Simulation s;
    if (!Open(s)) {
        g_state = -1;
        std::lock_guard<std::mutex> lock(g_mutex);
        g_pending.reset();
        return;
    }
    g_state = 1;
    float listener[3] = {};
    std::vector<Job> jobs;
    int64_t said = NowMs();
    bool room_started = false;
    bounces::Level rays;
    size_t looks = 0;
    int64_t took_most = 0, trace_most = 0;  // milliseconds, for the log
    uint32_t heard_by[2] = {};  // for the log: looks at sounds behind walls, heard off the level's surfaces or not
    std::unordered_map<uint32_t, Traced> traced;
    uint32_t random = 0x9E3779B9u;
    for (;;) {
        if (g_headphones || g_room) MakeHead(s);
        if (g_room && !room_started) {
            room_started = true;
            std::thread(RunRoom, s.context, s.type).detach();
        }
        std::optional<Scene> level;
        float meters;
        jobs.clear();
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_wake.wait_for(lock, kStep);
            level.swap(g_pending);
            meters = g_meters;
            int64_t now = NowMs();
            std::memcpy(listener, g_listener, sizeof listener);
            for (auto it = g_sounds.begin(); it != g_sounds.end();) {
                if (now - it->second.seen > kStaleMs) {
                    it = g_sounds.erase(it);
                    continue;
                }
                const Sound& sound = it->second;
                float d[3] = {sound.pos[0] - listener[0], sound.pos[1] - listener[1], sound.pos[2] - listener[2]};
                // (and no more than kNearAside to any side: a guard behind a thin wall is further)
                bool beside = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) * meters < kNear &&
                              std::hypot(d[0], d[2]) * meters < kNearAside;
                jobs.push_back({it->first, {sound.pos[0], sound.pos[1], sound.pos[2]}, beside});
                ++it;
            }
        }
        if (level) {
            bool built = Build(s, *level);
            HandLevel(rays, s.base_vertices, s.base_triangles, s.base_material, s.base_materials);
            rays.SetDoors({});
            traced.clear();
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_scene = built;
                g_meters = meters = level->meters;
                g_scale = meters;
                g_raise = level->raise;
                // the room's thread takes the level too, with a hold of its own (one it never took is let go)
                if (g_room_scene && *g_room_scene) g_ipl.iplSceneRelease(&*g_room_scene);
                g_room_scene = built ? g_ipl.iplSceneRetain(s.scene) : nullptr;
                if (g_room_doors && *g_room_doors) g_ipl.iplSceneRelease(&*g_room_doors);  // the last level's
                g_room_doors.reset();
                g_room_wake.notify_one();
                for (auto& [id, sound] : g_sounds) {
                    std::fill(sound.target, sound.target + 3, 1.0f);
                    for (Sound::Way& w : sound.ways) std::fill(w.gain, w.gain + 3, 0.0f);
                }
            }
        }
        // the closed doors follow the game's list: the level built again with them (Doors)
        if (s.scene) {
            std::vector<Door> doors;
            uint64_t list = 0;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (g_doors_list != s.doors_built) {
                    doors = g_doors;
                    list = g_doors_list;
                }
            }
            if (list) {
                Doors(s, doors, list, meters);
                HandDoors(rays, doors, meters);
            }
        }
        // sources follow the sounds playing
        bool changed = false;
        for (auto it = s.sources.begin(); it != s.sources.end();) {
            bool playing = std::any_of(jobs.begin(), jobs.end(), [&](const Job& j) { return j.id == it->first; });
            if (playing) {
                ++it;
                continue;
            }
            g_ipl.iplSourceRemove(it->second, s.simulator);
            g_ipl.iplSourceRelease(&it->second);
            it = s.sources.erase(it);
            changed = true;
        }
        if (!s.scene || !g_on) {
            if (changed) g_ipl.iplSimulatorCommit(s.simulator);
            continue;
        }
        for (const Job& j : jobs) {
            if (j.beside || s.sources.count(j.id)) continue;
            IPLSourceSettings ss{};
            ss.flags = IPL_SIMULATIONFLAGS_DIRECT;
            IPLSource source = nullptr;
            if (g_ipl.iplSourceCreate(s.simulator, &ss, &source) != IPL_STATUS_SUCCESS) continue;
            g_ipl.iplSourceAdd(source, s.simulator);
            s.sources[j.id] = source;
            changed = true;
        }
        if (changed) g_ipl.iplSimulatorCommit(s.simulator);
        constexpr IPLSimulationFlags flags = IPL_SIMULATIONFLAGS_DIRECT;
        IPLSimulationSharedInputs shared{};
        shared.listener = At(listener, meters);
        g_ipl.iplSimulatorSetSharedInputs(s.simulator, flags, &shared);
        for (const Job& j : jobs) {
            auto it = s.sources.find(j.id);
            if (j.beside || it == s.sources.end()) continue;
            IPLSimulationInputs in{};
            in.flags = flags;
            in.directFlags =
                IPLDirectSimulationFlags(IPL_DIRECTSIMULATIONFLAGS_OCCLUSION | IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION);
            in.source = At(j.pos, meters);
            in.occlusionType = IPL_OCCLUSIONTYPE_VOLUMETRIC;
            in.occlusionRadius = kRadius;
            in.numOcclusionSamples = kSamples;
            in.numTransmissionRays = kSurfaces;
            g_ipl.iplSourceSetInputs(it->second, flags, &in);
        }
        int64_t look_began = NowMs();
        g_ipl.iplSimulatorRunDirect(s.simulator);
        for (auto it = traced.begin(); it != traced.end();)
            it = std::any_of(jobs.begin(), jobs.end(), [&](const Job& j) { return j.id == it->first; }) ? std::next(it)
                                                                                                         : traced.erase(it);
        int64_t trace_began = NowMs();
        for (int known_too = 0; g_paths && known_too < 2; known_too++) {
            for (size_t k = 0; k < jobs.size() && NowMs() - trace_began < kTraceTime; k++) {
                const Job& j = jobs[(k + looks) % jobs.size()];
                auto it = s.sources.find(j.id);
                if (j.beside || it == s.sources.end()) continue;
                IPLSimulationOutputs out{};
                g_ipl.iplSourceGetOutputs(it->second, IPL_SIMULATIONFLAGS_DIRECT, &out);
                if (out.direct.occlusion > 0.98f) continue;
                if ((traced.find(j.id) != traced.end()) != (known_too != 0)) continue;
                Traced& t = traced[j.id];
                bounces::Vec ear{listener[0] * meters, listener[1] * meters, listener[2] * meters};
                bounces::Vec sound{j.pos[0] * meters, j.pos[1] * meters, j.pos[2] * meters};
                float moved = 0;
                for (size_t i = 0; i < 3; i++)
                    moved = std::max({moved, std::fabs(ear[i] - t.ear[i]), std::fabs(sound[i] - t.sound[i])});
                if (moved > kJump || t.doors != s.doors_built) t.lots = 0;
                if (moved > 0.01f) t.lots = std::min(t.lots, kLotsMoving - 1);
                for (int lot = t.lots ? 1 : kFirstLots; lot > 0; lot--) {
                    bounces::Bounced one = bounces::Trace(rays, ear, sound, kRadius, random);
                    t.lots = std::min(t.lots + 1, kLots);
                    float share = 1.0f / float(t.lots);
                    t.mean.Toward(one, share);
                }
                t.ear = ear;
                t.sound = sound;
                t.doors = s.doors_built;
            }
        }
        looks++;
        took_most = std::max(took_most, NowMs() - look_began);
        trace_most = std::max(trace_most, NowMs() - trace_began);
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const Job& j : jobs) {
            auto sound = g_sounds.find(j.id);
            if (sound == g_sounds.end()) continue;
            float* target = sound->second.target;
            for (Sound::Way& w : sound->second.ways) std::fill(w.gain, w.gain + 3, 0.0f);
            auto it = s.sources.find(j.id);
            if (j.beside || it == s.sources.end()) {
                std::fill(target, target + 3, 1.0f);
                continue;
            }
            IPLSimulationOutputs out{};
            g_ipl.iplSourceGetOutputs(it->second, flags, &out);
            float open = std::clamp(out.direct.occlusion, 0.0f, 1.0f);
            for (int b = 0; b < 3; b++)
                target[b] = open + (1 - open) * std::pow(std::clamp(out.direct.transmission[b], 0.0f, 1.0f), kThin);
            uint32_t* tally = target[1] < 0.5f ? heard_by : nullptr;
            if (tally) tally[1]++;
            auto t = traced.find(j.id);
            if (!g_paths || t == traced.end()) continue;
            const bounces::Bounced& mean = t->second.mean;
            float most = std::sqrt(std::max({mean.energy[0], mean.energy[1], mean.energy[2]}));
            if (most < kSilent) continue;
            // heard from the surfaces that bring most of it, each after the first by its longer way
            std::array<bounces::Arrival, bounces::kArrivals> arrivals;
            size_t n = bounces::Arrivals(mean, arrivals);
            float first = 1e30f;
            for (size_t k = 0; k < n; k++) first = std::min(first, arrivals[k].travelled);
            bool taken_way[kWays] = {};
            for (size_t k = 0; k < n; k++) {
                const bounces::Arrival& a = arrivals[k];
                int best = -1, rest = -1;
                float nearest = kSameWay, any = -2;
                for (int w = 0; w < kWays; w++) {
                    const Sound::Way& way = sound->second.ways[w];
                    if (taken_way[w]) continue;
                    float along = way.at[0] * a.from[0] + way.at[1] * a.from[1] + way.at[2] * a.from[2];
                    if (way.Lit() && along > nearest) nearest = along, best = w;
                    if (!way.Lit()) along = 2;  // a free one before a lit one of another direction
                    if (along > any) any = along, rest = w;
                }
                if (best < 0) best = rest;
                if (best < 0) break;
                taken_way[best] = true;
                Sound::Way& way = sound->second.ways[best];
                for (size_t b = 0; b < 3; b++) {
                    way.from[b] = a.from[b];
                    way.gain[b] = (1 - target[b]) * std::sqrt(a.energy[b]) * std::min(1.0f, kMostBounced / most);
                }
                way.later = std::clamp((a.travelled - first) / kSpeedOfSound, 0.0f, kWayLatest);
            }
            if (tally) tally[1]--, tally[0]++;
        }
        if (g_log && NowMs() - said >= g_log) {
            said = NowMs();
            uint32_t blocked = 0, n = 0;
            for (const auto& [id, sound] : g_sounds) blocked += sound.target[1] < 0.5f;
            LOGR("acoustics: listener %.2f %.2f %.2f, %zu sounds, %u behind walls; space at %.2f %.2f %.2f, axes %.3f %.3f "
                 "%.3f  %.3f %.3f %.3f  %.3f %.3f %.3f",
                 listener[0], listener[1], listener[2], g_sounds.size(), blocked, g_origin[0], g_origin[1], g_origin[2],
                 g_axes[0], g_axes[1], g_axes[2], g_axes[3], g_axes[4], g_axes[5], g_axes[6], g_axes[7], g_axes[8]);
            LOGR("acoustics: sounds behind walls heard off the level %u times, not %u; a look took %lld ms at most, %lld of it "
                 "the bounces", heard_by[0], heard_by[1], static_cast<long long>(took_most), static_cast<long long>(trace_most));
            took_most = trace_most = 0;
            std::fill(heard_by, heard_by + 2, 0u);
            for (const auto& [id, sound] : g_sounds) {
                if (n++ >= 8) break;
                LOGR("acoustics: sound %08X given %.2f %.2f %.2f, in the level %.2f %.2f %.2f, mid %.2f", id,
                     sound.raw[0], sound.raw[1], sound.raw[2], sound.pos[0], sound.pos[1], sound.pos[2],
                     sound.target[1]);
                for (const Sound::Way& w : sound.ways)
                    if (w.gain[1] > 0)
                        LOGR("acoustics:   off the level from %.2f %.2f %.2f, gains %.2f %.2f %.2f, %.0f ms after the first",
                             w.from[0], w.from[1], w.from[2], w.gain[0], w.gain[1], w.gain[2], w.later * 1000);
            }
        }
    }
}

// on the first need: the thread, which loads the library
void Start() {
    if (g_started) return;
    g_started = true;
    std::thread(Run).detach();
}

}  // namespace

void SetScene(Scene scene) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_state < 0) return;
    g_pending = std::move(scene);
    if (g_on) Start();
    g_wake.notify_one();
}

void SetSoundSpace(const float origin[3], const float axes[9]) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::memcpy(g_origin, origin, sizeof g_origin);
    std::memcpy(g_axes, axes, sizeof g_axes);
    // the listener goes with the space: given only with a sound, it stayed where the last one was heard while the
    // player walked on in silence, and the room was traced there (11 Nov 2026)
    ToLevel(g_listener_raw, g_listener);
}

void SetHearing(bool on, const float pos[3], const float front[3], const float top[3]) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_hearing = on;
    if (!on) return;
    std::memcpy(g_hearing_pose, pos, 3 * sizeof(float));
    std::memcpy(g_hearing_pose + 3, front, 3 * sizeof(float));
    std::memcpy(g_hearing_pose + 6, top, 3 * sizeof(float));
    std::memcpy(g_listener_raw, pos, sizeof g_listener_raw);
    ToLevel(g_listener_raw, g_listener);
}

bool Hearing(float pos[3], float front[3], float top[3]) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_hearing) return false;
    std::memcpy(pos, g_hearing_pose, 3 * sizeof(float));
    std::memcpy(front, g_hearing_pose + 3, 3 * sizeof(float));
    std::memcpy(top, g_hearing_pose + 6, 3 * sizeof(float));
    return true;
}

void Configure(bool on, float strength) {
    Env("XBE_ACOUSTICS", on);
    g_strength = std::clamp(strength, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (on != g_on) LOGR("acoustics: %s", on ? "on" : "off");
    g_on = on;
    if (on && g_pending) Start();
}

bool On() { return g_on; }

void SetHeadphones(bool on) {
    Env("XBE_HEADPHONES", on);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (on != g_headphones) LOGR("acoustics: headphones %s", on ? "on" : "off");
    g_headphones = on;
    SetForHeadphones(on);
    if (on && g_state >= 0) {
        Start();
        g_wake.notify_one();
    }
}

bool Headphones() { return g_headphones && g_hrtf.load() != nullptr; }

bool Ears(uint32_t sound, uint32_t image, const float d[3], const float* in, float* left, float* right, uint32_t frames) {
    IPLHRTF hrtf = g_hrtf;
    IPLContext context = g_context;
    if (!hrtf || !context || frames != kFrame) return false;
    std::lock_guard<std::mutex> lock(g_ears_mutex);
    int64_t now = NowMs();
    uint64_t id = uint64_t(sound) << 3 | (image & 7);
    Ear& ear = g_ears[id];
    if (!ear.effect) {
        IPLAudioSettings as{48000, IPLint32(kFrame)};
        IPLBinauralEffectSettings es{hrtf};
        if (g_ipl.iplBinauralEffectCreate(context, &as, &es, &ear.effect) != IPL_STATUS_SUCCESS) {
            g_ears.erase(id);
            return false;
        }
    } else if (now - ear.used > kEarRestMs) {
        g_ipl.iplBinauralEffectReset(ear.effect);
        ear.bass = Bass{};
    }
    ear.used = now;
    float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    IPLBinauralEffectParams params{};
    // Steam Audio looks down -z
    params.direction = length > 1e-5f ? IPLVector3{d[0] / length, d[1] / length, -d[2] / length} : IPLVector3{0, 0, -1};
    params.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
    params.spatialBlend = std::isfinite(length) ? std::clamp(length * float(g_scale) / kHeadNear, 0.0f, 1.0f) : 0.0f;
    params.hrtf = hrtf;
    float deep[kFrame], rest[kFrame];
    for (uint32_t i = 0; i < kFrame; i++) ear.bass.Split(in[i], deep[i], rest[i]);
    float* source = rest;
    float* ears[2] = {left, right};
    IPLAudioBuffer from{1, IPLint32(frames), &source};
    IPLAudioBuffer to{2, IPLint32(frames), ears};
    g_ipl.iplBinauralEffectApply(ear.effect, &params, &from, &to);
    for (uint32_t i = 0; i < kFrame; i++) {
        left[i] += deep[i];
        right[i] += deep[i];
    }
    if (now - g_ears_swept > kEarStaleMs) {
        g_ears_swept = now;
        for (auto it = g_ears.begin(); it != g_ears.end();) {
            if (now - it->second.used <= kEarStaleMs) {
                ++it;
                continue;
            }
            g_ipl.iplBinauralEffectRelease(&it->second.effect);
            it = g_ears.erase(it);
        }
    }
    return true;
}
bool Available() { return g_state >= 0; }

// on now: XBE_ACOUSTICS_ALTERNATE's half of its period, said when it turns
bool Heard(int64_t now) {
    if (int64_t set = g_alternate_set; set >= 0) g_alternate = set;
    if (g_alternate <= 0) return true;
    static int s_half = -1;
    int half = int(now / g_alternate % 2);
    if (half != s_half) LOGR("acoustics: %s (alternating)", half ? "off" : "on");
    s_half = half;
    return half == 0;
}

bool Gains(uint32_t id, const float pos[3], const float listener[3], float out[3]) {
    std::lock_guard<std::mutex> lock(g_mutex);  // every sound is kept track of, on or off, for Sources
    Sound& sound = g_sounds[id];
    // placed when it moves (a hundredth of a unit), then left where it was put
    if (!sound.placed || std::fabs(pos[0] - sound.raw[0]) + std::fabs(pos[1] - sound.raw[1]) +
                                 std::fabs(pos[2] - sound.raw[2]) > 0.01f) {
        std::memcpy(sound.raw, pos, sizeof sound.raw);
        ToLevel(pos, sound.pos);
        sound.pos[1] += g_raise;
        sound.placed = true;
    }
    std::memcpy(g_listener_raw, listener, sizeof g_listener_raw);
    ToLevel(listener, g_listener);
    sound.seen = NowMs();
    if (!sound.began) sound.began = sound.seen;
    if (!g_on || g_state < 0 || !g_scene) {
        std::fill(sound.heard, sound.heard + 3, 1.0f);  // switched back on, it eases in from whole
        return false;
    }
    // in the off half of an alternation the sound follows back to whole, as it follows the rays: the change is ramped,
    // and what it was given (Now()'s test sound included) is what it is heard at, not the last muffled value. The
    // strength is how much of the walls' loss, in dB, is heard: at 1 all of it, at 0.5 half as many dB
    float strength = Heard(sound.seen) ? float(g_strength) : 0.0f;
    for (int b = 0; b < 3; b++) {
        float kept = std::max(sound.target[b], kSilent);
        float want = kept <= kSilent && strength >= 1 ? 0.0f : std::pow(kept, strength);
        sound.heard[b] += (want - sound.heard[b]) * kFollow;
        out[b] = sound.heard[b];
    }
    return true;
}

void SetPaths(bool on) {
    Env("XBE_ACOUSTICS_PATHS", on);
    g_paths = on;
}

bool Ways(uint32_t id, Bounce out[kWays]) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_sounds.find(id);
    if (it == g_sounds.end() || !g_on || g_state < 0 || !g_scene) return false;
    Sound& sound = it->second;
    int64_t now = NowMs();
    float strength = Heard(now) ? float(g_strength) : 0.0f;
    // a sound just begun takes up its ways as fast as the walls take it: a shot is mostly over before it would follow
    float follow = now - sound.began < kYoung ? kFollow : kWayFollow;
    bool any = false;
    for (int w = 0; w < kWays; w++) {
        Sound::Way& way = sound.ways[w];
        bool brings = way.gain[0] > 0 || way.gain[1] > 0 || way.gain[2] > 0, lit = way.Lit();
        if (brings)
            for (int k = 0; k < 3; k++) way.at[k] = lit ? way.at[k] + (way.from[k] - way.at[k]) * follow : way.from[k];
        for (int b = 0; b < 3; b++) {
            float want = std::min(1.0f, 2 * strength) * way.gain[b];  // whole from half strength
            way.heard[b] += (want - way.heard[b]) * follow;
            if (way.heard[b] < 1e-4f) way.heard[b] = 0;
            out[w].gain[b] = way.heard[b];
        }
        any = any || way.Lit();
        out[w].later = way.later;
        // the level's direction taken back into the sounds' space
        for (int i = 0; i < 3; i++)
            out[w].toward[i] = way.at[0] * g_axes[i * 3] + way.at[1] * g_axes[i * 3 + 1] + way.at[2] * g_axes[i * 3 + 2];
    }
    return any;
}

void SetRoom(bool on, float level) {
    Env("XBE_ACOUSTICS_REVERB", on);
    g_room_level = std::clamp(level, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (on != g_room) LOGR("acoustics: the room's echo %s", on ? "on" : "off");
    g_room = on;
    g_wake.notify_one();
}

bool Room() { return g_room && g_on && g_room_effect.load() != nullptr; }

void SetDoors(const Door* doors, size_t n) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_doors.assign(doors, doors + (doors ? n : 0));
    ++g_doors_list;
    g_wake.notify_one();
}

std::vector<RecordedTail> g_recorded;  // under g_mutex

void SetRecordedTails(const RecordedTail* list, size_t n) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_recorded.assign(list, list + (list ? n : 0));
}

float RecordedBody(uint32_t key) {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const RecordedTail& t : g_recorded)
        if (t.key == key) return t.body;
    return -1.0f;
}

void SetTails(float kept) { g_tails = std::clamp(kept, 0.0f, 1.0f); }
float Tails() { return Room() ? g_tails.load() : 1.0f; }

Shelf g_room_shelf[2];  // the mixer's thread alone
Hall g_room_hall_mix;   // the mixer's thread alone
// The open air's echoes (Echoes), the mixer's thread alone: the sound sent, dulled, for two seconds back, and the taps
// in use, crossfaded over a block to the next set
struct EchoBus {
    std::vector<float> past = std::vector<float>(kEchoMax + kFrame, 0.0f);
    int w = 0;
    float dull = 0;
    Echoes now;
    uint32_t set = 0;
    void Reset() {
        std::fill(past.begin(), past.end(), 0.0f);
        dull = 0;
    }
    void Mix(const Echoes& e, const float r[3], int i, float& left, float& right) const {
        int n = int(past.size());
        for (int k = 0; k < e.n; k++) {
            float s = past[(w - e.delay[k] + i + n) % n] * e.gain[k];
            float p = std::clamp(e.dir[k][0] * r[0] + e.dir[k][1] * r[1] + e.dir[k][2] * r[2], -1.0f, 1.0f);
            left += s * std::sqrt(0.5f * (1 - p));
            right += s * std::sqrt(0.5f * (1 + p));
        }
    }
};
EchoBus g_room_echo_bus;

bool RoomAnswer(const float* send, const float front[3], const float top[3], float* left, float* right, uint32_t frames) {
    static float s_level = 0;   // the mixer's thread alone: the level the last block ended at
    static bool s_ran = false;  // the effect holds sound since its last reset
    IPLReflectionEffect effect = g_room_effect;
    IPLAmbisonicsDecodeEffect decode = g_room_decode;
    IPLSource source = g_room_source;
    IPLHRTF hrtf = g_hrtf;
    if (!effect || !decode || !source || !hrtf || frames != kFrame) return false;
    bool on = g_room && g_on && g_room_traced && Heard(NowMs());
    // the trace's fit is followed over a few blocks: it steps as the listener walks from one room into another
    static float s_fit = 0, s_hall = 0;
    float fit = g_room_fit, hall = g_room_hall;
    s_fit = s_level == 0 ? fit : s_fit + (fit - s_fit) * 0.05f;
    s_hall = s_level == 0 ? hall : s_hall + (hall - s_hall) * 0.05f;
    float want = on ? g_room_level.load() : 0.0f;
    if (want == 0 && s_level == 0) {
        if (s_ran) {  // switched off, or a new level: the next room starts without the last one's tail
            g_ipl.iplReflectionEffectReset(effect);
            g_ipl.iplAmbisonicsDecodeEffectReset(decode);
            g_room_shelf[0].Reset();
            g_room_shelf[1].Reset();
            g_room_hall_mix.Reset();
            g_room_echo_bus.Reset();
            s_ran = false;
        }
        return false;
    }
    // the listener's right, up and ahead in the level, from the sounds' space as the mixer has them
    float axes[9];
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        std::memcpy(axes, g_axes, sizeof axes);
    }
    float side[3] = {top[1] * front[2] - top[2] * front[1], top[2] * front[0] - top[0] * front[2],
                     top[0] * front[1] - top[1] * front[0]};
    float r[3], u[3], f[3];
    for (int i = 0; i < 3; i++) {
        r[i] = side[0] * axes[i] + side[1] * axes[3 + i] + side[2] * axes[6 + i];
        u[i] = top[0] * axes[i] + top[1] * axes[3 + i] + top[2] * axes[6 + i];
        f[i] = front[0] * axes[i] + front[1] * axes[3 + i] + front[2] * axes[6 + i];
    }
    IPLSimulationOutputs out{};
    g_ipl.iplSourceGetOutputs(source, IPL_SIMULATIONFLAGS_REFLECTIONS, &out);
    IPLReflectionEffectParams params = out.reflections;
    params.type = IPL_REFLECTIONEFFECTTYPE_HYBRID;
    params.numChannels = 4;
    params.irSize = kRoomIr;
    for (float& eq : params.eq) eq *= 1e-4f;  // Steam Audio's own reverb kept out: the hall is ours (Fit)
    static float ambi[4][kFrame], ears[2][kFrame], halls[2][kFrame], distant[2][kFrame];
    float* in_channels[1] = {const_cast<float*>(send)};
    float* ambi_channels[4] = {ambi[0], ambi[1], ambi[2], ambi[3]};
    float* ear_channels[2] = {ears[0], ears[1]};
    IPLAudioBuffer in{1, IPLint32(frames), in_channels};
    IPLAudioBuffer room{4, IPLint32(frames), ambi_channels};
    IPLAudioBuffer heard{2, IPLint32(frames), ear_channels};
    g_ipl.iplReflectionEffectApply(effect, &params, &in, &room, nullptr);
    // The trace is in the level's axes: W, then the sound's direction along -x, +y and -z (Ambisonics' left, up and
    // ahead as Steam Audio lays them). Turned to the listener's own left, up and ahead here, so the decoder needs no
    // orientation and a level of either handedness is heard the right way round
    for (uint32_t i = 0; i < frames; i++) {
        float d[3] = {-ambi[1][i], ambi[2][i], -ambi[3][i]};
        ambi[1][i] = -(d[0] * r[0] + d[1] * r[1] + d[2] * r[2]);
        ambi[2][i] = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
        ambi[3][i] = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
    }
    bool head = g_headphones;
    IPLAmbisonicsDecodeEffectParams dp{};
    dp.order = 1;
    dp.hrtf = hrtf;
    dp.orientation.right = {1, 0, 0};
    dp.orientation.up = {0, 1, 0};
    dp.orientation.ahead = {0, 0, -1};
    dp.binaural = head ? IPL_TRUE : IPL_FALSE;
    g_ipl.iplAmbisonicsDecodeEffectApply(decode, &dp, &room, &heard);
    if (head) {
        g_room_shelf[0].Run(ears[0], frames);
        g_room_shelf[1].Run(ears[1], frames);
    }
    g_room_hall_mix.Set(params.reverbTimes, g_room_least);
    g_room_hall_mix.Run(send, halls[0], halls[1], frames);
    // the open air's echoes: the sound into the bus, then each tap from where it comes, the last set faded out
    EchoBus& bus = g_room_echo_bus;
    Echoes last = bus.now;
    bool fade = false;
    if (uint32_t set = g_room_echoes_set; set != bus.set) {
        std::lock_guard<std::mutex> lock(g_mutex);
        bus.now = g_room_echoes;
        bus.set = set;
        fade = true;
    }
    {
        const float kDull = 1 - std::exp(-2 * 3.14159265f * kEchoDull / 48000);
        int n = int(bus.past.size());
        for (uint32_t i = 0; i < frames; i++) {
            bus.dull += kDull * (send[i] - bus.dull);
            bus.past[(bus.w + int(i)) % n] = bus.dull;
        }
        for (uint32_t i = 0; i < frames; i++) {
            float l = 0, rr = 0;
            bus.Mix(bus.now, r, int(i), l, rr);
            if (fade) {
                float t = float(i) / float(frames), ol = 0, orr = 0;
                bus.Mix(last, r, int(i), ol, orr);
                l = l * t + ol * (1 - t);
                rr = rr * t + orr * (1 - t);
            }
            distant[0][i] = l;
            distant[1][i] = rr;
        }
        bus.w = (bus.w + int(frames)) % n;
    }
    s_ran = true;
    float level = s_level, step = (want - s_level) / float(frames), scale = (head ? 1.0f : kRoomSpeakers) * s_fit;
    static double s_sent = 0, s_answered = 0;  // XBE_ACOUSTICS_LOG: what went in and what came back, squared and summed
    static uint32_t s_blocks = 0;
    for (uint32_t i = 0; i < frames; i++) {
        level += step;
        float l = (ears[0][i] * scale + halls[0][i] * s_hall + distant[0][i]) * level;
        float r = (ears[1][i] * scale + halls[1][i] * s_hall + distant[1][i]) * level;
        left[i] += l;
        right[i] += r;
        s_sent += double(send[i]) * send[i];
        s_answered += 0.5 * (double(l) * l + double(r) * r);
    }
    s_level = want;
    if (g_log && ++s_blocks >= uint32_t(g_log / 10)) {
        double n = double(s_blocks) * frames;
        LOGR("acoustics: the room: sent %.1f dB, answered %.1f dB an ear (level %.2f, reverb %.2f %.2f %.2f s)",
             10 * std::log10(s_sent / n + 1e-12), 10 * std::log10(s_answered / n + 1e-12), want,
             params.reverbTimes[0], params.reverbTimes[1], params.reverbTimes[2]);
        s_sent = s_answered = 0;
        s_blocks = 0;
    }
    return true;
}

struct VoiceAt {
    float at[3], within;
};
std::unordered_map<uint32_t, VoiceAt> g_voice_at;  // under g_mutex (PlaceVoice)

void Forget(uint32_t id) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_sounds.erase(id);
        g_voice_at.erase(id);
    }
    std::lock_guard<std::mutex> lock(g_ears_mutex);
    for (uint64_t image = 0; image <= kWays; image++) {
        auto ear = g_ears.find(uint64_t(id) << 3 | image);
        if (ear == g_ears.end()) continue;
        g_ipl.iplBinauralEffectRelease(&ear->second.effect);
        g_ears.erase(ear);
    }
}

float g_far_at[kFar][3] = {};  // under g_mutex, in the level (SetFar)
float g_far_open[kFar] = {};
int g_far_n = 0;
float g_far_reach = 1;

void SetFar(const float (*points)[3], const float* open, int n, float reach) {
    std::lock_guard<std::mutex> lock(g_mutex);
    n = points ? std::clamp(n, 0, kFar) : 0;
    if (n != g_far_n) LOGR("acoustics: a flat background stream is heard from %d far points", n);
    for (int k = 0; k < n; k++) {
        std::memcpy(g_far_at[k], points[k], sizeof g_far_at[k]);
        g_far_open[k] = open ? std::clamp(open[k], 0.0f, 1.0f) : 1.0f;
    }
    g_far_n = n;
    g_far_reach = std::max(reach, 1.0f);
}

int Far(float pos[kFar][3], float open[kFar], float& reach) {
    if (!g_on) return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int k = 0; k < g_far_n; k++) {
        // the level's point taken back into the sounds' space, as TestSound does
        float d[3] = {g_far_at[k][0] - g_origin[0], g_far_at[k][1] - g_origin[1], g_far_at[k][2] - g_origin[2]};
        for (int i = 0; i < 3; i++) pos[k][i] = d[0] * g_axes[i * 3] + d[1] * g_axes[i * 3 + 1] + d[2] * g_axes[i * 3 + 2];
        open[k] = g_far_open[k];
    }
    reach = g_far_reach;
    return g_far_n;
}

struct Relay {
    std::vector<uint32_t> keys;
    std::vector<std::array<float, 3>> points;  // in the level
    float within = 1;
    bool carries = false;
};
Relay g_relay[kRelays];  // under g_mutex (SetRelay)

void SetRelay(int group, const uint32_t* keys, size_t keys_n, const float (*points)[3], size_t n, float within, bool carries) {
    if (group < 0 || group >= kRelays) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    Relay& r = g_relay[group];
    if (!keys || !points) keys_n = n = 0;
    if ((n == 0) != r.points.empty()) LOGR("acoustics: relay %d heard from %zu places", group, n);
    r.keys.assign(keys, keys + keys_n);
    r.points.clear();
    for (size_t k = 0; k < n; k++) r.points.push_back({points[k][0], points[k][1], points[k][2]});
    r.within = std::max(within, 0.1f);
    r.carries = carries;
    for (int k = int(std::min<size_t>(n, kSpeakers)); k < kSpeakers; k++)
        g_sounds.erase(kSpeakerSound + uint32_t(group * kSpeakers + k));
}

void SetSpeakers(const uint32_t* keys, size_t keys_n, const float (*points)[3], size_t n, float within) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (n != g_relay[0].points.size()) LOGR("acoustics: announcements heard from %zu speakers", keys && points ? n : 0);
    }
    SetRelay(0, keys, keys_n, points, n, within, true);
}

int Announced(uint32_t key) {
    if (!g_on || !key) return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int g = 0; g < kRelays; g++)
        if (!g_relay[g].points.empty() && std::find(g_relay[g].keys.begin(), g_relay[g].keys.end(), key) != g_relay[g].keys.end())
            return g + 1;
    return 0;
}

int Speakers(int group, float pos[kSpeakers][3], float& within, bool& carries) {
    if (!g_on || group < 0 || group >= kRelays) return 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    const Relay& r = g_relay[group];
    // the nearest to the listener, by straight distance in the level, kept in a steady order
    std::vector<std::pair<float, size_t>> by;
    for (size_t k = 0; k < r.points.size(); k++) {
        float d[3] = {r.points[k][0] - g_listener[0], r.points[k][1] - g_listener[1], r.points[k][2] - g_listener[2]};
        by.push_back({d[0] * d[0] + d[1] * d[1] + d[2] * d[2], k});
    }
    std::sort(by.begin(), by.end());
    int n = int(std::min<size_t>(by.size(), kSpeakers));
    std::vector<size_t> chosen;
    for (int k = 0; k < n; k++) chosen.push_back(by[size_t(k)].second);
    std::sort(chosen.begin(), chosen.end());
    for (int k = 0; k < n; k++) {
        const float* at = r.points[chosen[size_t(k)]].data();
        // the level's point taken back into the sounds' space, as TestSound does
        float d[3] = {at[0] - g_origin[0], at[1] - g_origin[1], at[2] - g_origin[2]};
        for (int i = 0; i < 3; i++) pos[k][i] = d[0] * g_axes[i * 3] + d[1] * g_axes[i * 3 + 1] + d[2] * g_axes[i * 3 + 2];
    }
    within = r.within;
    carries = r.carries;
    return n;
}

void PlaceVoice(uint32_t voice, const float pos[3], float within) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!pos) {
        g_voice_at.erase(voice);
        return;
    }
    g_voice_at[voice] = {{pos[0], pos[1], pos[2]}, std::max(within, 0.1f)};
}

void ForgetPlaces() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_voice_at.clear();
}

bool VoicePlace(uint32_t voice, float pos[3], float& within) {
    if (!g_on) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_voice_at.find(voice);
    if (it == g_voice_at.end()) return false;
    // the level's point taken back into the sounds' space, as TestSound does
    const float* at = it->second.at;
    float d[3] = {at[0] - g_origin[0], at[1] - g_origin[1], at[2] - g_origin[2]};
    for (int i = 0; i < 3; i++) pos[i] = d[0] * g_axes[i * 3] + d[1] * g_axes[i * 3 + 1] + d[2] * g_axes[i * 3 + 2];
    within = it->second.within;
    return true;
}

void PlaceTestSound() {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int i = 0; i < 3; i++) g_test_at[i] = g_origin[i];
    g_test_at[1] -= g_raise;  // Gains raises it again: the sound sits at the eye
    g_test = true;
    g_sounds.erase(kTestSound);
    LOGR("acoustics: test sound at %.2f %.2f %.2f", g_test_at[0], g_test_at[1] + g_raise, g_test_at[2]);
}

void RemoveTestSound() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_test = false;
    g_sounds.erase(kTestSound);
}

bool TestSound(float pos[3]) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_test) return false;
    // the level's point taken back into the sounds' space: its axes are at right angles, so the turn is their transpose
    float d[3] = {g_test_at[0] - g_origin[0], g_test_at[1] - g_origin[1], g_test_at[2] - g_origin[2]};
    for (int i = 0; i < 3; i++) pos[i] = d[0] * g_axes[i * 3] + d[1] * g_axes[i * 3 + 1] + d[2] * g_axes[i * 3 + 2];
    return true;
}

void Alternate(float seconds) {
    g_alternate_set = int64_t(std::max(seconds, 0.0f) * 1000);
    LOGR("acoustics: alternating every %.1f s", seconds);
}

float Alternating() {
    int64_t set = g_alternate_set;
    return float(set >= 0 ? set : g_alternate) / 1000.0f;
}

Status Now() {
    Status st;
    st.loaded = g_state > 0;
    st.on = g_on;
    std::lock_guard<std::mutex> lock(g_mutex);
    st.level = g_scene;
    st.room = st.on && g_room && g_room_traced && g_room_effect.load() != nullptr;
    st.room_ms = g_room_ms;
    st.test_placed = g_test;
    st.heard = st.on && Heard(NowMs());
    int64_t now = NowMs();
    for (const auto& [id, sound] : g_sounds) {
        if (now - sound.seen > 200) continue;
        if (id == kTestSound) {
            st.test = sound.heard[1];
            st.test_way = sound.Bounced();
            continue;
        }
        st.sounds++;
        st.blocked += sound.target[1] < 0.5f;
        st.ways += sound.Bounced();
    }
    return st;
}

std::vector<Source> Sources() {
    std::vector<Source> out;
    std::lock_guard<std::mutex> lock(g_mutex);
    int64_t now = NowMs();
    bool on = g_on && g_state >= 0 && g_scene;
    for (auto it = g_sounds.begin(); it != g_sounds.end();) {
        const Sound& sound = it->second;
        if (now - sound.seen > kStaleMs && !g_started) {  // the thread lets go of stale sounds; until it runs, here
            it = g_sounds.erase(it);
            continue;
        }
        if (now - sound.seen <= 200) {
            Source src{};
            std::memcpy(src.pos, sound.pos, sizeof src.pos);
            float d[3] = {sound.pos[0] - g_listener[0], sound.pos[1] - g_listener[1], sound.pos[2] - g_listener[2]};
            src.beside = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) * g_meters < kNear;
            src.through = on ? sound.heard[1] : 1.0f;
            src.test = it->first == kTestSound;
            out.push_back(src);
        }
        ++it;
    }
    return out;
}

}  // namespace audio::acoustics
