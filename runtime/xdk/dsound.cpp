// DirectSound (XDK 4831, 5659 and 5849) on a host software mixer. Buffers and streams are read from guest memory as they play.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "audio/acoustics.h"
#include "audio/audio.h"
#include "audio/beds.h"
#include "audio/downmix.h"
#include "audio/sounds.h"
#include "xbe/xbe.h"
#include "xdk/dsound.h"
#include "xdk/hle.h"
#include "xdk/hrtf.h"
#include "xdk/dsp_image.h"
#include "xdk/layout.h"
#include "xdk/resampler.h"
#include "xdk/sound_capture.h"
#include "xdk/voice_envelope.h"
#include "xdk/voice_filter.h"
#include "xdk/voice_lfo.h"

using namespace kernel;

namespace kernel {
extern const xbe::Image* g_image;
}
namespace dispatch {
X86Func* Find(uint32_t guest);
}

// configs written before the SDK knew the name
#ifndef SYM_IDirectSound_SynchPlayback
#define SYM_IDirectSound_SynchPlayback FFFFFF00
#define HAS_IDirectSound_SynchPlayback 0
#endif
#ifndef SYM_IDirectSound_DownloadEffectsImage
#define SYM_IDirectSound_DownloadEffectsImage FFFFFF01
#define HAS_IDirectSound_DownloadEffectsImage 0
#endif
#ifndef SYM_IDirectSound_GetEffectData
#define SYM_IDirectSound_GetEffectData FFFFFF02
#define HAS_IDirectSound_GetEffectData 0
#endif
#ifndef SYM_IDirectSound_CommitEffectData
#define SYM_IDirectSound_CommitEffectData FFFFFF03
#define HAS_IDirectSound_CommitEffectData 0
#endif
#ifndef SYM_IDirectSound_GetOutputLevels
#define SYM_IDirectSound_GetOutputLevels FFFFFF04
#define HAS_IDirectSound_GetOutputLevels 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetPlayRegion
#define SYM_IDirectSoundBuffer_SetPlayRegion FFFFFF05
#define HAS_IDirectSoundBuffer_SetPlayRegion 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetAllParameters
#define SYM_IDirectSoundBuffer_SetAllParameters FFFFFF06
#define HAS_IDirectSoundBuffer_SetAllParameters 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetFormat
#define SYM_IDirectSoundBuffer_SetFormat FFFFFF07
#define HAS_IDirectSoundBuffer_SetFormat 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetOutputBuffer
#define SYM_IDirectSoundBuffer_SetOutputBuffer FFFFFF08
#define HAS_IDirectSoundBuffer_SetOutputBuffer 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetRolloffCurve
#define SYM_IDirectSoundBuffer_SetRolloffCurve FFFFFF09
#define HAS_IDirectSoundBuffer_SetRolloffCurve 0
#endif
#ifndef SYM_IDirectSoundBuffer_StopEx
#define SYM_IDirectSoundBuffer_StopEx FFFFFF0A
#define HAS_IDirectSoundBuffer_StopEx 0
#endif
#ifndef SYM_DirectSoundUseLightHRTF
#define SYM_DirectSoundUseLightHRTF FFFFFF0B
#define HAS_DirectSoundUseLightHRTF 0
#endif
#ifndef SYM_IDirectSoundStream_SetEG
#define SYM_IDirectSoundStream_SetEG FFFFFF0C
#define HAS_IDirectSoundStream_SetEG 0
#endif
#ifndef SYM_IDirectSoundBuffer_Pause
#define SYM_IDirectSoundBuffer_Pause FFFFFF0D
#define HAS_IDirectSoundBuffer_Pause 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetEG
#define SYM_IDirectSoundBuffer_SetEG FFFFFF0E
#define HAS_IDirectSoundBuffer_SetEG 0
#endif
#ifndef SYM_IDirectSound_CreateSoundStream
#define SYM_IDirectSound_CreateSoundStream FFFFFF0F
#define HAS_IDirectSound_CreateSoundStream 0
#endif
#ifndef SYM_CDirectSoundStream_PauseEx
#define SYM_CDirectSoundStream_PauseEx FFFFFF10
#define HAS_CDirectSoundStream_PauseEx 0
#endif
#ifndef SYM_CDirectSoundStream_SetRolloffFactor
#define SYM_CDirectSoundStream_SetRolloffFactor FFFFFF11
#define HAS_CDirectSoundStream_SetRolloffFactor 0
#endif
#ifndef SYM_IDirectSound_GetCaps
#define SYM_IDirectSound_GetCaps FFFFFF12
#define HAS_IDirectSound_GetCaps 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetMode
#define SYM_IDirectSoundBuffer_SetMode FFFFFF13
#define HAS_IDirectSoundBuffer_SetMode 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetDopplerFactor
#define SYM_IDirectSoundBuffer_SetDopplerFactor FFFFFF14
#define HAS_IDirectSoundBuffer_SetDopplerFactor 0
#endif
#ifndef SYM_IDirectSoundBuffer_AddRef
#define SYM_IDirectSoundBuffer_AddRef FFFFFF15
#define HAS_IDirectSoundBuffer_AddRef 0
#endif
#ifndef SYM_IDirectSoundBuffer_GetVoiceProperties
#define SYM_IDirectSoundBuffer_GetVoiceProperties FFFFFF16
#define HAS_IDirectSoundBuffer_GetVoiceProperties 0
#endif
#ifndef SYM_IDirectSoundBuffer_Set3DVoiceData
#define SYM_IDirectSoundBuffer_Set3DVoiceData FFFFFF17
#define HAS_IDirectSoundBuffer_Set3DVoiceData 0
#endif
#ifndef SYM_IDirectSoundBuffer_Use3DVoiceData
#define SYM_IDirectSoundBuffer_Use3DVoiceData FFFFFF18
#define HAS_IDirectSoundBuffer_Use3DVoiceData 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetPitch
#define SYM_IDirectSoundBuffer_SetPitch FFFFFF19
#define HAS_IDirectSoundBuffer_SetPitch 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetLFO
#define SYM_IDirectSoundBuffer_SetLFO FFFFFF1A
#define HAS_IDirectSoundBuffer_SetLFO 0
#endif
#ifndef SYM_CDirectSoundStream_GetVoiceProperties
#define SYM_CDirectSoundStream_GetVoiceProperties FFFFFF1B
#define HAS_CDirectSoundStream_GetVoiceProperties 0
#endif
#ifndef SYM_CDirectSoundStream_Set3DVoiceData
#define SYM_CDirectSoundStream_Set3DVoiceData FFFFFF1C
#define HAS_CDirectSoundStream_Set3DVoiceData 0
#endif
#ifndef SYM_CDirectSoundStream_Use3DVoiceData
#define SYM_CDirectSoundStream_Use3DVoiceData FFFFFF1D
#define HAS_CDirectSoundStream_Use3DVoiceData 0
#endif
#ifndef SYM_CDirectSoundStream_SetPitch
#define SYM_CDirectSoundStream_SetPitch FFFFFF1E
#define HAS_CDirectSoundStream_SetPitch 0
#endif
#ifndef SYM_CDirectSoundStream_SetLFO
#define SYM_CDirectSoundStream_SetLFO FFFFFF1F
#define HAS_CDirectSoundStream_SetLFO 0
#endif
#ifndef SYM_CDirectSoundStream_SetOutputBuffer
#define SYM_CDirectSoundStream_SetOutputBuffer FFFFFF20
#define HAS_CDirectSoundStream_SetOutputBuffer 0
#endif
#ifndef SYM_IDirectSound_SetAllParameters
#define SYM_IDirectSound_SetAllParameters FFFFFF21
#define HAS_IDirectSound_SetAllParameters 0
#endif
#ifndef SYM_DirectSoundGetSampleTime
#define SYM_DirectSoundGetSampleTime FFFFFF22
#define HAS_DirectSoundGetSampleTime 0
#endif
#ifndef SYM_CDirectSoundStream_SetMode
#define SYM_CDirectSoundStream_SetMode FFFFFF23
#define HAS_CDirectSoundStream_SetMode 0
#endif
#ifndef SYM_CDirectSoundStream_SetConeAngles
#define SYM_CDirectSoundStream_SetConeAngles FFFFFF24
#define HAS_CDirectSoundStream_SetConeAngles 0
#endif
#ifndef SYM_CDirectSoundStream_SetConeOrientation
#define SYM_CDirectSoundStream_SetConeOrientation FFFFFF25
#define HAS_CDirectSoundStream_SetConeOrientation 0
#endif
#ifndef SYM_CDirectSoundStream_SetConeOutsideVolume
#define SYM_CDirectSoundStream_SetConeOutsideVolume FFFFFF26
#define HAS_CDirectSoundStream_SetConeOutsideVolume 0
#endif
#ifndef SYM_XGetAudioFlags
#define SYM_XGetAudioFlags FFFFFF27
#define HAS_XGetAudioFlags 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetConeAngles
#define SYM_IDirectSoundBuffer_SetConeAngles FFFFFF28
#define HAS_IDirectSoundBuffer_SetConeAngles 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetConeOrientation
#define SYM_IDirectSoundBuffer_SetConeOrientation FFFFFF29
#define HAS_IDirectSoundBuffer_SetConeOrientation 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetConeOutsideVolume
#define SYM_IDirectSoundBuffer_SetConeOutsideVolume FFFFFF2A
#define HAS_IDirectSoundBuffer_SetConeOutsideVolume 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetDistanceFactor
#define SYM_IDirectSoundBuffer_SetDistanceFactor FFFFFF2B
#define HAS_IDirectSoundBuffer_SetDistanceFactor 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetRolloffFactor
#define SYM_IDirectSoundBuffer_SetRolloffFactor FFFFFF2C
#define HAS_IDirectSoundBuffer_SetRolloffFactor 0
#endif
#ifndef SYM_XAudioSetEffectData
#define SYM_XAudioSetEffectData FFFFFF2D
#define HAS_XAudioSetEffectData 0
#endif

namespace {

constexpr hle::Va kStreamVtable = SYM(DSound_StreamVtable);  // CDirectSoundStream XMediaObject vtable
constexpr hle::Va kStreamVtable2 = SYM(DSound_StreamVtable2);
constexpr uint32_t kPacketPending = 0x8000000A, kFlushed = 0x80004004;  // E_PENDING, E_ABORT

struct Packet {
    uint32_t data, size, completed_ptr, status_ptr, context;
};

// DSMIXBIN numbers the host mixes by name
enum MixBin : uint32_t {
    kFrontLeft,
    kFrontRight,
    kCentre,
    kSub,
    kBackLeft,
    kBackRight,
    kCrosstalkFrontLeft,
    kCrosstalkFrontRight,
    kCrosstalkBackLeft,
    kCrosstalkBackRight,
    kFirstSend,  // effect sends from here up
    kSubmix = 31,  // where the sounds sent into a mix in buffer meet
};
constexpr uint32_t kI3dl2 = kFirstSend;  // the I3DL2 reverb's send
constexpr uint32_t kBins = dsp::kBins;
static_assert(kBins == dsound::kMixBins);
constexpr uint32_t kFrame = dsp::kFrame;  // the voice processor's too: a change is spread over one
constexpr uint32_t kInvalidCall = 0x88780032u;  // DSERR_INVALIDCALL
constexpr uint32_t kFail = 0x80004005u;         // E_FAIL
constexpr uint32_t kEarsFlags = 0x200010;  // DSBCAPS_CTRL3D, or XACT's flag for a sound it places itself
constexpr uint32_t kDataFlags = 0x400010;  // DSBCAPS_CTRL3D, or XACT's flag for one whose voice data it sets
constexpr uint32_t kMaxChannels = 8;
// rows of a voice's mix: its channels, then a 3D voice's two ears and its sound through the room filter
constexpr uint32_t kLeftEar = kMaxChannels;
constexpr uint32_t kRightEar = kMaxChannels + 1;
constexpr uint32_t kRoom = kMaxChannels + 2;
constexpr uint32_t kRows = kMaxChannels + 3;
constexpr uint32_t kEarLength = dsound::EarFilter::kReach;

// gain of each row on each mix bin
struct Gains {
    float bin[kRows][kBins];
    uint32_t used[kRows];  // a bit for each bin with a level
};

// a setting as the title last made it, so a capture can start with everything set before it
struct Setting {
    dsound::Call call;
    uint32_t part;  // of the setting, as some calls change only some mix bins or fields
};

// DS3DVOICEDATA: what 3D does to a sound, worked out here or by the title itself (XACT)
struct VoiceData {
    uint32_t fields = 0;  // the ones the title's call names
    // mB
    int32_t distance = 0;     // every bin
    int32_t cone = 0;         // as well
    int32_t front = 0;        // crosstalk front pair and centre
    int32_t back = 0;         // crosstalk back pair
    int32_t front_share = 0;  // what the centre leaves the front pair
    int32_t centre = 0;       // and what it takes
    int32_t direct = 0;       // crosstalk and centre bins
    int32_t room = 0;         // I3DL2 send
    int32_t pitch = 0;           // 1/4096 octaves
    float azimuth = 0;           // degrees, plus to the right
    float elevation = 0;
    uint32_t direct_filter = 0;  // one pole coefficients, RouteOf3d has each one's slots
    uint32_t room_filter = 0;
};
static_assert(sizeof(VoiceData) == 14 * 4);

// what voices.txt last said of a sound, a new line follows when any of it changes
struct Shown {
    std::string_view state;
    uint32_t packet = 0;
    uint32_t stage = 0;
    VoiceData data3d;
};

// A mono 3D sound's other hearings, off the level's surfaces (audio/acoustics.h, Ways): the sound's last kPast samples,
// and of each way the last block's level in each band, the two low passes that split the sound into them and how many
// samples late it is
constexpr uint32_t kPast = 4096;
struct Detour {
    struct Side {
        float band[3] = {0, 0, 0};
        float split[2] = {};
        float later = 0;
        bool Lit() const { return band[0] != 0 || band[1] != 0 || band[2] != 0; }
    } sides[audio::acoustics::kWays];
    std::vector<float> past;
    uint32_t at = 0, block = 0;  // where the next block goes, and the block last kept
    bool Lit() const { return std::any_of(std::begin(sides), std::end(sides), [](const Side& s) { return s.Lit(); }); }
    float Low() const {  // what the ways together bring of the low band
        float sum = 0;
        for (const Side& s : sides) sum += s.band[0] * s.band[0];
        return std::sqrt(sum);
    }
};

// A sound heard through the level (audio/acoustics.h). The acoustics take kBlock samples at once, so what the mixer's
// steps make of a sound is gathered here and finished after them (FinishHeard)
constexpr uint32_t kBlock = 480;
static_assert(kBlock % kFrame == 0);
struct HeldLane {
    uint32_t at;  // the step's first sample in the block
    uint32_t row, bin;
    float gain, step;
};
struct Heard {
    // from one block to the next
    bool fresh = true;           // a new sound: it starts at the level's gains, not the last one's
    bool walls = false;          // the last block was filtered
    float band[3] = {1, 1, 1};   // its low, middle and high gains
    float split[4] = {};         // the low passes that make the bands, and the deep part's level (Muffled)
    bool head = false;           // its ears came from the head's filter (Ears)
    Detour way;
    float send = 0;      // its level to the room round the listener (Room)
    float envelope = 0;  // the volume envelope's level at the last step's end
    float body = -1;     // seconds of it before the echo recorded into it, none known under 0 (SetRecordedTails)
    uint32_t key = 0;    // SampleKey, at its last Play
    // this block
    enum class Goes { Bins, Place, Relay, Far };  // where it is played: as the title asked, or from places in the level
    Goes goes = Goes::Bins;
    uint32_t block = 0;  // the block it was last heard in
    uint32_t got = 0;    // samples so far
    int relay = 0;
    float pos[3] = {}, within = 1;  // Goes::Place
    bool placed = false;            // a 3D sound with a place
    bool through = false, filter = false, wants_head = false, has_way = false, detour = false;
    bool held = false;  // its ears are mixed after the block
    float to[3] = {1, 1, 1}, step[3] = {};
    audio::acoustics::Bounce ways[audio::acoustics::kWays] = {};
    float spare = 1;  // what the ways leave of the low band (Muffled)
    float kept = 1;
    float d[3] = {};              // from the listener, in the listener's own space: right, up, ahead
    float att = 1, front = 1;     // its distance's level, and the share of that its ears play
    std::vector<float> dry, sound;  // before and after the walls, without the envelope
    std::vector<float> envelopes;
    std::vector<float> ears[2];
    std::vector<HeldLane> lanes;
};

struct Voice {
    uint32_t obj = 0;
    bool stream = false;
    int refs = 1;
    // format
    uint16_t tag = 1, channels = 1, bits = 16, align = 2;
    uint32_t rate = 48000;
    // buffer
    // play region in bytes from data, loop region in bytes from the play region
    uint32_t data = 0, bytes = 0, loop_start = 0, loop_len = 0, play_start = 0, play_len = 0;
    uint32_t owned = 0;  // memory the library made for the buffer
    std::shared_ptr<const audio::sounds::Sample> host;  // a game's own sound (audio/sounds.h): read from it, not from data
    float host_gain = 1;                                // what its volume has over full
    uint32_t host_unsaid = 0;                           // a loop's blocks since sounds::Move last spoke for it
    bool playing = false, looping = false, paused = false;
    bool sync = false;  // held until IDirectSound_SynchPlayback
    bool mix_in = false;  // DSBCAPS_MIXIN: plays the sounds sent into it
    uint32_t effect_bin = 0;  // DSBCAPS_FXIN: plays this bin as the effects left it, 0 for none
    uint32_t output = 0;  // the mix in buffer this sound is sent into
    bool active = false, ending = false;  // stream: took a packet since it went quiet, quiet again once they run out
    bool stay_silent = false;             // stream: after the release of FlushEx, until its next flush
    bool released = false;                // stream: that release is over
    bool stopped = false;                 // stream: dsound::StopStream, until its next flush
    bool leaving = false;                 // stopped or run out, the chip lets go of it with its next frame
    bool faded = false;                   // stream: its packets ran out in a fade, the next one starts it anew
    bool (*muted)() = nullptr;            // stream: dsound::MuteStream
    double pos = 0;  // frames
    int32_t pitch = 0;  // 1/4096 octaves from 48 kHz
    // stream
    uint32_t max_packets = 1, callback = 0, context = 0;
    std::deque<Packet> packets;
    int32_t volume_mb = 0, headroom_mb = 0;
    VoiceData data3d;
    bool has_data = false;  // without it the angles alone count
    bool use_data = false;  // off it leaves the levels and the pitch alone
    uint32_t ear_filter[2] = {};  // SetFilter's direct and room filter, for ears without data in use
    uint8_t nbins = 0, bin[8] = {};
    int32_t bin_mb[32] = {};  // by mix bin
    // DSI3DL2BUFFER: direct and room levels in mB with their HF levels, the room level's rolloff
    int32_t direct_mb = 0;
    int32_t direct_hf = 0;
    int32_t room_mb = 0;
    int32_t room_hf = 0;
    float room_rolloff = 0;
    dsound::OnePole direct_filter, room_filter;
    std::vector<float> curve;  // rolloff
    bool ears = false;      // one of the chip's 3D voices: its first four slots are its HRTF ears
    bool deferred = false;  // DSBCAPS_LOCDEFER: holds voices of the chip from Play until it has stopped
    int32_t plain_voices = 0;
    int32_t ear_voices = 0;
    bool is3d = false;
    uint32_t mode = 0;    // DS3DMODE: 1 head relative, 2 disabled
    bool changed = true;  // a 3D setting of its own waits to be worked out
    bool moved = true;    // so does its place, by its own position or the listener's
    float away[3] = {};   // its place seen from the listener
    float p[3] = {}, min_dist = 1, max_dist = 1e9f;
    bool mute_past_max = false;
    float velocity[3] = {};
    float distance_factor = 1, rolloff_factor = 1, doppler_factor = 1;
    float cone[3] = {0, 0, 1};
    uint32_t cone_inner = 360, cone_outer = 360;  // degrees
    int32_t cone_mb = 0;                          // past the outer angle
    bool filtered = false, equalized = false;
    dsound::LowPass filter[kMaxChannels];
    dsound::Equalizer equalizer[kMaxChannels];
    dsound::Envelope envelope;
    dsound::Lfo lfo[2];  // the second moves the pitch alone
    Gains gain = {};  // the last frame's, the next one glides from them
    double speed = 0;  // as well, in frames a sample
    // each channel's last samples up to the one at pos, once it is read
    float recent[kMaxChannels][dsound::Resampler::kPoints] = {};
    bool has_read = false;
    // a 3D voice's HRTF rows, left and right ear, and its recent samples, kept twice to be read in one piece
    const uint8_t* ear_row[2] = {};
    float ear[kEarLength * 2] = {};
    uint32_t ear_pos = 0;
    // ADPCM block cache: the block read last and the one read before it, a frame between two blocks reads both
    int64_t block[2] = {-1, -1};
    uint8_t last = 0;  // decoded[last] holds block[last]
    int16_t decoded[2][65 * 8];
    std::vector<Setting> settings;
    Shown shown;
    bool called = true;   // by the title, since its last line
    bool started = false;  // and its samples are not saved yet
    std::string file;      // a stream's samples
    Heard heard;
};

// a packet that is over and the title has yet to hear of
struct Done {
    uint32_t voice, callback, context;
    Packet packet;
    uint32_t status;
};

std::recursive_mutex g_lock;
std::map<uint32_t, Voice> g_voices;
// where the sounds are heard from: the title's listener, or where the game moved the hearing (acoustics::SetHearing)
float g_listener[3] = {}, g_front[3] = {0, 0, 1}, g_top[3] = {0, 1, 0};
float g_ds_listener[3] = {}, g_ds_front[3] = {0, 0, 1}, g_ds_top[3] = {0, 1, 0};  // the title's
bool g_hearing_moved = false;
float g_right[3] = {1, 0, 0};  // from the two above
float g_velocity[3] = {};
float g_distance_factor = 1, g_rolloff_factor = 1, g_doppler_factor = 1;
float g_room_rolloff = 0, g_hf_reference = 5000;  // DSI3DL2LISTENER, the library's defaults
float g_reverb[12] = {};  // all of it, for the reverb effect
bool g_reverb_waits = false;
float g_room_pace = 0;  // SetRoomPace's
// the room the reverb has, times in steps of kFrame samples
struct {
    float room[12] = {};
    bool again = false;  // the title sent the same one again
    bool twice = false;  // it sent two in one step
    double now = 0;
    double sent = -1;  // the last time it sent one
    double due = 0;   // the next time the reverb takes it
} g_taken;
bool g_listener_waits = false;  // for its commit
bool g_headphones = false;  // the title's choice
dsound::HrtfTables g_hrtf;
bool g_light_hrtf = HAS_DirectSoundUseLightHRTF;  // until the title asks for the full one
bool g_centre_shares = true;  // a 3D sound's front goes to the centre bin too
// Told in DirectSoundDoWork on the title's thread, as the XDK does it, so nothing changes beside the title's own stream
// code. A stream flushed or released tells its own at once, before it is gone.
std::deque<Done> g_done;
thread_local std::vector<Done> t_flushed;  // told by the STREAM call that flushed them, once g_lock is let go
bool g_started = false;
uint32_t g_ds = 0;
dsound::MixHook g_mix_hook = nullptr;
bool g_own_effects = false;  // SetMixHook's effects
// IDirectSound_SetMixBinHeadroom: the voice processor halves a bin per step, 1 for every bin but the last by default
uint8_t g_bin_headroom[kBins] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0};
struct Segment {
    uint32_t at;
    uint32_t bytes;
};
std::vector<Segment> g_effect_states;  // each effect's state segment of the downloaded image

// sound capture
std::vector<Setting> g_settings;  // the device's
struct {
    std::vector<uint8_t> bytes;
    uint32_t table = 0;
    int32_t reverb = -1;
} g_effects_image;
bool g_remixing = false;  // a capture plays instead of a title: no guest allocators, no callbacks
bool g_remix_surround = false;

bool IsSurround() { return g_remixing ? g_remix_surround : audio::IsSurround(); }

Voice* Find(uint32_t obj) {
    auto it = g_voices.find(obj);
    return it == g_voices.end() ? nullptr : &it->second;
}

// paused and starved sounds as well
bool IsStarted(const Voice& v) { return v.playing || v.active; }

bool HasSounds(const Voice& group) {
    for (const auto& [obj, v] : g_voices) {
        if (v.output == group.obj && IsStarted(v)) return true;
    }
    return false;
}

void ForgetBlocks(Voice& v) {
    v.block[0] = -1;
    v.block[1] = -1;
}

void ClearFilters(Voice& v) {
    for (dsound::LowPass& f : v.filter) f.Clear();
    for (dsound::Equalizer& e : v.equalizer) e.Clear();
    v.direct_filter = v.room_filter = {};
    std::fill(std::begin(v.ear), std::end(v.ear), 0.0f);
}

void SettleFilters(Voice& v) {
    for (dsound::LowPass& f : v.filter) f.Settle();
    for (dsound::Equalizer& e : v.equalizer) e.Settle();
}

// levels in mB, cut to whole ones where the library cuts them
constexpr int32_t kSilent = -10000;

int32_t ClampLevel(int32_t mb) { return std::clamp(mb, kSilent, 0); }

// silent for NaN and infinity
int32_t WholeLevel(double mb) { return mb > kSilent && mb < 1e6 ? int32_t(mb) : kSilent; }

int32_t LevelOf(float gain, float scale = 2000) { return gain >= 1 ? 0 : WholeLevel(scale * std::log10(double(gain))); }

// the gain of a slot. Its register counts down in 1/64 dB, the chip bends to silence at the end
float SlotGain(int32_t mb, float wave_db) {
    static const dsound::GainTable table;
    if (mb > 0) return XDK_MixBins_Mask ? 1.0f : 0.0f;  // later libraries let it wrap round to silence
    float down = float(uint32_t(-mb) * 64 / 100) / 64;
    if (down >= table.kEnd) return 0;
    return table.At(std::max(down + wave_db, 0.0f));
}

uint32_t FramesOf(const Voice& v, uint32_t bytes) {
    if (v.tag == 0x69) return bytes / (36u * v.channels) * 64;  // WAVE_FORMAT_XBOX_ADPCM
    return bytes / std::max<uint32_t>(v.align, 1);
}
uint32_t BytesOf(const Voice& v, uint32_t frames) {
    if (v.tag == 0x69) return frames / 64 * 36 * v.channels;
    return frames * v.align;
}

const int kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
const int kStep[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
                       31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
                       130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
                       544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
                       2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
                       9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

// one 36 byte per channel IMA block, the voice plays 64 of its 65 frames
void DecodeBlock(const uint8_t* b, int ch, int16_t* out) {
    for (int c = 0; c < ch; c++) {
        int pred = int16_t(b[c * 4] | b[c * 4 + 1] << 8), idx = std::min<int>(b[c * 4 + 2], 88);
        out[c] = int16_t(pred);
        const uint8_t* d = b + ch * 4;
        for (int k = 0; k < 8; k++)
            for (int j = 0; j < 8; j++) {
                int n = (d[(k * ch + c) * 4 + j / 2] >> ((j & 1) * 4)) & 15;
                int step = kStep[idx], diff = step >> 3;
                if (n & 1) diff += step >> 2;
                if (n & 2) diff += step >> 1;
                if (n & 4) diff += step;
                pred = std::clamp(n & 8 ? pred - diff : pred + diff, -32768, 32767);
                idx = std::clamp(idx + kIndex[n], 0, 88);
                out[(1 + k * 8 + j) * ch + c] = int16_t(pred);
            }
    }
}

// the decoded ADPCM block at guest address at, decoded once while it stays in the cache
const int16_t* DecodedBlock(Voice& v, int64_t at) {
    for (uint8_t k = 0; k < 2; k++) {
        if (v.block[k] != at) continue;
        v.last = k;
        return v.decoded[k];
    }
    uint8_t k = v.last ^ 1;  // the slot not read last
    DecodeBlock(static_cast<const uint8_t*>(HostPtr(uint32_t(at))), std::min<int>(v.channels, 8), v.decoded[k]);
    v.block[k] = at;
    v.last = k;
    return v.decoded[k];
}

// sample of channel c at frame f of memory starting at data
float Sample(Voice& v, uint32_t data, uint32_t f, int c) {
    if (v.host) return f < v.host->pcm.size() ? v.host->pcm[f] / 32768.0f * v.host_gain : 0.0f;
    c = std::min<int>(c, v.channels - 1);
    const uint8_t* p = static_cast<const uint8_t*>(HostPtr(data));
    if (v.tag == 0x69) {
        int64_t at = int64_t(data) + int64_t(f / 64) * 36 * v.channels;
        return DecodedBlock(v, at)[(f % 64) * v.channels + c] / 32768.0f;
    }
    if (v.bits == 8) return (p[f * v.align + c] - 128) / 128.0f;
    int16_t s;
    std::memcpy(&s, p + f * v.align + c * 2, 2);
    return s / 32768.0f;
}

void Complete(const Voice& v, const Packet& pk, uint32_t status) {
    if (!g_remixing) g_done.push_back({v.obj, v.callback, v.context, pk, status});
}

// a mix in buffer plays while a sound is in it
bool IsOn(const Voice& buffer) { return buffer.playing && (!buffer.mix_in || HasSounds(buffer)); }

// The library gives every hardware voice (two channels) a run of n / voices slots. A stereo voice plays its left
// channel on even slots and its right on odd ones.
uint32_t ChannelOfSlot(const Voice& v, uint32_t voice, uint32_t slot) {
    uint32_t voice_channels = std::min<uint32_t>(v.channels - voice * 2, 2);
    return voice * 2 + slot % voice_channels;
}

// the voice's mix bins, speakers when the title gave none
std::span<const uint8_t> BinsOf(const Voice& v) {
    static constexpr uint8_t kSix[6] = {0, 1, 2, 3, 4, 5};
    static constexpr uint8_t kFour[4] = {0, 1, 4, 5};
    if (v.nbins) return {v.bin, v.nbins};
    if (v.channels > 4) return kSix;
    if (v.channels > 2) return kFour;
    if (v.channels == 1 && XDK_MixBins_Mask) return kSix;
    return std::span(kSix).first(2);
}

// How a voice sounds in this block. The levels have no left/right term: a 3D voice's two ears differ by their HRTF
// filters, and on a stereo console the back crosstalk pair is silent.
struct Place : VoiceData {
    bool on = false;
    float wave_db = 0;  // what the LFO takes off every slot
    float envelope = 1;
    const uint8_t* ear_row[2] = {};  // HRTF rows, left and right ear
};

bool CentreIsFifth(const Voice& v) { return v.nbins >= 5 && v.bin[4] == kCentre; }

// the 3D part of a slot's level
int32_t BinLevel(const Voice& v, const Place& at, uint32_t bin) {
    switch (bin) {
    case kCentre:
        if (XDK_Centre_Share == 0 || (XDK_Centre_Share < 3 && !CentreIsFifth(v))) return at.distance;
        return ClampLevel(at.distance + at.direct + at.front + at.centre);
    case kCrosstalkFrontLeft:
    case kCrosstalkFrontRight: return ClampLevel(at.distance + at.direct + at.front + at.front_share);
    case kCrosstalkBackLeft:
    case kCrosstalkBackRight: return ClampLevel(at.distance + at.direct + at.back);
    case kI3dl2: return ClampLevel(at.distance + at.room);
    default: return at.distance;
    }
}

// the row a slot plays and the bin it plays on
struct Route {
    uint32_t row;
    uint32_t bin;
};

// The chip plays a 3D voice's first channel alone. The first four slots are the ears, on these bins whatever the title
// listed, the others the sound itself. Slots 5 and 7 get the room filter and the rest the direct one, so the usual
// reverb send in slot 4 is as bright as the sound.
Route RouteOf3d(uint32_t slot, uint32_t bin) {
    static constexpr Route kEars[4] = {
        {kLeftEar, kCrosstalkFrontLeft},
        {kLeftEar, kCrosstalkBackLeft},
        {kRightEar, kCrosstalkFrontRight},
        {kRightEar, kCrosstalkBackRight},
    };
    if (slot < 4) return kEars[slot];
    return {slot == 5 || slot == 7 ? kRoom : 0, bin};
}

int32_t SlotVolume(const Voice& v, const Place& at, uint32_t bin) {
    return v.bin_mb[bin] + v.volume_mb - v.headroom_mb + BinLevel(v, at, bin);
}

// the chip plays two channels with a voice, the bins are dealt out to a wide sound's voices in turn
uint32_t ChipVoices(const Voice& v) { return (std::min<uint32_t>(v.channels, kMaxChannels) + 1) / 2; }
uint32_t SlotsAVoice(const Voice& v) { return std::max(uint32_t(BinsOf(v).size()) / ChipVoices(v), 1u); }

// each row's level on each bin; the voice processor divides a bin by 2^headroom, which the image may undo
Gains SlotGains(const Voice& v, const Place& at) {
    uint32_t voices = ChipVoices(v);
    std::span<const uint8_t> bin = BinsOf(v);
    uint32_t n = uint32_t(bin.size());
    uint32_t per = SlotsAVoice(v);
    uint32_t heard = at.on ? 1 : voices;  // the library gives a 3D sound's first voice alone an HRTF
    Gains g = {};
    for (uint32_t k = 0; k < heard; k++) {
        for (uint32_t s = k * per; s < (k + 1) * per && s < n; s++) {
            uint32_t b = bin[s];
            float level = SlotGain(SlotVolume(v, at, b), at.wave_db) * at.envelope;
            Route to = at.on ? RouteOf3d(s, b) : Route{ChannelOfSlot(v, k, s), b};
            g.bin[to.row][to.bin] += std::ldexp(level, -g_bin_headroom[to.bin]);
            g.used[to.row] |= 1u << to.bin;
        }
    }
    return g;
}

float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// the library's octant estimate of the angle of along from across: 45 degrees where they are equal
float OctantAngle(float along, float across) {
    float a = std::fabs(along);
    float s = std::fabs(across);
    if (a > s) return 45 * s / a;
    if (s > 0) return 90 - 45 * a / s;
    return 0;
}

float Azimuth(const float d[3], const float front[3], const float right[3]) {
    float ahead = Dot(d, front);
    float side = Dot(d, right);
    float deg = OctantAngle(ahead, side);
    if (ahead < 0) deg = 180 - deg;
    return side < 0 ? -deg : deg;
}

float Elevation(const float d[3], const float front[3], const float right[3], const float top[3]) {
    float flat = std::hypot(Dot(d, front), Dot(d, right));
    float up = Dot(d, top);
    float deg = OctantAngle(flat, up);
    return up < 0 ? -deg : deg;
}

// A voice whose fifth bin is the centre shares the front with it below 45 degrees: 0.7071 cos^2(2a) and
// 0.8409 cos(2a) by whole degrees of azimuth and elevation
void ShareCentre(VoiceData& at) {
    constexpr float kRadiansPerDegree = 0.017453293f;
    constexpr int kCentreLimit = 45;
    int az = int(std::fabs(at.azimuth));
    int el = int(std::fabs(at.elevation));
    if (az >= kCentreLimit || el >= kCentreLimit) {
        at.centre = kSilent;
        return;
    }
    float both = std::cos(2 * az * kRadiansPerDegree) * std::cos(2 * el * kRadiansPerDegree);
    at.centre = LevelOf(0.70710678f * both);
    at.front_share = LevelOf(1 - 0.5f * both * both);
}

// Share of a 3D voice for the crosstalk pair behind, by power, as the library splits it: none to 45 degrees, half at
// 90, all from 135, drawn towards half and half within half a unit of the head
float BackShare(float azimuth, float elevation, float dist) {
    float a = std::fabs(azimuth) / 90;
    float e = std::fabs(elevation) / 90;
    float back = std::clamp(0.5f - (1 - a) * (1 - e), 0.0f, 1.0f);
    if (dist < 0.5f) back = ((back - 0.5f) * dist + 1) * 0.5f;
    return back;
}

// full inside the min distance, then min / distance at factor 1, or the voice's rolloff curve
int32_t DistanceLevel(const Voice& v, float dist) {
    if (std::isnan(dist)) return kSilent;
    if (dist <= v.min_dist) return 0;
    if (v.mute_past_max && dist >= v.max_dist) return kSilent;
    if (v.curve.empty()) {
        float past = (std::min(dist, v.max_dist) / v.min_dist - 1) * v.rolloff_factor * g_rolloff_factor;
        return past > 0 ? WholeLevel(-2000 * std::log10(1.0 + past)) : 0;
    }
    if (v.max_dist <= v.min_dist) return 0;
    // points spread evenly from min to max distance, 1.0 at min
    float at = (std::min(dist, v.max_dist) - v.min_dist) / (v.max_dist - v.min_dist) * v.curve.size();
    size_t i = std::min(size_t(at), v.curve.size() - 1);
    float from = i ? v.curve[i - 1] : 1.0f;
    return LevelOf(from + (v.curve[i] - from) * (at - i));
}

// d: from the listener to the voice, dist its length. 0 degrees when the cone faces the listener, 360 when it faces away
int32_t ConeLevel(const Voice& v, const float d[3], float dist) {
    float apart[3], along[3];
    for (int i = 0; i < 3; i++) {
        float unit = dist > 0 ? d[i] / dist : 0;
        apart[i] = v.cone[i] - unit;
        along[i] = v.cone[i] + unit;
    }
    float angle = 4 * OctantAngle(std::sqrt(Dot(apart, apart)), std::sqrt(Dot(along, along)));
    if (angle <= float(v.cone_inner)) return 0;
    if (v.cone_inner < v.cone_outer && angle >= float(v.cone_outer)) return v.cone_mb;
    // unsigned, as the library has it: with the outer angle below the inner one the cone does nothing
    uint32_t width = std::max(v.cone_outer - v.cone_inner, 1u);
    return int32_t((double(angle) - v.cone_inner) * v.cone_mb / width);
}

// the pitch of a voice that moves against the listener; d and dist as in ConeLevel
float Doppler(const Voice& v, const float d[3], float dist) {
    constexpr float kSound = 342;                      // units a second at factor 1
    constexpr float kMost = XDK_MixBins_Mask ? 10 : 2;
    float away = 0;
    for (int i = 0; i < 3 && dist > 0; i++) {
        float listener = v.mode == 1 ? 0 : g_velocity[i];  // a head relative voice moves with it
        away += (v.velocity[i] - listener) * d[i] / dist;
    }
    if (XDK_MixBins_Mask) away = std::clamp(away, 1 - kSound, kSound - 1);  // 3911 limits the speed too
    away *= v.distance_factor * g_distance_factor * v.doppler_factor * g_doppler_factor;
    return std::isfinite(away) ? std::clamp(1 - away / kSound, 1 / 256.0f, kMost) : 1;
}

void FindEars(Place& at) {
    bool surround = IsSurround() && (XDK_Listener_Unsent || !g_headphones);  // XDK 5344 on ignores headphones here
    const uint8_t* pair = g_hrtf.Pair(std::fabs(at.azimuth), at.elevation, g_light_hrtf, surround);
    bool on_the_left = at.azimuth < 0;
    at.ear_row[on_the_left] = pair;
    at.ear_row[!on_the_left] = pair ? pair + dsound::HrtfTables::kRowBytes : nullptr;
}

void TurnListener() {
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        int k = (i + 2) % 3;
        g_right[i] = g_top[j] * g_front[k] - g_top[k] * g_front[j];
    }
}

// the library's 3D pass, from the sound's settings and the listener's
void WorkOut(Voice& v) {
    static const float kAhead[3] = {0, 0, 1};
    static const float kRight[3] = {1, 0, 0};
    static const float kUp[3] = {0, 1, 0};
    if (!v.is3d) return;
    v.changed = false;
    bool moved = std::exchange(v.moved, false) || g_listener_waits;
    VoiceData& at = v.data3d;
    VoiceData last = std::exchange(at, {});
    if (v.mode == 2) {  // 3D off: straight ahead at full level, both crosstalk pairs alike
        if (XDK_MixBins_Mask) at.room = kSilent;  // 3911 gives it no reverb
        return;
    }
    bool relative = v.mode == 1;  // the position is already in listener space
    float* d = v.away;
    for (int i = 0; i < 3 && moved; i++) d[i] = relative ? v.p[i] : v.p[i] - g_listener[i];
    if (g_light_hrtf) d[1] = 0;
    float dist = std::sqrt(Dot(d, d));
    at.distance = DistanceLevel(v, dist);
    at.cone = ConeLevel(v, d, dist);
    at.pitch = int32_t(std::lround(std::log2(Doppler(v, d, dist)) * 4096));
    at.direct = v.direct_mb;
    // the reverb fades with the sound, the two rolloff factors raise it again further out
    float scaled = dist * v.room_rolloff * g_room_rolloff;
    at.room = v.room_mb + (scaled > 1 ? WholeLevel(2000 * std::log10(scaled)) : 0);
    at.direct_filter = dsound::OnePoleCoefficient(v.direct_hf, g_hf_reference);
    at.room_filter = dsound::OnePoleCoefficient(v.room_hf, g_hf_reference);
    if (!XDK_Listener_SideLate) TurnListener();
    const float* front = relative ? kAhead : g_front;
    const float* side = relative ? kRight : g_right;
    const float* top = relative ? kUp : g_top;
    at.azimuth = moved ? Azimuth(d, front, side) : last.azimuth;
    // the light HRTF knows no height
    if (!g_light_hrtf) at.elevation = moved ? Elevation(d, front, side, top) : last.elevation;
    // a surround console splits the crosstalk pairs, stereo and headphones play the front alone
    if (IsSurround() && !g_headphones) {
        float back = BackShare(at.azimuth, at.elevation, dist * v.distance_factor * g_distance_factor);
        at.front = LevelOf(1 - back, 1000);
        at.back = LevelOf(back, 1000);
    } else {
        at.back = kSilent;
    }
    if (XDK_Centre_Share == 0) return;
    if (CentreIsFifth(v) || XDK_Centre_Share == 4) {
        if (g_centre_shares) ShareCentre(at);
        else at.centre = kSilent;
    } else if (XDK_Centre_Share < 3) {
        at.centre = kSilent;
    }
    if (CentreIsFifth(v) && XDK_Centre_Share > 1) at.room_filter = at.direct_filter;  // the reverb send is in slot 5 then
}

// A setting made with DS3D_DEFERRED waits for the sound's start, a setting that does not wait or
// CommitDeferredSettings. An image without that call has nothing to wait for.
bool Waits(uint32_t apply) { return HAS_IDirectSound_CommitDeferredSettings && apply & 1; }

// later libraries leave a stopped sound for its start
bool IsLeft(const Voice& v) { return XDK_Listener_Unsent && !IsStarted(v); }

uint32_t Apply(Voice& v, uint32_t apply) {
    v.changed = true;
    if (!Waits(apply) && !IsLeft(v)) WorkOut(v);
    return 0;
}

uint32_t Move(Voice& v, uint32_t apply) {
    v.moved = true;
    return Apply(v, apply);
}

double RoomPace() { return g_room_pace * double(audio::kRate) / kFrame; }

// a new room goes to the reverb at once, the same one again when RepeatRoom says so
void SendRoom() {
    bool twice = g_taken.sent == g_taken.now;
    g_taken.again = std::ranges::equal(g_reverb, g_taken.room);
    g_taken.sent = g_taken.now;
    if (g_taken.again && g_taken.now < g_taken.due + RoomPace()) return;
    std::ranges::copy(g_reverb, g_taken.room);
    dsp::SetListener(g_reverb);
    g_taken.due = g_taken.now + RoomPace();
    g_taken.twice = twice;
}

// The library writes a second room over one the reverb has yet to take, then sends it again a step later.
// With a pace, a title that let two of its frames go by has stopped sending
void RepeatRoom() {
    if (g_taken.twice && g_taken.now > g_taken.sent) {
        dsp::SetListener(g_taken.room);
        g_taken.twice = false;
    }
    double pace = RoomPace();
    if (g_taken.again && g_taken.now >= g_taken.due && g_taken.now < g_taken.sent + 2 * pace) {
        dsp::SetListener(g_taken.room);
        g_taken.due += pace;
    }
    g_taken.now++;
}

void ApplyToAll(uint32_t apply = 0, bool moved = true) {
    g_listener_waits = Waits(apply);
    if (g_listener_waits) return;
    if (g_reverb_waits) SendRoom();
    g_reverb_waits = false;
    TurnListener();
    for (auto& [obj, v] : g_voices) {
        if (IsLeft(v)) continue;
        v.moved |= moved;
        WorkOut(v);
    }
}

// the title moved its listener
void FollowTitle() {
    if (g_hearing_moved) return;
    std::copy_n(g_ds_listener, 3, g_listener);
    std::copy_n(g_ds_front, 3, g_front);
    std::copy_n(g_ds_top, 3, g_top);
}

// the hearing as the game has it now; every sound is placed anew when it moved
void TakeHearing() {
    float pose[3][3];
    bool moved = audio::acoustics::Hearing(pose[0], pose[1], pose[2]);
    if (!moved && !g_hearing_moved) return;
    g_hearing_moved = moved;
    if (!moved) {
        FollowTitle();
    } else {
        bool same = std::equal(pose[0], pose[0] + 3, g_listener) && std::equal(pose[1], pose[1] + 3, g_front) &&
                    std::equal(pose[2], pose[2] + 3, g_top);
        if (same) return;
        std::copy_n(pose[0], 3, g_listener);
        std::copy_n(pose[1], 3, g_front);
        std::copy_n(pose[2], 3, g_top);
    }
    TurnListener();
    for (auto& [obj, v] : g_voices) {
        v.moved = true;
        if (!IsLeft(v)) WorkOut(v);
        else v.changed = true;
    }
}

Place Locate(const Voice& v) {
    Place at;
    if (v.use_data) {
        static_cast<VoiceData&>(at) = v.data3d;
        at.distance = ClampLevel(at.distance + at.cone);
    } else {
        at.azimuth = v.data3d.azimuth;
        at.elevation = v.data3d.elevation;
        at.direct_filter = v.ear_filter[0];
        at.room_filter = v.ear_filter[1];
    }
    if (!v.ears) return at;
    at.on = true;
    FindEars(at);
    return at;
}

Gains Levels(const Voice& v, const Place& at) {
    if (v.muted && v.muted()) return {};
    return SlotGains(v, at);
}

// a row's level on one bin
struct Lane {
    uint32_t row;
    uint32_t bin;
    float gain;
    float step;
};

// the levels the block can hear; one zero at both ends of its glide adds nothing to the mix
std::vector<Lane> AudibleLanes(const Gains& from, const Gains& to) {
    std::vector<Lane> lanes;
    for (uint32_t r = 0; r < kRows; r++) {
        for (uint32_t left = from.used[r] | to.used[r]; left; left &= left - 1) {
            uint32_t b = uint32_t(std::countr_zero(left));
            float a = from.bin[r][b];
            float z = to.bin[r][b];
            if (a != 0 || z != 0) lanes.push_back({r, b, a, (z - a) / kFrame});
        }
    }
    return lanes;
}

// keeps the sample and returns it as the newest of the last kEarLength
const float* PushEar(Voice& v, float x) {
    float* newest = &v.ear[kEarLength + v.ear_pos];
    *newest = v.ear[v.ear_pos] = x;
    v.ear_pos = (v.ear_pos + 1) % kEarLength;
    return newest;
}

// a stream goes quiet: the synch hold ends, a started one loses its pause as well
void Deactivate(Voice& v) {
    v.sync = false;
    if (v.active) v.active = v.paused = v.ending = false;
}

// a packet keeps its place until the title was told of it
bool TakesPacket(const Voice& v) {
    auto untold = std::count_if(g_done.begin(), g_done.end(), [&](const Done& d) { return d.voice == v.obj; });
    return v.packets.size() + size_t(untold) < v.max_packets;
}

// the last of its sounds takes a group with it
void StopGroup(const Voice& v) {
    Voice* group = Find(v.output);
    if (group && !HasSounds(*group)) group->playing = false;
}

// what a stream has left is dropped
void CutStream(Voice& v, bool stay_silent = false) {
    for (const Packet& pk : v.packets) Complete(v, pk, kFlushed);
    v.packets.clear();
    v.pos = 0;
    v.has_read = false;
    v.released = stay_silent;
    v.stay_silent = false;
    v.leaving = v.faded = false;
    Deactivate(v);
    StopGroup(v);
}

// a new sound: nothing of the last one is left, its levels rise from silence
void StartSound(Voice& v) {
    if (Voice* group = Find(v.output)) {  // its first sound starts it, whether the title plays it or not
        if (!group->playing) StartSound(*group);
        group->playing = true;
    }
    v.leaving = false;
    if (!v.stream) v.paused = v.sync = false;  // a pause lasts as long as the sound it stopped
    if (v.changed || (g_listener_waits && XDK_Listener_Unsent)) WorkOut(v);
    ClearFilters(v);
    v.envelope.Start();
    for (dsound::Lfo& lfo : v.lfo) lfo.Start();
    v.gain = {};
    v.speed = 0;
    std::memset(v.recent, 0, sizeof(v.recent));
    v.has_read = false;
    v.ear_row[0] = v.ear_row[1] = nullptr;
    v.started = true;
    v.heard.fresh = true;
    v.heard.envelope = v.heard.send = 0;
    v.heard.way = {};
    std::fill(std::begin(v.heard.split), std::end(v.heard.split), 0.0f);
}

void SavePacket(Voice& v, const Packet& pk);

struct Cursor {
    uint32_t data;
    uint32_t frame;
};

// the stream's frame at its position, none once its packets ran out
std::optional<Cursor> StreamFrame(Voice& v) {
    uint32_t f = uint32_t(v.pos);
    while (!v.packets.empty() && f >= FramesOf(v, v.packets.front().size)) {
        Packet pk = v.packets.front();
        v.packets.pop_front();
        SavePacket(v, pk);
        Complete(v, pk, 0);
        v.pos -= FramesOf(v, pk.size);
        f = uint32_t(v.pos);
    }
    if (v.packets.empty()) {
        v.pos = 0;
        v.faded |= v.has_read && v.envelope.Released();
        if (v.ending || v.envelope.Ended() || (v.faded && v.stay_silent)) CutStream(v, v.stay_silent);
        return std::nullopt;
    }
    return Cursor{v.packets.front().data, f};
}

// a buffer the title stops, the library keeps its place in whole samples or ADPCM blocks
void StopBuffer(Voice& v) {
    v.leaving |= IsOn(v);
    v.playing = v.looping = false;
    StopGroup(v);
    v.pos = FramesOf(v, BytesOf(v, uint32_t(v.pos)));
}

// a buffer that ran out or faded out, the next Play starts over
void EndBuffer(Voice& v) {
    v.playing = v.leaving = false;
    StopGroup(v);
    v.pos = 0;
}

// the buffer's frame at its position, looping or stopping at the end of its region; none once stopped
std::optional<Cursor> BufferFrame(Voice& v) {
    uint32_t f = uint32_t(v.pos);
    uint32_t start = v.looping ? FramesOf(v, v.loop_start) : 0;
    uint32_t end = FramesOf(v, v.looping ? v.loop_start + v.loop_len : v.play_len);
    if (f >= end) {
        if (!v.looping || end <= start) {
            EndBuffer(v);
            v.leaving = true;
            return std::nullopt;
        }
        v.pos = start + std::fmod(v.pos - start, double(end - start));
        f = uint32_t(v.pos);
    }
    if (!v.data && !v.host) return std::nullopt;
    return Cursor{v.data + v.play_start, f};
}

// reads the frame at the voice's position, false once the sound is over
bool ReadFrame(Voice& v) {
    std::optional<Cursor> at = v.stream ? StreamFrame(v) : BufferFrame(v);
    v.has_read = at.has_value();
    if (!at) return false;
    // a title may free samples while they play
    uint32_t first = at->data + BytesOf(v, at->frame);
    uint32_t last = first + (v.tag == 0x69 ? 36u * v.channels : v.align) - 1;
    bool there = v.host || (mem::IsCommitted(first) && mem::IsCommitted(last));
    uint32_t channels = std::min<uint32_t>(v.channels, kMaxChannels);
    for (uint32_t c = 0; c < channels; c++) {
        float* recent = v.recent[c];
        std::copy(recent + 1, recent + dsound::Resampler::kPoints, recent);
        recent[dsound::Resampler::kPoints - 1] = there ? Sample(v, at->data, at->frame, int(c)) : 0;
    }
    return true;
}

// one sample on, false once the sound is over
bool Advance(Voice& v) {
    double frame = std::floor(v.pos);
    double to = v.pos + v.speed;
    double past = to - std::floor(to);
    for (int left = int(std::floor(to) - frame); left > 0; left--) {
        v.pos = std::floor(v.pos) + 1;
        if (!ReadFrame(v)) return false;
    }
    v.pos = std::floor(v.pos) + past;
    return true;
}

// in frames a sample. A mix in buffer's own pitch goes to the sounds in it
// with its 3D part and the output buffer's
int32_t PitchOf(const Voice& v, const Place& at) {
    constexpr int32_t kLowest = -0x7FFF, kHighest = 0x1FFF;  // the pitch register's
    int32_t pitch = v.pitch + at.pitch;
    if (const Voice* group = Find(v.output)) pitch += group->pitch + Locate(*group).pitch;
    return std::clamp(pitch, kLowest, kHighest);
}

// A block of kBlock samples being mixed step by step for the acoustics
struct {
    uint32_t id = 0;
    uint32_t at = 0;  // this step's first sample
    bool on = false;
} g_block;

float Linear(int32_t mb) { return mb <= kSilent ? 0.0f : std::pow(10.0f, float(mb) / 2000); }

// a 3D voice's place in the listener's world: a head relative one turned and moved by the listener
void WorldPosition(const Voice& v, float out[3]) {
    if (v.mode != 1) {
        std::memcpy(out, v.p, sizeof v.p);
        return;
    }
    float right[3] = {g_top[1] * g_front[2] - g_top[2] * g_front[1], g_top[2] * g_front[0] - g_top[0] * g_front[2],
                      g_top[0] * g_front[1] - g_top[1] * g_front[0]};
    for (int i = 0; i < 3; i++) out[i] = g_listener[i] + right[i] * v.p[0] + g_top[i] * v.p[1] + g_front[i] * v.p[2];
}

// what the level lets through to a 3D voice, low, middle and high band (audio/acoustics.h); false: it plays as it is
bool Walls(const Voice& v, bool placed, float out[3]) {
    if (!placed) return false;
    float pos[3];
    WorldPosition(v, pos);
    return audio::acoustics::Gains(v.obj, pos, g_listener, out);
}

// a channel split at 800 Hz and 8 kHz by two one pole low passes at the output rate, 1 - exp(-2 pi f / 48000), the bands
// Steam Audio's materials are given in; the three bands add up to the sample again
constexpr float kLowSplit = 0.0994231f;
constexpr float kHighSplit = 0.6490802f;
float Through(float x, float* split, const float* gain) {
    split[0] += kLowSplit * (x - split[0]);
    split[1] += kHighSplit * (x - split[1]);
    return gain[0] * split[0] + gain[1] * (split[1] - split[0]) + gain[2] * (x - split[1]);
}

// The same for a sound heard through walls, with what is under 120 Hz apart: a wall stops less of a sound the deeper
// it is (6 dB less an octave, the mass law), so the deep part keeps kDeep times what the low band keeps, and a sound
// with much of it, an explosion, a shot, a giant's step, is a rumble behind a wall where it was a bang (player report, 12 Nov
// 2026: a mine behind a closed door was only quieter and a little duller). The more of the deep part there is (its
// level followed, from kRumbleFrom to kRumbleFull of full scale), the more it is raised, up to kRumble, by as much as
// the wall takes of the middle band: a person's step, with next to none, gains nothing. It never keeps more than
// kDeepMost of what the sound had, and only as much over the low band's share as the sound's way round leaves (`spare`,
// 1 with no way): with twice the deep part and a way through a doorway beside it, a mine behind a wall was 6 dB louder
// under 120 Hz than with no wall (12 Nov 2026). state: the two splits, the deep part and its level
constexpr float kDeepSplit = 0.0155858f;  // 120 Hz
constexpr float kDeep = 6.0f;             // 2.7 octaves under the low band's middle
constexpr float kRumble = 2.0f, kRumbleFrom = 0.03f, kRumbleFull = 0.2f;
constexpr float kDeepMost = 0.8f;
float Muffled(float x, float* state, const float* gain, float spare) {
    state[0] += kLowSplit * (x - state[0]);
    state[1] += kHighSplit * (x - state[1]);
    state[2] += kDeepSplit * (state[0] - state[2]);
    float deep = state[2], level = std::fabs(deep);
    state[3] += (level > state[3] ? 0.01f : 0.0002f) * (level - state[3]);  // up in 2 ms, down in 100
    float big = std::clamp((state[3] - kRumbleFrom) / (kRumbleFull - kRumbleFrom), 0.0f, 1.0f);
    float taken = 1 - std::min(gain[1], 1.0f);
    float most = std::max(kDeepMost, gain[0]);
    float raised = std::min(most, gain[0] * (1 + (kDeep - 1) * taken) * (1 + (kRumble - 1) * big * taken));
    float keeps = gain[0] + std::max(raised - gain[0], 0.0f) * std::clamp(spare, 0.0f, 1.0f);
    return keeps * deep + gain[0] * (state[0] - deep) + gain[1] * (state[1] - state[0]) + gain[2] * (x - state[1]);
}

// A recording's own echo let die sooner (audio/acoustics.h, SetRecordedTails). A sound's key: FNV-1a over its buffer's
// length in bytes, its rate, channels and format tag (32 bits each, low byte first), then the buffer's first 2048
// bytes as the title gave them, 31 bits of it. And how much of a sound is heard `seconds` into it, when all after
// `body` is the recording's echo: whole to there, then falling kTailFall dB a second with nothing kept, none with all
constexpr float kTailFall = 60.0f;
uint32_t SampleKey(const Voice& v) {
    if (!v.data || !v.bytes || !mem::IsCommitted(v.data) || !mem::IsCommitted(v.data + std::min(v.bytes, 2048u) - 1)) return 0;
    uint32_t h = 2166136261u;
    auto byte = [&](uint8_t x) { h = (h ^ x) * 16777619u; };
    for (uint32_t field : {v.bytes, v.rate, uint32_t(v.channels), uint32_t(v.tag)})
        for (int k = 0; k < 4; k++) byte(uint8_t(field >> (8 * k)));
    const uint8_t* p = static_cast<const uint8_t*>(HostPtr(v.data));
    for (uint32_t i = 0; i < std::min(v.bytes, 2048u); i++) byte(p[i]);
    return h & 0x7FFFFFFFu;
}
// A stream has no length to name it by: its key is the same sum over its rate, channels and format tag and the first
// 2048 bytes of the first packet after it was quiet, with bit 31 set so it is no buffer's key
uint32_t StreamKey(const Voice& v, uint32_t data, uint32_t size) {
    if (!data || !size || !mem::IsCommitted(data) || !mem::IsCommitted(data + std::min(size, 2048u) - 1)) return 0;
    uint32_t h = 2166136261u;
    auto byte = [&](uint8_t x) { h = (h ^ x) * 16777619u; };
    for (uint32_t field : {v.rate, uint32_t(v.channels), uint32_t(v.tag)})
        for (int k = 0; k < 4; k++) byte(uint8_t(field >> (8 * k)));
    const uint8_t* p = static_cast<const uint8_t*>(HostPtr(data));
    for (uint32_t i = 0; i < std::min(size, 2048u); i++) byte(p[i]);
    return h | 0x80000000u;
}
float TailGain(float seconds, float body, float kept) {
    if (seconds <= body) return 1.0f;
    return std::pow(10.0f, -(seconds - body) * kTailFall * (1 - kept) / 20.0f);
}

// A flat background stream heard from far points in the level (audio/acoustics.h, SetFar): the stream's last two
// seconds, and each point's hearing of it, a third of a second after the one before so the points are not one sound
// in the middle of the head. The output thread alone renders
constexpr uint32_t kFarRing = audio::kRate * 2;
constexpr uint32_t kFarLater = audio::kRate * 33 / 100;
struct FarPoint {
    float split[4] = {};
    float band[3] = {1, 1, 1};
    float left = 0, right = 0, send = 0;
};
FarPoint g_far[audio::acoustics::kFar];
float g_far_pos[audio::acoustics::kFar][3];
float g_far_open[audio::acoustics::kFar];
// what a covered point keeps, low, middle and high: one wall of the level's commonest (12 Nov 2026, Training Ground)
constexpr float kFarCovered[3] = {0.19f, 0.08f, 0.06f};
constexpr float kFarFollow = 0.01f;  // a point's cover moves this much of the way a block: a second
float g_far_reach = 1;
int g_far_n = 0;  // this block's points
std::vector<float> g_far_ring;
uint32_t g_far_at = 0;
bool g_far_fed = false;

// What the mono 3D sounds send to the room round the listener this block (audio/acoustics.h, Room), and the last
// detour's sound for it: the output thread alone renders
std::vector<float> g_room_send;
std::vector<float> g_way_mono;

// a voice's own level, apart from where it is: its volume on the loudest of its bins, as SlotGains has it
float OwnLevel(const Voice& v) {
    if (v.muted && v.muted()) return 0;
    float most = 0;
    for (uint8_t bin : BinsOf(v)) {
        float level = SlotGain(v.bin_mb[bin] + v.volume_mb - v.headroom_mb, 0);
        most = std::max(most, std::ldexp(level, -g_bin_headroom[bin]));
    }
    return most;
}

// The room's answer never clips the mix: where the two speakers and the answer together would pass full scale, the
// answer gives way within a millisecond and comes back over a fifth of a second. `out`: the speakers, the answer goes
// to their front pair (the acoustics are worked out for two ears)
struct Duck {
    float gain = 1;
};
void AddAnswer(Duck& duck, const float* left, const float* right, float* out, uint32_t frames) {
    constexpr float kTop = 0.98f;
    float need = 1;
    for (uint32_t i = 0; i < frames; i++) {
        audio::FrontPair dry = audio::Downmix(&out[size_t(i) * audio::kChannels], false);
        float level[2] = {std::fabs(dry.left), std::fabs(dry.right)};
        float wet[2] = {std::fabs(left[i]), std::fabs(right[i])};
        for (int c = 0; c < 2; c++) {
            float room = std::max(kTop - level[c], 0.0f);
            if (wet[c] > room) need = std::min(need, room / wet[c]);
        }
    }
    constexpr uint32_t kDown = 48;  // frames to give way in
    float from = duck.gain, to = std::min(need, std::min(1.0f, duck.gain + float(frames) / (0.2f * audio::kRate)));
    for (uint32_t i = 0; i < frames; i++) {
        float t = to < from ? std::min(1.0f, float(i + 1) / kDown) : float(i + 1) / float(frames);
        float gain = from + (to - from) * t;
        float* speakers = &out[size_t(i) * audio::kChannels];
        speakers[kFrontLeft] = audio::CutAtFullScale(speakers[kFrontLeft] + left[i] * gain);
        speakers[kFrontRight] = audio::CutAtFullScale(speakers[kFrontRight] + right[i] * gain);
    }
    duck.gain = to;
}

// keeps a block of a sound, before the walls dulled it, for the ways that bring it late
void KeepPast(Detour& way, const float* dry, uint32_t frames) {
    if (way.past.empty() || g_block.id - way.block != 1) way.past.assign(kPast, 0.0f);
    way.block = g_block.id;
    for (uint32_t i = 0; i < frames; i++) way.past[(way.at + i) % kPast] = dry[i];
    way.at = (way.at + frames) % kPast;
}

// A mono 3D sound heard again off the level's surfaces: the block last kept (KeepPast) comes from each way's direction,
// as late as that way is, at `level` times the bands it brings, the level of a sound as far off in the open next to the
// sound's own. Added to its two ears, which the head's filter makes on headphones and a pan otherwise; g_way_mono gets
// all of them as one, for the room. A way's gain is zero once it is gone: the block fades it out
constexpr float kWayOff = 100;  // units: far enough off that the head's filter places it whole
constexpr float kWaySlide = 0.004f;  // samples a sample: a way growing longer or shorter bends the pitch no more than this
void MixDetour(Detour& way, uint32_t sound, const audio::acoustics::Bounce* ways, float level, float* out_left,
               float* out_right, uint32_t frames) {
    static std::vector<float> ear[2], mono;  // the output thread alone renders
    g_way_mono.assign(frames, 0.0f);
    mono.resize(frames);
    for (std::vector<float>& e : ear) e.resize(frames);
    float right[3] = {g_top[1] * g_front[2] - g_top[2] * g_front[1], g_top[2] * g_front[0] - g_top[0] * g_front[2],
                      g_top[0] * g_front[1] - g_top[1] * g_front[0]};
    for (int w = 0; w < audio::acoustics::kWays; w++) {
        Detour::Side& side = way.sides[w];
        float band[3], step[3], most = 0;
        for (int b = 0; b < 3; b++) {
            band[b] = side.band[b];
            float to = std::isfinite(level) ? ways[w].gain[b] * level : 0.0f;
            step[b] = (to - band[b]) / float(frames);
            most = std::max({most, band[b], to});
            side.band[b] = to;
        }
        float want = std::clamp(ways[w].later * audio::kRate, 0.0f, float(kPast - frames - 2));
        if (most == 0) {
            side.later = want;
            continue;
        }
        float slide = std::clamp((want - side.later) / float(frames), -kWaySlide, kWaySlide);
        for (uint32_t i = 0; i < frames; i++) {
            for (int b = 0; b < 3; b++) band[b] += step[b];
            side.later += slide;
            uint32_t whole = uint32_t(side.later);
            float part = side.later - float(whole);
            uint32_t at = way.at + 2 * kPast - frames + i - whole;
            float x = way.past[at % kPast] * (1 - part) + way.past[(at - 1) % kPast] * part;
            mono[i] = Through(x, side.split, band);
            g_way_mono[i] += mono[i];
        }
        const float* d = ways[w].toward;
        float local[3] = {Dot(d, right) * kWayOff, Dot(d, g_top) * kWayOff, Dot(d, g_front) * kWayOff};
        if (!audio::acoustics::Headphones() ||
            !audio::acoustics::Ears(sound, uint32_t(1 + w), local, mono.data(), ear[0].data(), ear[1].data(), frames)) {
            // no head: by level, both ears whole straight ahead as a sound's own ears are
            float pan = std::sin(Azimuth(d, g_front, right) * 3.14159265f / 180);  // -1 left, 1 right
            float left = 1.41421356f * std::cos((pan + 1) * 0.78539816f), rightg = 1.41421356f * std::sin((pan + 1) * 0.78539816f);
            for (uint32_t i = 0; i < frames; i++) {
                ear[0][i] = mono[i] * left;
                ear[1][i] = mono[i] * rightg;
            }
        }
        for (uint32_t i = 0; i < frames; i++) {
            out_left[i] += ear[0][i];
            out_right[i] += ear[1][i];
        }
    }
}

// an announcement's sound this block, kept by FinishHeard for MixSpeakers (one at a time; the output thread alone)
std::vector<float> g_speaker_dry[audio::acoustics::kRelays];
bool g_speaker_fed[audio::acoustics::kRelays] = {};
// the flat voices with a place of their own this block (audio/acoustics.h, PlaceVoice), kept the same way for MixOwnPlaces
struct OwnPlace {
    float pos[3], within;
    std::vector<float> dry;
};
std::map<uint32_t, OwnPlace> g_own_places;

// a sound's first step in this block: what the level does to it now. False: the acoustics leave it alone
bool BeginHeard(Voice& v, const Place& at) {
    Heard& h = v.heard;
    if (v.output || v.mix_in || v.effect_bin) return false;
    if (h.block == g_block.id) return true;
    h.block = g_block.id;
    h.got = 0;
    h.lanes.clear();
    h.dry.assign(kBlock, 0.0f);
    h.sound.assign(kBlock, 0.0f);
    h.envelopes.assign(kBlock, 0.0f);
    h.placed = at.on && v.is3d && v.mode != 2;
    // a sound the level stops filtering is ramped back to every band whole over one block, then left alone
    std::fill(std::begin(h.to), std::end(h.to), 1.0f);
    h.through = Walls(v, h.placed, h.to);
    if (h.fresh) std::copy_n(h.to, 3, h.band);
    h.filter = h.through || (h.walls && !h.fresh);
    h.fresh = false;
    for (int b = 0; b < 3; b++) h.step[b] = (h.to[b] - h.band[b]) / kBlock;
    // headphones: the two ears come from a head's filter for the sound's direction, in place of the title's own
    h.wants_head = h.placed && audio::acoustics::Headphones();
    // its bounces off the level, a second hearing of the sound as it was before they dulled it
    h.has_way = h.through && audio::acoustics::Ways(v.obj, h.ways);
    h.detour = h.has_way || h.way.Lit();
    h.spare = 1 - h.way.Low();
    h.held = h.wants_head || h.head || h.detour;
    for (std::vector<float>& ear : h.ears) ear.assign(h.held ? kBlock : 0, 0.0f);
    // a placed sound known to end in a recorded echo loses some of it while the room answers it (TailGain)
    h.kept = h.placed && !v.stream && !v.looping && h.body >= 0 ? audio::acoustics::Tails() : 1.0f;
    h.att = Linear(at.distance + at.direct);
    h.front = Linear(at.front + at.front_share);
    if (v.mode == 1) {
        std::copy_n(v.p, 3, h.d);
    } else {
        float d[3] = {v.p[0] - g_listener[0], v.p[1] - g_listener[1], v.p[2] - g_listener[2]};
        h.d[0] = Dot(d, g_right);
        h.d[1] = Dot(d, g_top);
        h.d[2] = Dot(d, g_front);
    }
    // a sound with no place that the game has one for is kept for it (MixOwnPlaces, MixSpeakers, MixFar), not played
    // flat: one of its own, an announcement's speakers, or for a mono stream or loop the level's far points (Training
    // Ground's distant battle is a looped buffer, not a stream: 12 Nov 2026)
    h.goes = Heard::Goes::Bins;
    if (h.placed) return true;
    if (audio::acoustics::VoicePlace(v.obj, h.pos, h.within)) {
        h.goes = Heard::Goes::Place;
    } else if (int group = audio::acoustics::Announced(h.key)) {
        h.goes = Heard::Goes::Relay;
        h.relay = group - 1;
    } else if (g_far_n > 0 && (v.stream || v.looping) && v.channels == 1 && !g_far_fed) {
        h.goes = Heard::Goes::Far;
        g_far_fed = true;
    }
    return true;
}

// adds the voice to the bins, kFrame samples of kBins interleaved
void MixVoice(Voice& v, float* bins) {
    Place at = Locate(v);
    float wave = v.lfo[0].Next();
    float pitch_wave = v.lfo[1].Next();
    at.wave_db = v.lfo[0].volume * wave / 8;
    if (!v.ear_row[0]) std::copy_n(at.ear_row, 2, v.ear_row);
    bool ears = at.on;
    const dsound::EarFilter from[2] = {dsound::EarFilter(v.ear_row[0]), dsound::EarFilter(v.ear_row[1])};
    const dsound::EarFilter to[2] = {dsound::EarFilter(at.ear_row[0]), dsound::EarFilter(at.ear_row[1])};
    uint32_t channels = std::min<uint32_t>(v.channels, kMaxChannels);
    float bent = 32 * (v.lfo[0].pitch * wave + v.lfo[1].pitch * pitch_wave);
    // the chip cuts it to 16 bits
    double speed = std::floor(std::exp2((PitchOf(v, at) + bent) / 4096.0) * 65536) / 65536;
    for (uint32_t c = 0; c < channels; c++) {
        v.filter[c].Move(256 * v.lfo[0].cutoff * wave);
        v.equalizer[c].filter.Move(256 * v.lfo[0].cutoff * wave);
    }
    if (v.speed == 0) {  // its first frame
        v.speed = speed;
        SettleFilters(v);
    }
    double bend = speed == v.speed ? 1 : std::pow(speed / v.speed, 1.0 / kFrame);  // evenly in octaves
    v.block[v.last ^ 1] = -1;  // the title may have rewritten that block's memory since the last mix
    const float* effect = v.effect_bin ? dsp::LastFrame(v.effect_bin) : nullptr;
    bool samples = !v.mix_in && !effect;
    if (samples && !v.has_read && !ReadFrame(v)) return;  // a stream without packets, its glides wait for them
    at.envelope = v.envelope.Next();
    if (v.envelope.Ended()) {
        if (v.stream) CutStream(v, v.stay_silent);
        else EndBuffer(v);
        return;
    }
    Gains target = Levels(v, at);
    std::vector<Lane> lanes = AudibleLanes(v.gain, target);
    Heard* heard = g_block.on && BeginHeard(v, at) ? &v.heard : nullptr;
    float envelope = v.heard.envelope;
    v.heard.envelope = at.envelope;
    if (heard && heard->goes != Heard::Goes::Bins) lanes.clear();
    if (heard && heard->held) {
        std::erase_if(lanes, [&](const Lane& lane) {
            if (lane.row != kLeftEar && lane.row != kRightEar) return false;
            heard->lanes.push_back({g_block.at, lane.row, lane.bin, lane.gain, lane.step});
            return true;
        });
    }
    for (uint32_t i = 0; i < kFrame; i++) {
        dsound::Resampler between(float(v.pos - std::floor(v.pos)));
        float* frame = bins + size_t(i) * kBins;
        float row[kRows] = {};
        float part = float(i) / kFrame;
        // the silent ones as well, they may be turned up in the next frame
        for (uint32_t c = 0; c < channels; c++) {
            if (samples) row[c] = between.Run(v.recent[c]);
            else row[c] = effect ? effect[i] : frame[kSubmix];
            if (v.filtered) row[c] = v.filter[c].Run(row[c], part);
            if (v.equalized) row[c] = v.equalizer[c].Run(row[c], part);
        }
        uint32_t n = g_block.at + i;
        if (heard) {
            if (heard->kept < 1) row[0] *= TailGain(float(v.pos / v.rate), heard->body, heard->kept);
            heard->dry[n] = row[0];
            if (heard->filter) {
                for (int b = 0; b < 3; b++) heard->band[b] += heard->step[b];
                row[0] = Muffled(row[0], heard->split, heard->band, heard->spare);
            }
            for (uint32_t c = 0; c < (ears ? 1 : channels); c++) heard->sound[n] += row[c];
            heard->envelopes[n] = envelope + (at.envelope - envelope) * part;
            heard->got = n + 1;
        }
        if (ears) {
            row[kRoom] = v.room_filter.Run(row[0], at.room_filter);
            row[0] = v.direct_filter.Run(row[0], at.direct_filter);
            const float* newest = PushEar(v, row[0]);
            for (uint32_t e = 0; e < 2; e++) {
                float& out = row[kLeftEar + e];
                out = to[e].Run(newest);
                if (v.ear_row[e] != at.ear_row[e]) out += (from[e].Run(newest) - out) * (1 - part);
                if (heard && heard->held) heard->ears[e][n] = out;
            }
        }
        for (Lane& lane : lanes) {
            frame[lane.bin] += row[lane.row] * lane.gain;
            lane.gain += lane.step;
        }
        if (samples && !Advance(v)) break;
        v.speed *= bend;
    }
    SettleFilters(v);
    v.gain = target;
    v.speed = speed;
    std::copy_n(at.ear_row, 2, v.ear_row);
}

// a sound's block is whole: its ears from the head's filter, its bounces, what it sends to the room, or the places in the
// level it is kept for
void FinishHeard(Voice& v, float* bins) {
    Heard& h = v.heard;
    if (h.through || h.detour) KeepPast(h.way, h.dry.data(), kBlock);
    if (h.got && h.held) {
        static std::vector<float> made[2];  // the output thread alone renders
        for (std::vector<float>& ear : made) ear.resize(kBlock);
        if (h.wants_head || h.head) {
            if (audio::acoustics::Ears(v.obj, 0, h.d, h.sound.data(), made[0].data(), made[1].data(), kBlock)) {
                // a block that turns the head on or off fades from one pair of ears to the other
                float mix = h.head ? 1.0f : 0.0f;
                float mix_step = ((h.wants_head ? 1.0f : 0.0f) - mix) / kBlock;
                for (uint32_t i = 0; i < kBlock; i++) {
                    mix += mix_step;
                    for (int e = 0; e < 2; e++) h.ears[e][i] += (made[e][i] - h.ears[e][i]) * mix;
                }
            } else {
                h.wants_head = false;
            }
        }
        if (h.detour) {
            // as loud as the sound would be that far off, next to how loud its levels already make it
            float own = h.att * h.front;
            float level = h.has_way && own > 1e-6f ? Linear(DistanceLevel(v, std::sqrt(Dot(h.d, h.d)))) / own : 0.0f;
            MixDetour(h.way, v.obj, h.ways, level, h.ears[0].data(), h.ears[1].data(), kBlock);
        }
        for (const HeldLane& lane : h.lanes) {
            // the head's filter and the bounces ring on a little past a sound's last step, at its last level
            uint32_t end = lane.at + kFrame;
            if (lane.at == h.lanes.back().at) end = kBlock;
            const float* ear = h.ears[lane.row - kLeftEar].data();
            for (uint32_t i = lane.at; i < end; i++) {
                bins[size_t(i) * kBins + lane.bin] += ear[i] * (lane.gain + lane.step * float(std::min(i - lane.at, kFrame)));
            }
        }
    }
    if (h.got) std::fill(h.envelopes.begin() + h.got, h.envelopes.end(), h.envelopes[h.got - 1]);
    // The room hears it too: what the walls left of it and what its bounces bring, each as loud as it is heard.
    // (Sent louder than heard, at the root of its distance's level as a real room's even reverberation would have
    // it, a level's many far sounds raised the whole mix 8 dB, 10 Nov 2026)
    float send = h.placed && audio::acoustics::Room() ? OwnLevel(v) : 0.0f;
    if (send != 0 || h.send != 0) {
        float round = h.got && h.held && h.detour && h.has_way ? h.att * h.front : 0.0f;
        float level = h.send, step = (send - h.send) / kBlock;
        for (uint32_t i = 0; i < kBlock; i++) {
            level += step;
            float heard = h.sound[i] * h.att + (round != 0 ? g_way_mono[i] * round : 0.0f);
            g_room_send[i] += heard * level * h.envelopes[i];
        }
    }
    h.send = send;
    if (h.goes != Heard::Goes::Bins) {
        // its channels as one, at the voice's own level
        float own = OwnLevel(v) / float(std::clamp<uint32_t>(v.channels, 1, kMaxChannels));
        for (uint32_t i = 0; i < kBlock; i++) h.sound[i] *= own * h.envelopes[i];
    }
    if (h.goes == Heard::Goes::Place) {
        g_own_places[v.obj] = OwnPlace{{h.pos[0], h.pos[1], h.pos[2]}, h.within, h.sound};
    } else if (h.goes == Heard::Goes::Relay) {
        std::vector<float>& kept = g_speaker_dry[h.relay];
        if (!g_speaker_fed[h.relay]) kept.assign(kBlock, 0.0f);  // the block's first; a second is added to it
        for (uint32_t i = 0; i < kBlock; i++) kept[i] += h.sound[i];
        g_speaker_fed[h.relay] = true;
    } else if (h.goes == Heard::Goes::Far) {
        if (g_far_ring.size() != kFarRing) g_far_ring.assign(kFarRing, 0.0f);
        for (uint32_t i = 0; i < kBlock; i++) g_far_ring[(g_far_at + i) % kFarRing] = h.sound[i];
    }
    h.head = h.wants_head;
    std::copy_n(h.to, 3, h.band);
    h.walls = h.through;
}

// A mono sound the mixer itself places at a point in the level (the test sound, a title's announcement from its
// speakers): panned by its direction, full within `within` and halved with each doubling past, heard through the walls
// and off the level's surfaces as any 3D voice, sent to the room, and through the head's filter on headphones. Its state
struct Placed {
    float split[4] = {};
    float band[3] = {1, 1, 1};
    float left = 0, right = 0;
    float head = 0;  // how much of it the head's filter places (headphones), ramped as its levels are
    Detour way;      // its bounces
};

// `dry`, frames of mono, from `pos` (the sounds' space) as the sound `id` among the acoustics' sounds, `gain` times as
// loud. `carry`, when given, is the least of it each band keeps behind walls (deep, middle, high): a sound loud
// enough to fill its place is heard, dull, in the rooms round it
void MixPlaced(Placed& st, uint32_t id, const float pos[3], float within, float gain, const float* carry, const float* dry,
               float* bins, uint32_t frames) {
    float d[3] = {pos[0] - g_listener[0], pos[1] - g_listener[1], pos[2] - g_listener[2]};
    float right[3] = {g_top[1] * g_front[2] - g_top[2] * g_front[1], g_top[2] * g_front[0] - g_top[0] * g_front[2],
                      g_top[0] * g_front[1] - g_top[1] * g_front[0]};
    float att = gain * std::min(1.0f, within / std::max(std::sqrt(Dot(d, d)), 0.01f));
    float pan = std::sin(Azimuth(d, g_front, right) * 3.14159265f / 180);  // -1 left, 1 right
    float left = att * std::cos((pan + 1) * 0.78539816f), rightg = att * std::sin((pan + 1) * 0.78539816f);
    float walls[3] = {1, 1, 1};
    audio::acoustics::Gains(id, pos, g_listener, walls);
    for (int b = 0; carry && b < 3; b++) walls[b] = std::max(walls[b], carry[b]);
    float band_step[3], left_step = (left - st.left) / float(frames), right_step = (rightg - st.right) / float(frames);
    for (int b = 0; b < 3; b++) band_step[b] = (walls[b] - st.band[b]) / float(frames);
    static std::vector<float> mono, ear[2], round[2];
    mono.resize(frames);
    float spare = 1 - st.way.Low();
    for (uint32_t i = 0; i < frames; i++) {
        for (int b = 0; b < 3; b++) st.band[b] += band_step[b];
        mono[i] = Muffled(dry[i], st.split, st.band, spare);
    }
    // its bounces, as a voice's: made as two ears at the level of a sound that far off, added below
    audio::acoustics::Bounce ways[audio::acoustics::kWays] = {};
    bool way = audio::acoustics::Ways(id, ways);
    bool detour = way || st.way.Lit();
    KeepPast(st.way, dry, frames);
    if (detour) {
        float distant = way ? 0.70710678f * att : 0.0f;
        for (std::vector<float>& side : round) side.assign(frames, 0.0f);
        MixDetour(st.way, id, ways, distant, round[0].data(), round[1].data(), frames);
    }
    bool room = audio::acoustics::Room() && g_room_send.size() >= frames;
    // headphones: from its direction through the head's filter, at the level a sound straight ahead is panned to
    bool head = audio::acoustics::Headphones() || st.head > 0;
    if (head) {
        ear[0].resize(frames);
        ear[1].resize(frames);
        float local[3] = {Dot(d, right), Dot(d, g_top), Dot(d, g_front)};
        head = audio::acoustics::Ears(id, 0, local, mono.data(), ear[0].data(), ear[1].data(), frames);
    }
    float head_step = ((head && audio::acoustics::Headphones() ? 1.0f : 0.0f) - st.head) / float(frames);
    float level = att * 0.70710678f;
    for (uint32_t i = 0; i < frames; i++) {
        st.left += left_step;
        st.right += right_step;
        st.head += head_step;
        float l = mono[i] * st.left, r = mono[i] * st.right;
        if (head) {
            l += (ear[0][i] * level - l) * st.head;
            r += (ear[1][i] * level - r) * st.head;
        }
        if (detour) {
            l += round[0][i];
            r += round[1][i];
        }
        if (room) g_room_send[i] += mono[i] * level + (detour ? g_way_mono[i] : 0.0f);
        float* frame = bins + size_t(i) * kBins;
        frame[kFrontLeft] += l;
        frame[kFrontRight] += r;
    }
    if (!head) st.head = 0;
    std::memcpy(st.band, walls, sizeof walls);
}

// The acoustics test sound (audio/acoustics.h, PlaceTestSound): made here, a low buzz under bursts of hiss, so a wall's
// dulling is plain to hear, full within 3 m
struct TestVoice {
    uint32_t n = 0;  // frames made
    uint32_t noise = 0x9E3779B9u;
    float phase = 0;
    Placed placed;
};
TestVoice g_test;
constexpr uint32_t kTestSound = 0xFFFFFFFEu;  // acoustics.cpp's id for it

void MixTest(float* bins, uint32_t frames) {
    float pos[3];
    if (!audio::acoustics::TestSound(pos)) {
        g_test.placed.left = g_test.placed.right = 0;
        return;
    }
    constexpr uint32_t kPeriod = audio::kRate * 6 / 10, kBurst = audio::kRate * 35 / 100, kFade = audio::kRate / 200;
    static std::vector<float> dry;
    dry.resize(frames);
    for (uint32_t i = 0; i < frames; i++, g_test.n++) {
        uint32_t at = g_test.n % kPeriod;
        float env = at >= kBurst ? 0.0f : std::min({1.0f, float(at) / kFade, float(kBurst - at) / kFade});
        g_test.noise ^= g_test.noise << 13;
        g_test.noise ^= g_test.noise >> 17;
        g_test.noise ^= g_test.noise << 5;
        float hiss = float(int32_t(g_test.noise)) / 2147483648.0f;
        g_test.phase += 110.0f / audio::kRate;
        if (g_test.phase >= 1) g_test.phase -= 1;
        dry[i] = 0.2f * hiss * env + 0.1f * (2 * g_test.phase - 1);
    }
    MixPlaced(g_test.placed, kTestSound, pos, 3.0f, 1.0f, nullptr, dry.data(), bins, frames);
}

// A title's announcement heard from its speakers (audio/acoustics.h, SetSpeakers): the voice's sound kept here in
// place of being played flat, then each speaker's hearing of it placed there. The output thread alone renders
Placed g_speaker[audio::acoustics::kRelays][audio::acoustics::kSpeakers];
// Measured 15 Nov 2026 (Siberia's tannoy): panned as other placed sounds a speaker in plain sight was 4.7 dB under the
// same line played flat, so a speaker is as loud straight ahead within its range as the line was flat (the pan's 0.707
// made up); and through the walls alone the valve room 20 m off had it 43 dB down, under everything else, where the
// report wants it heard, muffled. So behind walls a speaker keeps this much of each band: -8, -12 and -20 dB.
// Second measurement, with 1.414 and {0.32, 0.16, 0.06}: 2.2 dB short in plain sight, the valve room 21.9 dB down
constexpr float kSpeakerGain = 1.7f;
constexpr float kSpeakerCarry[3] = {0.40f, 0.25f, 0.10f};

void MixSpeakers(float* bins, uint32_t frames) {
    for (int g = 0; g < audio::acoustics::kRelays; g++) {
        float pos[audio::acoustics::kSpeakers][3];
        float within = 1;
        bool carries = false;
        int n = audio::acoustics::Speakers(g, pos, within, carries);
        for (int k = 0; k < audio::acoustics::kSpeakers; k++) {
            Placed& st = g_speaker[g][k];
            if (k >= n || !g_speaker_fed[g]) {
                if (st.left != 0 || st.right != 0) {  // a place no longer heard: ramped out, its way and room with it
                    st.left = st.right = 0;
                    st.way = Detour{};
                }
                continue;
            }
            MixPlaced(st, audio::acoustics::kSpeakerSound + uint32_t(g * audio::acoustics::kSpeakers + k), pos[k], within,
                      kSpeakerGain, carries ? kSpeakerCarry : nullptr, g_speaker_dry[g].data(), bins, frames);
        }
        g_speaker_fed[g] = false;
    }
}

// the flat voices with a place of their own, each as loud within its range as it was flat, with no floor behind walls
void MixOwnPlaces(float* bins, uint32_t frames) {
    static std::map<uint32_t, Placed> s_states;
    for (auto it = s_states.begin(); it != s_states.end();) it = g_own_places.count(it->first) ? std::next(it) : s_states.erase(it);
    for (auto& [obj, p] : g_own_places)
        MixPlaced(s_states[obj], obj, p.pos, p.within, kSpeakerGain, nullptr, p.dry.data(), bins, frames);
    g_own_places.clear();
}

// A game's own sounds (audio/sounds.h) are voices like the title's, under ids no guest object has. One that has played
// to its end, or was stopped, is let go here; so is a loop nobody has spoken for (sounds::kHold), once it has faded
constexpr int32_t kHostFade = 600, kHostSilent = -6400;  // mB a block, and where it has gone
constexpr uint32_t kHostFirst = 0xFE000000u, kHostCount = 0x01000000u;
bool HostId(uint32_t obj) { return obj - kHostFirst < kHostCount; }
uint32_t g_host_next = 0, g_host_voices = 0;

void EndHostVoices() {
    if (!g_host_voices) return;
    for (auto it = g_voices.begin(); it != g_voices.end();) {
        Voice& v = it->second;
        if (v.host && v.looping && ++v.host_unsaid * kBlock * 1000 / audio::kRate > audio::sounds::kHold) {
            v.volume_mb -= kHostFade;
            if (v.volume_mb <= kHostSilent) v.playing = false;
            else Apply(v, 0);
        }
        if (!v.host || v.playing) {
            ++it;
            continue;
        }
        audio::acoustics::Forget(it->first);
        it = g_voices.erase(it);
        g_host_voices--;
    }
}

// The far points' hearings of the stream kept for them, after every voice: panned by direction, as loud as each is
// near, dulled by its cover as the game gives it and sent to the room
void MixFar(float* bins, uint32_t frames) {
    if (g_far_ring.size() != kFarRing) return;
    if (!g_far_fed)  // no stream this block: what the later points have yet to hear plays out
        for (uint32_t i = 0; i < frames; i++) g_far_ring[(g_far_at + i) % kFarRing] = 0;
    float right[3] = {g_top[1] * g_front[2] - g_top[2] * g_front[1], g_top[2] * g_front[0] - g_top[0] * g_front[2],
                      g_top[0] * g_front[1] - g_top[1] * g_front[0]};
    bool room = audio::acoustics::Room() && g_room_send.size() >= frames;
    for (int k = 0; k < audio::acoustics::kFar; k++) {
        FarPoint& f = g_far[k];
        float left = 0, rightg = 0, send = 0, walls[3] = {1, 1, 1};
        if (k < g_far_n) {
            const float* pos = g_far_pos[k];
            float d[3] = {pos[0] - g_listener[0], pos[1] - g_listener[1], pos[2] - g_listener[2]};
            float att = std::min(2.0f, g_far_reach / std::max(std::sqrt(Dot(d, d)), 1.0f)) / std::sqrt(float(g_far_n));
            float pan = std::sin(Azimuth(d, g_front, right) * 3.14159265f / 180);  // -1 left, 1 right
            left = att * std::cos((pan + 1) * 0.78539816f);
            rightg = att * std::sin((pan + 1) * 0.78539816f);
            send = room ? att * 0.70710678f : 0.0f;
            for (int b = 0; b < 3; b++) {
                float want = kFarCovered[b] + (1 - kFarCovered[b]) * g_far_open[k];
                walls[b] = f.band[b] + kFarFollow * (want - f.band[b]);
            }
        } else if (f.left == 0 && f.right == 0) {
            continue;
        }
        float left_step = (left - f.left) / float(frames), right_step = (rightg - f.right) / float(frames);
        float send_step = (send - f.send) / float(frames), band_step[3];
        for (int b = 0; b < 3; b++) band_step[b] = (walls[b] - f.band[b]) / float(frames);
        uint32_t from = g_far_at + kFarRing - uint32_t(k) * kFarLater;
        for (uint32_t i = 0; i < frames; i++) {
            for (int b = 0; b < 3; b++) f.band[b] += band_step[b];
            f.left += left_step;
            f.right += right_step;
            f.send += send_step;
            float x = Muffled(g_far_ring[(from + i) % kFarRing], f.split, f.band, 1);
            float* frame = bins + size_t(i) * kBins;
            frame[kFrontLeft] += x * f.left;
            frame[kFrontRight] += x * f.right;
            if (room) g_room_send[i] += x * f.send;
        }
        f.left = left;
        f.right = rightg;
        f.send = send;
        std::memcpy(f.band, walls, sizeof walls);
    }
    g_far_at = (g_far_at + frames) % kFarRing;
    g_far_fed = false;
}

bool IsHeard(const Voice& v) {
    if (v.paused || v.sync || v.stopped) return false;
    return v.stream ? !v.released : v.playing;
}

// a mix in buffer: its sounds first, then it plays what is on the submix bin, a sound that has left its group too
void MixGroup(Voice& group, const std::vector<Voice*>& sent, float* bins) {
    bool any = false;
    for (Voice* v : sent) {
        if (v->output != group.obj) continue;
        MixVoice(*v, bins);
        any = true;
    }
    if (IsHeard(group)) MixVoice(group, bins);
    else if (!any) return;
    for (uint32_t i = 0; i < kFrame; i++) bins[size_t(i) * kBins + kSubmix] = 0;
}

// what the next block reads: the samples of the voices that play and the effects' states
void CaptureSources() {
    for (const Segment& s : g_effect_states) dsound::g_capture.Keep(s.at, s.bytes);
    for (const auto& [obj, v] : g_voices) {
        if (!IsHeard(v)) continue;
        if (!v.stream && !v.host) dsound::g_capture.Keep(v.data + v.play_start, v.play_len);
        for (const Packet& pk : v.packets) dsound::g_capture.Keep(pk.data, pk.size);
    }
}

// a capture's voices.txt, or the text beside a WAV mixed from one
struct {
    std::FILE* out = nullptr;
    uint64_t frames = 0;   // of the WAV it goes with
    std::string listener;  // as last written
    std::string text;      // being put together
    std::string states;    // the effects' first words, as last written
    std::vector<std::string> effects;
} g_voice_list;

// each mix bin before the effects, a file once it has sound
struct {
    std::filesystem::path folder;
    uint32_t frames = 0;
    std::map<uint32_t, dsound::WavFile> files;
} g_bin_files;

// samples as the title had them
struct SavedSound {
    uint16_t tag, channels, bits;
    uint32_t rate;
    std::vector<uint8_t> bytes;
};
using SavedSounds = std::map<std::string, SavedSound>;  // by file
SavedSounds g_saved;
std::map<std::pair<uint64_t, uint32_t>, std::string> g_saved_buffers;  // the file by a hash of the samples and the rate

struct Meter {
    float peak = 0;
    uint32_t past = 0;  // samples at full scale or over it

    void Add(float x) {
        peak = std::max(peak, std::fabs(x));
        past += std::fabs(x) >= 1;
    }
};

// bins/levels.txt, a line a second
struct Meters {
    std::FILE* out = nullptr;
    uint32_t frames = 0;
    Meter bins[kSubmix];
    Meter speakers[audio::kChannels];
    uint32_t least_queue = UINT32_MAX;
    double longest_mix = 0;                // ms
    uint32_t starved = audio::g_starved;  // before this second
} g_meters;

void ListMeters(const char* name, std::span<const Meter> meters) {
    std::fprintf(g_meters.out, " %s", name);
    for (size_t i = 0; i < meters.size(); i++) {
        if (meters[i].peak == 0) continue;
        std::fprintf(g_meters.out, " %u at %.1f", uint32_t(i), 20 * std::log10(double(meters[i].peak)));
        if (meters[i].past) std::fprintf(g_meters.out, " past %u", meters[i].past);
    }
}

void EndSecond() {
    double start = double(g_voice_list.frames - g_meters.frames) / audio::kRate;
    std::fprintf(g_meters.out, "%8.1f", start);
    ListMeters("bins", g_meters.bins);
    ListMeters("| speakers", g_meters.speakers);
    if (!g_remixing) {
        std::fprintf(g_meters.out, " | queue %u ms starved %u longest mix %.2f ms", g_meters.least_queue,
                     audio::g_starved - g_meters.starved, g_meters.longest_mix);
    }
    std::fputc('\n', g_meters.out);
    Meters next;
    next.out = g_meters.out;
    g_meters = next;
}

void OpenMeters(const std::filesystem::path& file) {
    g_meters = {};
    g_meters.out = _wfopen(file.c_str(), L"w");
    if (!g_meters.out) return;
    std::fputs("seconds into the WAV, each mix bin's peak in dB before the effects, then each speaker's after them\n"
               "past: samples at full scale or over it. queue: the least the output had left. mix: a step of 0.67 ms\n",
               g_meters.out);
}

void CloseMeters() {
    if (!g_meters.out) return;
    if (g_meters.frames) EndSecond();
    std::fclose(std::exchange(g_meters.out, nullptr));
}

// a block as it goes out, began: when its mix did
void AddToMeters(const float* mix, uint32_t frames, std::chrono::steady_clock::time_point began) {
    if (!g_meters.out) return;
    for (size_t i = 0; i < size_t(frames) * audio::kChannels; i++) g_meters.speakers[i % audio::kChannels].Add(mix[i]);
    std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - began;
    g_meters.longest_mix = std::max(g_meters.longest_mix, took.count());
    g_meters.least_queue = std::min<uint32_t>(g_meters.least_queue, audio::g_queue_ms);
    g_meters.frames += frames;
    if (g_meters.frames >= audio::kRate) EndSecond();
}

void OpenBins(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    g_bin_files.folder = folder;
    g_bin_files.frames = 0;
    g_bin_files.files.clear();
    OpenMeters(folder / "levels.txt");
}

std::string BinFile(uint32_t bin) {
    static constexpr const char* kNames[] = {
        "front left", "front right", "centre", "sub", "back left", "back right", "crosstalk front left",
        "crosstalk front right", "crosstalk back left", "crosstalk back right", "reverb",
    };
    std::string number = (bin < 10 ? "0" : "") + std::to_string(bin);
    return number + " " + (bin < std::size(kNames) ? kNames[bin] : "send") + ".wav";
}

void AddToBins(const float* bins, uint32_t frames) {
    std::vector<float> samples(frames);
    for (uint32_t bin = 0; bin < kSubmix; bin++) {
        for (uint32_t i = 0; i < frames; i++) samples[i] = bins[size_t(i) * kBins + bin];
        bool sound = std::any_of(samples.begin(), samples.end(), [](float x) { return x != 0; });
        if (!sound && !g_bin_files.files.contains(bin)) continue;
        auto [file, added] = g_bin_files.files.try_emplace(bin);
        if (added) file->second.OpenBin(g_bin_files.folder / BinFile(bin), g_bin_files.frames);
        file->second.AddBin(samples.data(), frames);
        for (float x : samples) g_meters.bins[bin].Add(x);
    }
    g_bin_files.frames += frames;
}

void OpenVoiceList(const std::filesystem::path& file) {
    constexpr size_t kBuffer = 1 << 20;  // the output thread writes it
    std::FILE* out = _wfopen(file.c_str(), L"w");
    g_voice_list = {};
    g_voice_list.out = out;
    if (!out) return;
    std::setvbuf(out, nullptr, _IOFBF, kBuffer);
    std::fputs("seconds into the WAV, voice, how it plays, again when that changes. Levels are mB unless marked dB\n", out);
    std::fputs("bins: 0 1 front, 2 centre, 3 sub, 4 5 back, 6 7 crosstalk front, 8 9 crosstalk back, 10 reverb, ", out);
    std::fputs("11 to 30 effect sends, 31 submix\n", out);
    g_saved.clear();
    g_saved_buffers.clear();
    for (auto& [obj, v] : g_voices) {
        v.shown = {};
        v.called = true;
        v.started = v.playing;
        v.file.clear();
    }
}

void CloseVoiceList() {
    if (g_voice_list.out) std::fclose(std::exchange(g_voice_list.out, nullptr));
}

bool IsIdle(const Voice& v) { return v.stream ? !v.active : !v.playing; }

bool HasSamples(const Voice& v) {
    if (v.mix_in || v.effect_bin || v.host) return true;
    if (v.stream) return mem::IsCommitted(v.packets.front().data);
    return v.data && mem::IsCommitted(v.data + v.play_start + BytesOf(v, uint32_t(v.pos)));
}

// whether a sound is heard, and why not
std::string_view StateOf(const Voice& v) {
    if (IsIdle(v)) return v.released ? "released" : "stopped";
    if (v.paused) return "paused";
    if (v.sync) return "waits for SynchPlayback";
    if (v.stopped) return "stopped by a hook";
    if (v.stream && v.packets.empty()) return "out of packets";
    if (v.mix_in && !HasSounds(v)) return "waits for a sound sent into it";
    if (v.muted && v.muted()) return "muted by a hook";
    if (!HasSamples(v)) return "samples are not in memory";
    const float* gains = &v.gain.bin[0][0];
    bool silent = std::all_of(gains, gains + kRows * kBins, [](float gain) { return gain == 0; });
    return silent ? "playing, silent on every bin" : "playing";
}

const char* KindOf(const Voice& v) {
    if (v.mix_in) return "mix in buffer";
    if (v.effect_bin) return "effect in buffer";
    return v.stream ? "stream" : "buffer";
}

__attribute__((format(printf, 1, 2))) void List(const char* fmt, ...) {
    char part[256];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(part, sizeof(part), fmt, args);
    va_end(args);
    g_voice_list.text += part;
}

void ListNumbers(const char* name, std::span<const float> numbers) {
    List(" %s", name);
    for (float number : numbers) List(" %g", double(number));
}

void ListListener() {
    ListNumbers("position", g_listener);
    ListNumbers("front", g_front);
    ListNumbers("top", g_top);
    ListNumbers("velocity", g_velocity);
    List(" distance factor %g rolloff %g doppler %g", double(g_distance_factor), double(g_rolloff_factor),
         double(g_doppler_factor));
    List("\n     surround %d headphones %d light hrtf %d", IsSurround(), g_headphones, g_light_hrtf);
    ListNumbers("room", g_reverb);
}

// where its samples are and how far it is in them
void ListSource(const Voice& v) {
    if (v.effect_bin) List(" of bin %u", v.effect_bin);
    if (v.mix_in || v.effect_bin) return;
    const char* format = v.bits == 8 ? "8 bit" : "16 bit";
    if (v.tag == 0x69) format = "adpcm";
    List(" %s channels %u rate %u frame %.2f", format, v.channels, v.rate, v.pos);
    if (v.stream) {
        List(" packets %u of %u", uint32_t(v.packets.size()), v.max_packets);
        if (!v.packets.empty()) List(" first %08X bytes %u", v.packets[0].data, v.packets[0].size);
        return;
    }
    List(" memory %08X bytes %u region %u %u", v.data, v.bytes, v.play_start, v.play_len);
    if (v.looping) List(" loop %u %u", v.loop_start, v.loop_len);
}

void ListFilters(const Voice& v) {
    auto hz = [](const dsound::LowPass& f) { return 8000 * std::exp2(double(f.octaves) / 4096); };
    const dsound::LowPass& low_pass = v.filter[0];
    const dsound::Equalizer& equalizer = v.equalizer[0];
    if (v.filtered) List(" low pass %.0f Hz damping %g", hz(low_pass), double(low_pass.damping));
    if (v.equalized) List(" equalizer %.0f Hz gain %g", hz(equalizer.filter), double(equalizer.gain));
    for (const dsound::Lfo& lfo : v.lfo) {
        if (!lfo.Moves()) continue;
        List(" lfo delay %u delta %u", lfo.delay, lfo.delta);
        List(" pitch %d cutoff %d volume %d", lfo.pitch, lfo.cutoff, lfo.volume);
    }
}

std::string RowName(uint32_t row) {
    if (row == kLeftEar) return "left ear";
    if (row == kRightEar) return "right ear";
    if (row == kRoom) return "room";
    return "channel " + std::to_string(row);
}

// the volume the title gave each bin, then what reaches them once everything is counted in
void ListLevels(const Voice& v) {
    List("\n     bins");
    for (uint8_t bin : BinsOf(v)) List(" %u at %d", bin, v.bin_mb[bin]);
    List("\n     heard");
    for (uint32_t row = 0; row < kRows; row++) {
        for (uint32_t bin = 0; bin < kBins; bin++) {
            float gain = v.gain.bin[row][bin];
            if (gain != 0) List(" %s to %u %.1f dB", RowName(row).c_str(), bin, 20 * std::log10(double(gain)));
        }
    }
}

void List3d(const Voice& v) {
    const VoiceData& at = v.data3d;
    List("\n     3d mode %u", v.mode);
    ListNumbers("position", v.p);
    ListNumbers("velocity", v.velocity);
    List(" distances %g %g curve points %u", double(v.min_dist), double(v.max_dist), uint32_t(v.curve.size()));
    List(" distance factor %g rolloff %g doppler %g", double(v.distance_factor), double(v.rolloff_factor),
         double(v.doppler_factor));
    List("\n    ");
    ListNumbers("cone", v.cone);
    List(" angles %u %u outside %d", v.cone_inner, v.cone_outer, v.cone_mb);
    List(" i3dl2 direct %d hf %d room %d hf %d", v.direct_mb, v.direct_hf, v.room_mb, v.room_hf);
    List(" rolloff %g", double(v.room_rolloff));
    List("\n     worked out azimuth %g elevation %g", double(at.azimuth), double(at.elevation));
    List(" distance %d cone %d front %d back %d", at.distance, at.cone, at.front, at.back);
    List(" centre %d front share %d direct %d room %d", at.centre, at.front_share, at.direct, at.room);
    List(" pitch %d filters %u %u", at.pitch, at.direct_filter, at.room_filter);
    if (!v.use_data) List(" levels and pitch not used");
}

void ListVoice(const Voice& v) {
    List(" %s, %s,", KindOf(v), v.shown.state.data());
    ListSource(v);
    List("\n     volume %d headroom %d pitch %d", v.volume_mb, v.headroom_mb, v.pitch);
    List(" played at %.0f Hz", v.speed * audio::kRate);
    List(" envelope stage %u level %.3f", v.envelope.StageNow(), double(v.envelope.LevelNow()));
    if (v.output) List(" sent into %08X", v.output);
    ListFilters(v);
    ListLevels(v);
    if (v.ears) List3d(v);
}

// the title and its library set an effect by its state words
void ListEffects(double seconds) {
    constexpr uint32_t kFirstBytes = 256;
    std::string states;
    for (const Segment& s : g_effect_states) {
        states.append(static_cast<const char*>(HostPtr(s.at)), std::min(s.bytes, kFirstBytes));
    }
    if (states == g_voice_list.states) return;
    g_voice_list.states = std::move(states);
    g_voice_list.effects.resize(g_effect_states.size());
    for (uint32_t i = 0; i < g_effect_states.size(); i++) {
        std::string text = dsp::Describe(i, g_effect_states[i].bytes);
        if (text == g_voice_list.effects[i]) continue;
        std::fprintf(g_voice_list.out, "%10.4f effect %u %s\n", seconds, i, text.c_str());
        g_voice_list.effects[i] = std::move(text);
    }
}

// whether a sound plays another way than voices.txt last said. What the title sets on a stopped one waits for its start
bool HasNews(Voice& v) {
    Shown now = {StateOf(v), v.packets.empty() ? 0 : v.packets.front().data, v.envelope.StageNow(), v.data3d};
    Shown last = std::exchange(v.shown, now);
    if (now.state != last.state) return true;
    if (IsIdle(v)) return false;
    bool moved = std::memcmp(&now.data3d, &last.data3d, sizeof(VoiceData)) != 0;
    return v.called || moved || now.packet != last.packet || now.stage != last.stage;
}

// pages that are gone read as zeros
std::vector<uint8_t> ReadGuest(uint32_t at, uint32_t bytes) {
    std::vector<uint8_t> out(bytes);
    for (uint32_t done = 0; done < bytes;) {
        uint32_t part = std::min(uint32_t(mem::kPage - (at + done) % mem::kPage), bytes - done);
        if (mem::IsCommitted(at + done)) std::memcpy(&out[done], HostPtr(at + done), part);
        done += part;
    }
    return out;
}

std::string AddFile(const Voice& v, uint32_t at) {
    char base[24];
    std::snprintf(base, sizeof(base), "%s_%08X", v.stream ? "stream" : "buffer", at);
    std::string file = std::string(base) + ".wav";
    for (int n = 2; g_saved.contains(file); n++) file = std::string(base) + "_" + std::to_string(n) + ".wav";
    g_saved[file] = {v.tag, v.channels, v.bits, v.rate, {}};
    return file;
}

void ListFile(const Voice& v, const std::string& file) {
    double seconds = double(g_voice_list.frames) / audio::kRate;
    std::fprintf(g_voice_list.out, "%10.4f %08X starts %s\n", seconds, v.obj, file.c_str());
}

// as they are at its start, a title may write on while it plays
void SaveBuffer(const Voice& v) {
    if (v.stream || v.mix_in || v.effect_bin || !v.data) return;
    uint32_t at = v.data + v.play_start;
    std::vector<uint8_t> bytes = ReadGuest(at, v.play_len);
    std::string& file = g_saved_buffers[{dsound::Hash(bytes), v.rate}];
    if (file.empty()) {
        file = AddFile(v, at);
        g_saved[file].bytes = std::move(bytes);
    }
    ListFile(v, file);
}

// a stream's packets one after the other, each once it has played
void SavePacket(Voice& v, const Packet& pk) {
    if (!g_voice_list.out) return;
    auto last = g_saved.find(v.file);
    bool same = last != g_saved.end() && last->second.tag == v.tag && last->second.channels == v.channels &&
                last->second.bits == v.bits && last->second.rate == v.rate;
    if (!same) {
        v.file = AddFile(v, v.obj);
        ListFile(v, v.file);
    }
    std::vector<uint8_t> bytes = ReadGuest(pk.data, pk.size);
    std::vector<uint8_t>& all = g_saved[v.file].bytes;
    all.insert(all.end(), bytes.begin(), bytes.end());
}

std::vector<int16_t> DecodeAll(const SavedSound& s) {
    uint32_t channels = std::min<uint32_t>(s.channels, kMaxChannels);
    size_t block_bytes = 36 * size_t(s.channels);
    std::vector<int16_t> out;
    int16_t block[65 * kMaxChannels];
    for (size_t at = 0; at + block_bytes <= s.bytes.size(); at += block_bytes) {
        DecodeBlock(&s.bytes[at], int(channels), block);
        out.insert(out.end(), block, block + 64 * channels);
    }
    return out;
}

void WriteSounds(const SavedSounds& sounds, const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    for (const auto& [file, s] : sounds) {
        if (s.tag != 0x69) {
            dsound::WriteWav(folder / file, s.channels, s.rate, s.bits, std::as_bytes(std::span(s.bytes)));
            continue;
        }
        std::vector<int16_t> samples = DecodeAll(s);
        dsound::WriteWav(folder / file, s.channels, s.rate, 16, std::as_bytes(std::span(samples)));
    }
}

// after a block
void ListVoices(uint32_t frames) {
    double seconds = double(g_voice_list.frames) / audio::kRate;
    std::string& text = g_voice_list.text;
    text.clear();
    ListListener();
    if (text != g_voice_list.listener) {
        std::fprintf(g_voice_list.out, "%10.4f listener%s\n", seconds, text.c_str());
        g_voice_list.listener = text;
    }
    ListEffects(seconds);
    for (auto& [obj, v] : g_voices) {
        if (std::exchange(v.started, false)) SaveBuffer(v);
        if (!HasNews(v)) continue;
        v.called = false;
        text.clear();
        ListVoice(v);
        std::fprintf(g_voice_list.out, "%10.4f %08X%s\n", seconds, obj, text.c_str());
    }
    g_voice_list.frames += frames;
}

// the console's frame: a pass of the voices, then the effects
void MixVoices(float* bins) {
    std::vector<Voice*> sent;
    for (auto& [obj, v] : g_voices) {
        if (v.leaving && v.stream) CutStream(v, v.stay_silent);
        v.leaving = false;
        if (v.mix_in || !IsHeard(v)) continue;
        if (v.output) sent.push_back(&v);
        else MixVoice(v, bins);
    }
    for (auto& [obj, v] : g_voices) {
        if (v.mix_in) MixGroup(v, sent, bins);
    }
}
void RunEffects(float* bins) {
    if (g_voice_list.out) AddToBins(bins, kFrame);
    if (dsp::Loaded() && !g_own_effects) dsp::Run(bins, kFrame);
}
void Mix(float* bins) {
    RepeatRoom();
    MixVoices(bins);
    RunEffects(bins);
}

// The same for a block heard through the level: the voices' passes first, then what the acoustics make of them whole,
// then the effects' passes. A sound that plays the effects' last pass needs them step by step, so with one of those the
// acoustics rest
bool CanMixLevel() {
    return std::none_of(g_voices.begin(), g_voices.end(), [](const auto& v) { return v.second.effect_bin && IsHeard(v.second); });
}
void MixLevel(float* bins) {
    g_far_n = audio::acoustics::Far(g_far_pos, g_far_open, g_far_reach);
    g_block.id++;
    g_block.on = true;
    for (g_block.at = 0; g_block.at < kBlock; g_block.at += kFrame) MixVoices(&bins[size_t(g_block.at) * kBins]);
    g_block.on = false;
    g_block.at = 0;
    for (auto& [obj, v] : g_voices) {
        if (v.heard.block == g_block.id) FinishHeard(v, bins);
    }
    MixFar(bins, kBlock);
    MixSpeakers(bins, kBlock);
    MixOwnPlaces(bins, kBlock);
    MixTest(bins, kBlock);
}

// XBE_ACOUSTICS_LOG: where in the chain the mix is, once a second (a nave fell silent with its room on, 11 Nov 2026)
struct ChainLog {
    bool on = [] {
        const char* v = std::getenv("XBE_ACOUSTICS_LOG");
        return v && *v && std::strcmp(v, "0") != 0;
    }();
    uint32_t blocks = 0, voices = 0;
    float peak[5] = {};  // voices, after the effects image, sent to the room, the room's answer, out

    void Add(int at, const float* x, size_t n, size_t stride) {
        for (size_t i = 0; on && i < n; i++) peak[at] = std::max(peak[at], std::fabs(x[i * stride]));
    }
    void EndBlock(float duck) {
        if (!on || ++blocks < audio::kRate / kBlock) return;
        auto db = [](float x) { return double(20 * std::log10(std::max(x, 1e-10f))); };
        LOGR("dsound: the last second's peaks: voices %.1f dB (%u voices a block), after the effects image %.1f, sent "
             "to the room %.1f, its answer %.1f (giving way to %.2f), out %.1f",
             db(peak[0]), voices / blocks, db(peak[1]), db(peak[2]), db(peak[3]), double(duck), db(peak[4]));
        blocks = voices = 0;
        std::fill(std::begin(peak), std::end(peak), 0.0f);
    }
};

// frames: a multiple of kFrame, kBlock for a block heard through the level
void RenderSteps(float* out, uint32_t frames, bool level) {
    auto began = std::chrono::steady_clock::now();
    static std::vector<float> bins;  // the output thread alone renders
    bins.assign(size_t(frames) * kBins, 0.0f);
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (dsound::g_capture) CaptureSources();
    static bool surround = IsSurround();
    if (surround != IsSurround()) {  // the player changed the speakers
        surround = !surround;
        for (auto& [obj, v] : g_voices) v.changed = true;
        ApplyToAll();
    }
    if (!g_remixing) TakeHearing();
    static ChainLog chain;
    level = level && CanMixLevel();
    g_room_send.assign(frames, 0.0f);
    // the place's background (audio/beds.h): its single sounds are answered by the room too
    static std::vector<float> beds;
    beds.assign(size_t(frames) * 2, 0.0f);
    if (!g_remixing) audio::beds::Mix(beds.data(), g_room_send.data(), frames);
    // the level's own rooms answer the 3D sounds in place of the title's reverb
    dsp::StandDown(level && audio::acoustics::Room());
    if (level) {
        MixLevel(bins.data());
        chain.Add(0, bins.data(), bins.size(), 1);  // every bin: 3D voices reach the speakers through the image
        for (uint32_t i = 0; i < frames; i += kFrame) {
            RepeatRoom();
            RunEffects(&bins[size_t(i) * kBins]);
        }
    } else {
        for (uint32_t i = 0; i < frames; i += kFrame) Mix(&bins[size_t(i) * kBins]);
    }
    EndHostVoices();
    if (g_mix_hook) g_mix_hook(bins.data(), frames);
    // the speaker bins in their order, without an effects image nothing has cut them yet
    static_assert(kFrontLeft == 0 && kBackRight + 1 == audio::kChannels);
    for (uint32_t i = 0; i < frames; i++) {
        const float* speakers = &bins[size_t(i) * kBins];
        float* to = &out[size_t(i) * audio::kChannels];
        std::transform(speakers, speakers + audio::kChannels, to, audio::CutAtFullScale);
    }
    if (level) {
        static std::vector<float> answer[2];
        static Duck duck;
        for (std::vector<float>& side : answer) side.assign(frames, 0.0f);
        chain.Add(1, &bins[kFrontLeft], frames, kBins);
        chain.Add(1, &bins[kFrontRight], frames, kBins);
        if (audio::acoustics::RoomAnswer(g_room_send.data(), g_front, g_top, answer[0].data(), answer[1].data(), frames)) {
            AddAnswer(duck, answer[0].data(), answer[1].data(), out, frames);
        } else {
            duck = Duck{};
        }
        chain.Add(2, g_room_send.data(), frames, 1);
        for (const std::vector<float>& side : answer) chain.Add(3, side.data(), frames, 1);
        chain.Add(4, out, size_t(frames) * audio::kChannels, 1);
        for (const auto& [obj, v] : g_voices) chain.voices += v.heard.block == g_block.id;
        chain.EndBlock(duck.gain);
    }
    for (uint32_t i = 0; i < frames; i++) {
        float* speakers = &out[size_t(i) * audio::kChannels];
        speakers[kFrontLeft] = audio::CutAtFullScale(speakers[kFrontLeft] + beds[size_t(i) * 2]);
        speakers[kFrontRight] = audio::CutAtFullScale(speakers[kFrontRight] + beds[size_t(i) * 2 + 1]);
    }
    if (dsound::g_capture) dsound::g_capture.AddBlock(out, frames);
    if (g_voice_list.out) ListVoices(frames);
    AddToMeters(out, frames, began);
}

// frames: a multiple of kFrame. With the acoustics on, kBlock of them are made at once and handed out as they are asked
// for
void Render(float* out, uint32_t frames) {
    static std::vector<float> block;  // the output thread alone renders
    static uint32_t given = 0;
    if (g_remixing) return RenderSteps(out, frames, false);
    for (uint32_t done = 0; done < frames;) {
        uint32_t left = uint32_t(block.size() / audio::kChannels) - given;
        if (!left && !audio::acoustics::On() && !audio::acoustics::Headphones()) {
            block.clear();
            given = 0;
            return RenderSteps(&out[size_t(done) * audio::kChannels], frames - done, false);
        }
        if (!left) {
            block.resize(size_t(kBlock) * audio::kChannels);
            RenderSteps(block.data(), kBlock, true);
            given = 0;
            left = kBlock;
        }
        uint32_t part = std::min(left, frames - done);
        std::copy_n(&block[size_t(given) * audio::kChannels], size_t(part) * audio::kChannels,
                    &out[size_t(done) * audio::kChannels]);
        given += part;
        done += part;
    }
}

void PrintDone(const Done& d);

void Tell(X86Context& ctx, const Done& d) {
    PrintDone(d);
    if (d.packet.completed_ptr) W32(d.packet.completed_ptr, d.packet.size);
    if (d.packet.status_ptr) W32(d.packet.status_ptr, d.status);
    if (d.callback) {
        CallGuest(ctx, d.callback, {d.context, d.packet.context, d.status});
    } else if (d.packet.context) {
        if (ObjectRef e = FromHandle(d.packet.context)) SetEvent(*e);
    }
}

// Full HRTF 1 and light 2 give the centre bin nothing, 3 and 4 a share. The call that picks one stores that number
// last. Older builds number their only two 0 and 1.
bool SharesCentre(uint32_t pick, uint32_t without) {
    constexpr uint32_t kSecondCall = 9;
    constexpr uint8_t kCall = 0xE8;
    constexpr uint16_t kStore = 0x05C7;  // mov dword [address], number
    constexpr uint32_t kStoreBytes = 10;
    int64_t call = g_image->Offset(pick);
    if (call < 0 || g_image->file[size_t(call) + kSecondCall] != kCall) return true;
    int64_t at = g_image->Offset(pick + kSecondCall + 5 + g_image->U32(uint32_t(call) + kSecondCall + 1));
    uint32_t number = 0;
    for (; at >= 0 && uint16_t(g_image->U32(uint32_t(at))) == kStore; at += kStoreBytes) {
        number = g_image->U32(uint32_t(at) + 6);
    }
    return number != without;
}

// DSI3DL2LISTENER: room, room HF, reflections and reverb are integers
void ReadReverb(const void* listener, float* p) {
    constexpr size_t kFields = 12;
    int32_t whole[kFields];
    std::memcpy(whole, listener, sizeof(whole));
    std::memcpy(p, listener, sizeof(whole));
    for (uint32_t i : {0, 1, 5, 7}) p[i] = float(whole[i]);
}

// the library's own HRTF and listener, a generic room, both out of the title's file
void FindTables() {
    g_hrtf.Find(g_image->file);
    if (g_light_hrtf) g_centre_shares = SharesCentre(SYM(DirectSoundUseLightHRTF), 2);
    const uint8_t* room = dsound::FindTable(g_image->file, sizeof(g_reverb), 0x166FD9A3DAE6406E, 0x327AA872F0B59F06);
    if (room) ReadReverb(room, g_reverb);
    g_reverb_waits = room && XDK_Listener_Unsent;
}

void Start() {
    if (g_started) return;
    g_started = true;
    FindTables();
    audio::StartOutput(Render);
}

int32_t FrequencyToPitch(uint32_t frequency) {
    return int32_t(std::lrint(4096 * std::log2(float(frequency / double(audio::kRate)))));
}

// WAVEFORMATEX
void ReadFormat(Voice& v, uint32_t wfx) {
    if (!wfx) return;
    v.tag = R16(wfx);
    v.channels = std::max<uint16_t>(R16(wfx + 2), 1);
    v.rate = R32(wfx + 4);
    v.pitch = FrequencyToPitch(v.rate);
    v.align = std::max<uint16_t>(R16(wfx + 12), 1);
    v.bits = R16(wfx + 14);
    if (v.tag != 1 && v.tag != 0x69) LOGR_FIRST(8, "dsound: format tag %X not supported", v.tag);
}

// DSMIXBINS: the voice's bins and their volumes
void SetBins(Voice& v, uint32_t mixbins) {
    v.nbins = 0;
    if (!mixbins) {
        for (uint8_t bin : BinsOf(v)) v.bin_mb[bin] = 0;
        return;
    }
    uint32_t n = std::min<uint32_t>(R32(mixbins), 8), pairs = R32(mixbins + 4);
    for (uint32_t i = 0; i < n; i++) {
        v.bin[i] = R32(pairs + i * 8) & 31;
        v.bin_mb[v.bin[i]] = int32_t(R32(pairs + i * 8 + 4));
    }
    v.nbins = uint8_t(n);
}
// volumes only, the bins stay
void SetBinVolumes(Voice& v, uint32_t mixbins) {
    if (!mixbins) return;
    uint32_t n = std::min<uint32_t>(R32(mixbins), 32), pairs = R32(mixbins + 4);
    for (uint32_t i = 0; i < n; i++) v.bin_mb[R32(pairs + i * 8) & 31] = int32_t(R32(pairs + i * 8 + 4));
}
// XDK 3911 mask: bit n is mix bin n, at full volume
void SetBinMask(Voice& v, uint32_t mask) {
    v.nbins = 0;
    for (uint32_t bin = 0; bin < 32 && v.nbins < 8; bin++) {
        if (!(mask >> bin & 1)) continue;
        v.bin[v.nbins++] = uint8_t(bin);
        v.bin_mb[bin] = 0;
    }
}
// XDK 3911 volumes: one per bit of the mask, in bit order
void SetBinMaskVolumes(Voice& v, uint32_t mask, uint32_t volumes) {
    if (!volumes) return;
    for (uint32_t bin = 0; bin < 32; bin++) {
        if (!(mask >> bin & 1)) continue;
        // a 3D sound's list is 6 7 8 9, but its ears play it as 6 8 7 9
        bool swapped = v.ears && (bin == 7 || bin == 8);
        v.bin_mb[swapped ? 15 - bin : bin] = int32_t(R32(volumes));
        volumes += 4;
    }
}
// a 3D voice with none listed: the crosstalk pairs and the reverb
void Set3dBins(Voice& v) {
    static const uint8_t k3dBins[5] = {6, 8, 7, 9, 10};
    v.nbins = 0;
    for (uint8_t bin : k3dBins) {
        v.bin[v.nbins++] = bin;
        v.bin_mb[bin] = 0;
    }
}
// a sound sent into a mix in buffer has the submix bin once a channel, behind its own bins
void AddSubmix(Voice& v) {
    if (!v.output) return;
    int listed = int(std::count(v.bin, v.bin + v.nbins, kSubmix));
    int missing = std::max(std::min<int>(v.channels, kMaxChannels) - listed, 0);
    v.nbins = uint8_t(std::min<int>(v.nbins, 8 - missing));
    for (; missing > 0; missing--) v.bin[v.nbins++] = kSubmix;
}
// the mix bins argument as this library passes it
void SetBinsArg(Voice& v, uint32_t mixbins) {
    if (v.ears && (!mixbins || XDK_MixBins_Mask)) Set3dBins(v);  // 3911 gives a 3D voice no choice
    else if (XDK_MixBins_Mask) SetBinMask(v, mixbins);
    else SetBins(v, mixbins);
    AddSubmix(v);
}
constexpr uint32_t kMixBinVolumeArgs = XDK_MixBins_Mask ? 3 : 2;  // 3911 adds the volume array
// The library copies only the dwords whose flag is set: 1 [1], 2 [2], 4 [3,4], 8 [5,6], 0x10 [7,8], 0x20 [9],
// 0x40 [10,11], 0x80 [12,13]
void ReadVoiceData(Voice& v, uint32_t data) {
    static const uint8_t kFirst[8] = {1, 2, 3, 5, 7, 9, 10, 12};
    static const uint8_t kCount[8] = {1, 1, 2, 2, 2, 1, 2, 2};
    uint32_t flags = R32(data);
    if (!v.has_data) flags &= 0x40;
    for (uint32_t bit = 0; bit < 8; bit++) {
        uint32_t at = kFirst[bit] * 4;
        if (flags >> bit & 1) std::memcpy(reinterpret_cast<char*>(&v.data3d) + at, HostPtr(data + at), kCount[bit] * 4);
    }
}

// DSVOICEPROPS: the mix bins and their slots' volumes (unused pairs bin -1 at -10000), pitch, the 3D voice data
void WriteVoiceProps(const Voice& v, uint32_t props) {
    constexpr uint32_t kPairs = 8;
    Place place = Locate(v);
    std::span<const uint8_t> bins = BinsOf(v);
    // as the slot's register has it, 12 bits in 1/64 dB. The library asks the sound's first voice alone
    auto volume = [&](uint32_t slot) {
        constexpr uint32_t kMost = 0xFFF;
        uint32_t down = kMost;
        if (slot < SlotsAVoice(v)) down = std::min(uint32_t(-SlotVolume(v, place, bins[slot])) * 64 / 100, kMost);
        return -int32_t(down * 100 / 64);
    };
    W32(props, uint32_t(bins.size()));
    for (uint32_t i = 0; i < kPairs; i++) {
        bool used = i < bins.size();
        W32(props + 4 + i * 8, used ? bins[i] : 0xFFFFFFFFu);
        W32(props + 8 + i * 8, uint32_t(used ? volume(i) : kSilent));
    }
    VoiceData at = v.use_data ? v.data3d : VoiceData();
    const int32_t values[5] = {at.distance, at.cone, at.pitch, at.direct, at.room};
    W32(props + 0x44, uint32_t(PitchOf(v, place)));
    for (uint32_t i = 0; i < 5; i++) W32(props + 0x48 + i * 4, uint32_t(values[i]));
}

// mB, none for a 3D voice and a mix in or effect in buffer
int32_t DefaultHeadroom(uint32_t flags) { return flags & 0x382010 ? 0 : 600; }

// recorded calls

bool IsQuery(std::string_view name) {
    return name.starts_with("Get") || name == "Lock" || name == "Unlock" || name == "AddRef" || name == "Release";
}

// a call whose last one still counts, the others say what to do now
bool IsSetting(std::string_view name) {
    return name.starts_with("Create") || name.starts_with("Set") || name.starts_with("Use") ||
           name.starts_with("Enable");
}

// DSMIXBINS and its pairs; a 3911 mask points at nothing
void CopyMixBins(dsound::Call& call, uint32_t mixbins) {
    if (XDK_MixBins_Mask || !mixbins) return;
    call.Copy(mixbins, 8);
    call.Copy(R32(mixbins + 4), std::min<uint32_t>(R32(mixbins), 32) * 8);
}

// clears part of the structure copied first: a remix has no title to call back
void ClearCopy(dsound::Call& call, uint32_t at, uint32_t bytes) {
    if (!call.memory.empty()) std::memset(&call.memory[0].bytes[at], 0, bytes);
}

// the guest memory a call's arguments point at
void CopyPointed(dsound::Call& call) {
    struct Structure {
        std::string_view call;
        uint32_t bytes;
    };
    static constexpr Structure kSecondArgument[] = {
        {"SetFilter", 24}, {"SetEG", 40}, {"SetLFO", 24}, {"SetFormat", 20}, {"SetI3DL2Source", 36},
        {"SetI3DL2Listener", 48}, {"SetEffect", 52}, {"Set3DVoiceData", 56}, {"Process", 20},
        {"CreateBuffer", 24}, {"CreateStream", 24},
    };
    constexpr uint32_t kFormatBytes = 20;  // WAVEFORMATEX and the ADPCM block length
    uint32_t at = call.args[1];
    for (const Structure& s : kSecondArgument) {
        if (call.name == s.call) call.Copy(at, s.bytes);
    }
    if (call.name == "SetAllParameters") call.Copy(at, call.object ? 0x4C : 0x40);  // DS3DBUFFER, DS3DLISTENER
    if (call.name == "SetRolloffCurve") call.Copy(at, std::min<uint32_t>(call.args[2], 64) * 4);
    if (call.name == "SetMixBins" || call.name == "SetMixBinVolumes") CopyMixBins(call, at);
    if (call.name == "SetMixBinVolumes" && XDK_MixBins_Mask) call.Copy(call.args[2], uint32_t(std::popcount(at)) * 4);
    if (call.name == "Process") ClearCopy(call, 8, 12);  // completed size, status, event
    if (call.name == "CreateBuffer") {
        call.Copy(R32(at + 12), kFormatBytes);
        CopyMixBins(call, R32(at + 16));
    }
    if (call.name == "CreateStream") {
        ClearCopy(call, 12, 8);  // callback, context
        call.Copy(R32(at + 8), kFormatBytes);
        CopyMixBins(call, R32(at + 20));
    }
}

// the part of a setting a call changes, one on another part leaves it
uint32_t PartOf(const dsound::Call& call) {
    if (call.name == "SetMixBinHeadroom") return call.args[1];
    if (call.name == "SetEffect") return call.args[0];
    if (call.name == "Set3DVoiceData" || call.name == "SetEG" || call.name == "SetLFO") return R32(call.args[1]);
    if (call.name != "SetMixBinVolumes" || !call.args[1]) return 0;
    if (XDK_MixBins_Mask) return call.args[1];
    uint32_t bins = 0;
    uint32_t count = std::min<uint32_t>(R32(call.args[1]), 32);
    uint32_t pairs = R32(call.args[1] + 4);
    for (uint32_t i = 0; i < count; i++) bins |= 1u << (R32(pairs + i * 8) & 31);
    return bins;
}

// before the call is made: writes it to the running capture and keeps a setting for the next one. Answer takes what it
// returns
std::optional<dsound::Call> RecordCall(std::vector<Setting>& settings, std::string_view name, uint32_t object,
                                       const uint32_t* a, uint32_t count) {
    bool setting = IsSetting(name);
    if (!setting && !dsound::g_capture) return std::nullopt;
    dsound::Call call;
    call.name = name;
    call.object = object;
    call.count = count;
    std::copy_n(a, count, call.args.begin());
    if (IsQuery(name)) return call;
    CopyPointed(call);
    if (dsound::g_capture) dsound::g_capture.Add(call);
    if (setting) {
        uint32_t part = PartOf(call);
        std::erase_if(settings, [&](const Setting& s) { return s.call.name == name && s.part == part; });
        settings.push_back({call, part});
    }
    if (!dsound::g_capture) return std::nullopt;
    return call;
}

// what a call filled in for the title
void CopyFilled(dsound::Call& call) {
    struct Filled {
        std::string_view call;
        uint32_t argument;
        uint32_t bytes;
    };
    static constexpr Filled kFilled[] = {
        {"GetStatus", 1, 4}, {"GetCurrentPosition", 1, 4}, {"GetCurrentPosition", 2, 4}, {"Lock", 3, 4}, {"Lock", 4, 4},
        {"Lock", 5, 4}, {"Lock", 6, 4}, {"GetInfo", 1, 16}, {"GetVoiceProperties", 1, 0x5C}, {"GetCaps", 1, 16},
        {"GetSpeakerConfig", 1, 4},
    };
    for (const Filled& f : kFilled) {
        if (call.name == f.call) call.Copy(call.args[f.argument], f.bytes);
    }
    if (call.name == "GetEffectData" || call.name == "SetEffectData") call.Copy(call.args[3], call.args[4]);
}

// after the call: its line in calls.txt
uint32_t Answer(std::optional<dsound::Call> call, uint32_t result) {
    if (!call) return result;
    if (int32_t(result) >= 0) CopyFilled(*call);
    dsound::g_capture.Print(*call, result);
    return result;
}

// as well, for a call a remix does without
template <class A>
uint32_t Answer(std::string_view name, const A& a, uint32_t count, uint32_t result, uint32_t object = 0) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!dsound::g_capture) return result;
    dsound::Call call;
    call.name = name;
    call.object = object;
    call.count = count;
    for (uint32_t i = 0; i < count; i++) call.args[i] = a[int(i)];
    return Answer(std::move(call), result);
}

void PrintDone(const Done& d) {
    const uint32_t a[4] = {d.voice, d.packet.data, d.packet.size, d.callback};
    Answer("PacketDone", a, 4, d.status, d.voice);
}

// recorded calls by name, for Remix. a[0] is the voice or device, as in the title's call
using VoiceCall = uint32_t (*)(Voice& v, const uint32_t* a);
struct VoiceCallEntry {
    std::string_view name;
    bool stream;
    VoiceCall run;
};
std::vector<VoiceCallEntry>& VoiceCalls() {
    static std::vector<VoiceCallEntry> calls;
    return calls;
}
using DeviceCall = void (*)(const uint32_t* a);
struct DeviceCallEntry {
    std::string_view name;
    DeviceCall run;
};
std::vector<DeviceCallEntry>& DeviceCalls() {
    static std::vector<DeviceCallEntry> calls;
    return calls;
}
struct Listed {
    Listed(std::string_view name, bool stream, VoiceCall run) { VoiceCalls().push_back({name, stream, run}); }
    Listed(std::string_view name, DeviceCall run) { DeviceCalls().push_back({name, run}); }
};

uint32_t CallVoice(std::string_view name, VoiceCall run, const uint32_t* a, uint32_t count) {
    Voice* v = Find(a[0]);
    if (!v) return Answer(name, a, count, kFail, a[0]);
    std::optional<dsound::Call> call = RecordCall(v->settings, name, a[0], a, count);
    if (!IsQuery(name)) v->called = true;
    uint32_t result = run(*v, a);
    return Answer(std::move(call), result);
}

// where a voice is in its sound and its memory, which its settings do not tell
struct Running {
    double pos;
    uint32_t data, bytes, play_start, play_len, loop_start, loop_len;
    uint32_t packets;  // a stream's, {data, size} each after this
    bool playing, looping, paused, sync, active, ending, stopped, released;
};

void CaptureRunning(const Voice& v) {
    Running at = {};
    at.pos = v.pos;
    at.data = v.data;
    at.bytes = v.bytes;
    at.play_start = v.play_start;
    at.play_len = v.play_len;
    at.loop_start = v.loop_start;
    at.loop_len = v.loop_len;
    at.packets = uint32_t(v.packets.size());
    at.playing = v.playing;
    at.looping = v.looping;
    at.paused = v.paused;
    at.sync = v.sync;
    at.active = v.active;
    at.ending = v.ending;
    at.stopped = v.stopped;
    at.released = v.released;
    std::vector<uint32_t> packets;
    for (const Packet& pk : v.packets) packets.insert(packets.end(), {pk.data, pk.size});
    dsound::g_capture.Write(dsound::RecordKind::Voice, v.obj, std::as_bytes(std::span(&at, 1)),
                            std::as_bytes(std::span(packets)));
}

void RestoreRunning(Voice& v, const std::vector<uint8_t>& bytes) {
    Running at;
    if (bytes.size() < sizeof(at)) return;
    std::memcpy(&at, bytes.data(), sizeof(at));
    v.pos = at.pos;
    v.data = at.data;
    v.bytes = at.bytes;
    v.play_start = at.play_start;
    v.play_len = at.play_len;
    v.loop_start = at.loop_start;
    v.loop_len = at.loop_len;
    v.playing = at.playing;
    v.looping = at.looping;
    v.paused = at.paused;
    v.sync = at.sync;
    v.active = at.active;
    v.ending = at.ending;
    v.stopped = at.stopped;
    v.released = at.released;
    v.started = v.playing;
    v.envelope.Settle();
    WorkOut(v);
    v.packets.clear();
    for (size_t k = sizeof(at); k + 8 <= bytes.size(); k += 8) {
        Packet pk = {};
        std::memcpy(&pk.data, &bytes[k], 4);
        std::memcpy(&pk.size, &bytes[k + 4], 4);
        v.packets.push_back(pk);
    }
    ForgetBlocks(v);
}

// the effects image with its states' places: {table, reverb, states, {address, bytes} of each}, then the image
void CaptureEffects() {
    if (g_effects_image.bytes.empty()) return;
    for (const Segment& s : g_effect_states) dsound::g_capture.Keep(s.at, s.bytes);
    std::vector<uint32_t> head = {g_effects_image.table, uint32_t(g_effects_image.reverb)};
    head.push_back(uint32_t(g_effect_states.size()));
    for (const Segment& s : g_effect_states) head.insert(head.end(), {s.at, s.bytes});
    dsound::g_capture.Write(dsound::RecordKind::Effects, 0, std::as_bytes(std::span(head)),
                            std::as_bytes(std::span(g_effects_image.bytes)));
}

void LoadEffects(std::vector<uint8_t> image, uint32_t table, int32_t reverb, std::vector<Segment> states) {
    std::vector<uint32_t> addresses;
    for (const Segment& s : states) addresses.push_back(s.at);
    dsp::Load(image, table, addresses, reverb);
    g_effects_image = {std::move(image), table, reverb};
    g_effect_states = std::move(states);
    if (dsound::g_capture) CaptureEffects();
}

void RestoreEffects(const std::vector<uint8_t>& bytes) {
    uint32_t head[3] = {};
    if (bytes.size() < sizeof(head)) return;
    std::memcpy(head, bytes.data(), sizeof(head));
    size_t image_at = sizeof(head) + size_t(head[2]) * sizeof(Segment);
    if (image_at > bytes.size()) return;
    std::vector<Segment> states(head[2]);
    std::memcpy(states.data(), bytes.data() + sizeof(head), states.size() * sizeof(Segment));
    LoadEffects({bytes.begin() + ptrdiff_t(image_at), bytes.end()}, head[0], int32_t(head[1]), std::move(states));
}

// F4: begins with what the title has set and what plays, or ends the capture
void ToggleCapture() {
    std::unique_lock<std::recursive_mutex> lock(g_lock);
    if (dsound::g_capture) {
        dsound::g_capture.Stop();
        CloseMeters();
        CloseVoiceList();
        SavedSounds sounds = std::exchange(g_saved, {});
        auto bins = std::exchange(g_bin_files.files, {});
        std::filesystem::path folder = dsound::g_capture.Folder() / "sounds";
        lock.unlock();  // the mix goes on while they are written
        bins.clear();
        WriteSounds(sounds, folder);
        return;
    }
    dsound::g_capture.Start(audio::IsSurround());
    if (!dsound::g_capture) return;
    OpenVoiceList(dsound::g_capture.Folder() / "voices.txt");
    OpenBins(dsound::g_capture.Folder() / "bins");
    CaptureEffects();
    auto add = [](const dsound::Call& call) {
        dsound::g_capture.Add(call);
        dsound::g_capture.Print(call);
    };
    dsound::Call commit;
    commit.name = "CommitDeferredSettings";
    if (!g_reverb_waits) add(commit);  // the library's own listener went out before
    for (const Setting& s : g_settings) add(s.call);
    for (const auto& [obj, v] : g_voices) {
        for (const Setting& s : v.settings) add(s.call);
        CaptureRunning(v);
    }
}

void RemixCall(const dsound::Call& call) {
    if (!call.object) {
        for (const DeviceCallEntry& e : DeviceCalls()) {
            if (e.name == call.name) e.run(call.args.data());
        }
        return;
    }
    Voice& v = g_voices[call.object];
    v.obj = call.object;
    v.stream |= call.name == "CreateStream";
    v.called = true;
    for (const VoiceCallEntry& e : VoiceCalls()) {
        if (e.name == call.name && e.stream == v.stream) e.run(v, call.args.data());
    }
}

void PlaceMemory(uint32_t at, const std::vector<uint8_t>& bytes) {
    constexpr uint64_t kGuestSpace = 1ull << 32;
    if (at + uint64_t(bytes.size()) > kGuestSpace || !mem::Commit(at, uint32_t(bytes.size()))) return;
    std::memcpy(HostPtr(at), bytes.data(), bytes.size());
}

// mixes a capture with this build, call by call and block by block as it was first mixed
std::filesystem::path Remix(const std::filesystem::path& capture, std::span<const uint8_t> xbe) {
    dsound::CaptureReader in;
    static xbe::Image image;
    std::string error;
    if (!in.Open(capture) || !mem::Init() || !image.Parse({xbe.begin(), xbe.end()}, error)) {
        LOGE("sound capture: %s cannot be mixed", capture.string().c_str());
        return {};
    }
    kernel::g_base = mem::Base();
    kernel::g_image = &image;
    g_remixing = true;
    g_remix_surround = in.Surround();
    FindTables();
    dsp::FindNumbers(xbe);
    std::filesystem::path file;
    for (int n = 2; file.empty() || std::filesystem::exists(file); n++) {
        file = capture.parent_path() / ("mix " + std::to_string(n) + ".wav");
    }
    dsound::WavFile wav;
    if (!wav.Open(file, g_remix_surround)) return {};
    OpenVoiceList(std::filesystem::path(file).replace_extension(".txt"));
    OpenBins(file.parent_path() / (file.stem().string() + " bins"));
    std::vector<float> mix;
    for (dsound::Record r; in.Next(r);) {
        uint32_t at = r.head.at;
        switch (r.head.kind) {
            case dsound::RecordKind::Memory: PlaceMemory(at, r.bytes); break;
            case dsound::RecordKind::Call: RemixCall(dsound::ReadCall(r)); break;
            case dsound::RecordKind::Voice:
                if (Voice* v = Find(at)) RestoreRunning(*v, r.bytes);
                break;
            case dsound::RecordKind::End: g_voices.erase(at); break;
            case dsound::RecordKind::Effects: RestoreEffects(r.bytes); break;
            case dsound::RecordKind::Block:
                if (at > audio::kRate || at % kFrame) return {};  // a damaged file
                mix.resize(size_t(at) * audio::kChannels);
                Render(mix.data(), at);
                wav.Add(mix.data(), at);
                break;
        }
    }
    CloseMeters();
    CloseVoiceList();
    g_bin_files.files.clear();
    std::filesystem::path sounds = capture.parent_path() / "sounds";
    if (!std::filesystem::exists(sounds)) WriteSounds(g_saved, sounds);
    LOGR("sound capture: mixed again to %s", file.string().c_str());
    return file;
}

[[maybe_unused]] const bool g_capture_ready = [] {
    dsound::g_toggle_capture = ToggleCapture;
    dsound::g_remix = Remix;
    return true;
}();

// memory the library makes for a buffer's samples; a remix has the title's, placed by the capture
void MakeSamples(Voice& v, uint32_t bytes) {
    if (!g_remixing) v.owned = mem::AllocContiguous(bytes, 0, 0xFFFFFFFF, 4);
    v.data = v.owned;
}
void FreeSamples(Voice& v) {
    if (v.owned) mem::FreeContiguous(v.owned);
    v.owned = 0;
}

void EndVoice(Voice& v);

// what the library has of the chip's voices, without its own (XDK 5659 0x1EF5D1, 0x1EF5DA)
constexpr int32_t kPlainVoices = XDK_MixBins_Mask ? 191 : 188;
constexpr int32_t kEarVoices = 64;
constexpr bool kVoiceWithSamples = XDK_MixBins_Mask;  // XDK 3911: a buffer takes its voices with its samples

struct FreeVoices {
    int32_t plain = kPlainVoices;
    int32_t ears = kEarVoices;
};
FreeVoices CountFree() {
    FreeVoices left;
    for (const auto& [obj, v] : g_voices) {
        left.plain -= v.plain_voices;
        left.ears -= v.ear_voices;
    }
    return left;
}

// one for each pair of channels, false when too few are left. A remix has only sounds that got theirs
bool TakeVoices(Voice& v) {
    if (g_remixing || v.plain_voices || v.ear_voices) return true;
    int32_t all = int32_t(ChipVoices(v));
    FreeVoices left = CountFree();
    int32_t plain = v.ears ? 0 : all;
    if (XDK_Voices_Shared) plain = std::min(plain, left.plain);
    if (plain > left.plain || all - plain > left.ears) return false;
    v.plain_voices = plain;
    v.ear_voices = all - plain;
    return true;
}
void GiveVoices(Voice& v) {
    if (v.deferred) v.plain_voices = v.ear_voices = 0;
}

// for the new format's channels
uint32_t RetakeVoices(Voice& v) {
    if (!v.plain_voices && !v.ear_voices) return 0;
    v.plain_voices = v.ear_voices = 0;
    return TakeVoices(v) ? 0 : kInvalidCall;
}

uint32_t ReleaseBuffer(Voice& v) {
    if (--v.refs > 0 || g_remixing) return uint32_t(v.refs);  // a remix ends voices from its capture
    FreeSamples(v);
    EndVoice(v);
    return 0;
}

// sends a sound into a mix in buffer, 0 for none. It stops, leaves its own bins and keeps the buffer alive
uint32_t SetOutput(Voice& v, uint32_t to) {
    Voice* group = Find(to);
    if (to == v.output || (group && !group->mix_in)) return 0;
    if (group) group->refs++;
    uint32_t last = v.output;
    if (!last) v.output = to;  // a playing sound stops as one of its first group already
    if (v.playing) {
        EndBuffer(v);
        v.looping = false;
        v.leaving = true;
    }
    v.output = to;
    if (to) {
        v.nbins = 0;
        AddSubmix(v);
        v.bin_mb[kSubmix] = LevelOf(1.0f / v.channels);
    }
    if (Voice* old = Find(last)) ReleaseBuffer(*old);
    return 0;
}

void EndVoice(Voice& v) {
    SetOutput(v, 0);
    uint32_t obj = v.obj;
    if (dsound::g_capture) dsound::g_capture.Write(dsound::RecordKind::End, obj);
    g_voices.erase(obj);
    audio::acoustics::Forget(obj);
    mem::FreeSystem(obj);
}

// (this, DSBUFFERDESC): size, flags, bytes, format, mix bins
uint32_t CreateBuffer(Voice& v, const uint32_t* a) {
    uint32_t desc = a[1];
    uint32_t flags = R32(desc + 4);
    uint32_t bytes = R32(desc + 8);
    v.mix_in = flags & 0x2000;  // DSBCAPS_MIXIN
    if (flags & 0x180000) v.effect_bin = R32(desc + 20);  // DSBCAPS_FXIN, DSBCAPS_FXIN2
    if (!v.mix_in && !v.effect_bin) ReadFormat(v, R32(desc + 12));
    v.is3d = flags & 0x10;              // DSBCAPS_CTRL3D
    v.ears = flags & kEarsFlags;
    v.deferred = flags & 0x40000;       // DSBCAPS_LOCDEFER
    v.has_data = v.use_data = flags & kDataFlags;
    v.mute_past_max = flags & 0x20000;  // DSBCAPS_MUTE3DATMAXDISTANCE
    bool later = v.deferred || (kVoiceWithSamples && !bytes && !v.mix_in && !v.effect_bin);
    if (!later && !TakeVoices(v)) return kInvalidCall;
    SetBinsArg(v, R32(desc + 16));
    v.headroom_mb = DefaultHeadroom(flags);
    if (bytes) {
        MakeSamples(v, bytes);
        v.bytes = v.play_len = v.loop_len = bytes;
        if (dsound::g_capture) CaptureRunning(v);
    }
    return 0;
}
const Listed kListCreateBuffer("CreateBuffer", false, CreateBuffer);

uint32_t NewBuffer(uint32_t desc, uint32_t out) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Start();
    uint32_t obj = mem::AllocSystem(0x40);
    std::memset(HostPtr(obj), 0, 0x40);
    g_voices[obj].obj = obj;
    const uint32_t a[2] = {obj, desc};
    if (uint32_t error = CallVoice("CreateBuffer", CreateBuffer, a, 2)) {
        EndVoice(g_voices[obj]);
        return error;
    }
    W32(out, obj);
    return 0;
}

// the effect's state segment when offset and size lie inside it, else 0
uint32_t EffectState(uint32_t effect, uint32_t offset, uint32_t size) {
    if (effect >= g_effect_states.size()) return 0;
    const Segment& state = g_effect_states[effect];
    if (offset > state.bytes || size > state.bytes - offset) return 0;
    return state.at;
}

float F32(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

}  // namespace

// device

// DSOUND objects are the host's; .XTLID names linked exports that would still run console code on them
static void AuditExports() {
    static const uint32_t handled[] = {
        SYM(DirectSoundCreate), SYM(IDirectSound_Release), SYM(DirectSoundUseFullHRTF), SYM(DirectSoundUseLightHRTF),
        SYM(IDirectSound_GetSpeakerConfig), SYM(IDirectSound_GetCaps), SYM(IDirectSoundBuffer_SetMode),
        SYM(IDirectSoundBuffer_SetDopplerFactor), SYM(IDirectSoundBuffer_SetRolloffFactor),
        SYM(IDirectSoundBuffer_SetDistanceFactor), SYM(IDirectSoundBuffer_SetConeAngles),
        SYM(IDirectSoundBuffer_SetConeOrientation), SYM(IDirectSoundBuffer_SetConeOutsideVolume),
        SYM(IDirectSound_SetEffectData), SYM(IDirectSound_EnableHeadphones), SYM(IDirectSound_SetMixBinHeadroom),
        SYM(IDirectSound_CommitDeferredSettings), SYM(IDirectSound_SetDopplerFactor), SYM(IDirectSound_SetRolloffFactor),
        SYM(IDirectSound_SetDistanceFactor), SYM(IDirectSound_SetVelocity), SYM(IDirectSound_SetI3DL2Listener),
        SYM(IDirectSound_SetPosition), SYM(IDirectSound_SetOrientation), SYM(IDirectSound_SynchPlayback), SYM(DirectSoundDoWork),
        SYM(IDirectSound_DownloadEffectsImage), SYM(IDirectSound_GetEffectData), SYM(IDirectSound_CommitEffectData),
        SYM(IDirectSound_GetOutputLevels), SYM(IDirectSoundBuffer_SetPlayRegion), SYM(IDirectSoundBuffer_SetAllParameters),
        SYM(IDirectSoundBuffer_SetFormat), SYM(IDirectSoundBuffer_SetOutputBuffer), SYM(IDirectSoundBuffer_SetRolloffCurve),
        SYM(IDirectSoundBuffer_StopEx), SYM(IDirectSoundBuffer_Pause), SYM(IDirectSoundBuffer_SetEG),
        SYM(XAudioDownloadEffectsImage), SYM(XAudioSetEffectData), SYM(DirectSoundCreateBuffer),
        SYM(IDirectSound_CreateSoundBuffer),
        SYM(IDirectSoundBuffer_Release), SYM(IDirectSoundBuffer_Unlock), SYM(IDirectSoundBuffer_SetBufferData),
        SYM(IDirectSoundBuffer_Play), SYM(IDirectSoundBuffer_Stop), SYM(IDirectSoundBuffer_SetLoopRegion),
        SYM(IDirectSoundBuffer_GetStatus), SYM(IDirectSoundBuffer_GetCurrentPosition), SYM(IDirectSoundBuffer_SetCurrentPosition),
        SYM(IDirectSoundBuffer_Lock), SYM(IDirectSoundBuffer_SetVolume), SYM(IDirectSoundBuffer_SetFrequency),
        SYM(IDirectSoundBuffer_SetFilter), SYM(IDirectSoundBuffer_SetHeadroom), SYM(IDirectSoundBuffer_SetMixBinVolumes),
        SYM(IDirectSoundBuffer_SetMixBins), SYM(IDirectSoundBuffer_SetMaxDistance), SYM(IDirectSoundBuffer_SetMinDistance),
        SYM(IDirectSoundBuffer_SetPosition), SYM(IDirectSoundBuffer_SetVelocity), SYM(IDirectSoundBuffer_SetI3DL2Source),
        SYM(DirectSoundCreateStream), SYM(CDirectSoundStream_AddRef), SYM(CDirectSoundStream_SetFormat),
        SYM(CDirectSoundStream_Release), SYM(CDirectSoundStream_GetInfo), SYM(CDirectSoundStream_GetStatus),
        SYM(CDirectSoundStream_Process), SYM(CDirectSoundStream_Discontinuity), SYM(CDirectSoundStream_Flush),
        SYM(CDirectSoundStream_FlushEx), SYM(CDirectSoundStream_Pause), SYM(CDirectSoundStream_SetVolume),
        SYM(CDirectSoundStream_SetFrequency), SYM(CDirectSoundStream_SetFilter), SYM(CDirectSoundStream_SetHeadroom),
        SYM(CDirectSoundStream_SetMixBinVolumes), SYM(CDirectSoundStream_SetMixBins), SYM(CDirectSoundStream_SetMaxDistance),
        SYM(CDirectSoundStream_SetMinDistance), SYM(CDirectSoundStream_SetPosition), SYM(CDirectSoundStream_SetVelocity),
        SYM(CDirectSoundStream_SetI3DL2Source), SYM(IDirectSoundStream_SetEG),
        SYM(IDirectSound_CreateSoundStream), SYM(CDirectSoundStream_PauseEx), SYM(CDirectSoundStream_SetRolloffFactor),
        SYM(CDirectSoundStream_SetMode), SYM(CDirectSoundStream_SetConeAngles), SYM(CDirectSoundStream_SetConeOrientation),
        SYM(CDirectSoundStream_SetConeOutsideVolume),
        SYM(IDirectSoundBuffer_AddRef), SYM(IDirectSoundBuffer_GetVoiceProperties),
        SYM(IDirectSoundBuffer_Set3DVoiceData), SYM(IDirectSoundBuffer_Use3DVoiceData),
        SYM(IDirectSoundBuffer_SetPitch), SYM(IDirectSoundBuffer_SetLFO),
        SYM(CDirectSoundStream_GetVoiceProperties), SYM(CDirectSoundStream_Set3DVoiceData),
        SYM(CDirectSoundStream_Use3DVoiceData), SYM(CDirectSoundStream_SetPitch), SYM(CDirectSoundStream_SetLFO),
        SYM(CDirectSoundStream_SetOutputBuffer), SYM(IDirectSound_SetAllParameters), SYM(DirectSoundGetSampleTime)};
    std::string left;
    // the library's own section: the WMA decoder shares the export ids and touches no DSOUND object
    uint32_t lo = 0, hi = 0;
    for (auto& s : g_image->sections)
        if (SYM(DirectSoundCreate) - s.va < s.vsize) lo = s.va, hi = s.va + s.vsize;
    for (auto& s : g_image->sections)
        for (uint32_t o = 0; s.name == ".XTLID" && o + 8 <= std::min(s.vsize, s.rsize); o += 8) {
            uint32_t id = g_image->U32(s.raw + o), va = g_image->U32(s.raw + o + 4);
            auto done = [&](uint32_t f) { return std::find(std::begin(handled), std::end(handled), f) != std::end(handled); };
            // a jmp to a host version is covered by it
            if (id >> 16 != 0xB || va < lo || va >= hi || !dispatch::Find(va) || done(va) ||  // 0xB: DSOUND's library id
                (G<uint8_t>(va) == 0xE9 && done(va + 5 + R32(va + 1))))
                continue;
            char b[24];
            std::snprintf(b, sizeof b, " %05X at %08X", id, va);
            left += b;
        }
    if (!left.empty()) LOGW("dsound: exports running their original code:%s", left.c_str());
}

HLE_STDCALL(DirectSoundCreate, 3) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Start();
    if (!g_ds) {
        AuditExports();
        g_ds = mem::AllocSystem(0x40);
        std::memset(HostPtr(g_ds), 0, 0x40);
    }
    W32(a[1], g_ds);
    return 0;
}
HLE_STDCALL(IDirectSound_Release, 1) { return 0; }
static void UseFullHrtf(const uint32_t*) {
    g_light_hrtf = false;
    g_centre_shares = SharesCentre(SYM(DirectSoundUseFullHRTF), 1);
}
static const Listed kListUseFullHrtf("UseFullHRTF", UseFullHrtf);
HLE_STDCALL(DirectSoundUseFullHRTF, 0) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    std::optional<dsound::Call> call = RecordCall(g_settings, "UseFullHRTF", 0, nullptr, 0);
    UseFullHrtf(nullptr);
    return Answer(std::move(call), 0);
}
// DirectSoundUseLightHRTF runs its own code: it fills the 3D function table XACT's own 3D pass calls

// the APU's 48 kHz sample counter, a 32 bit register that wraps; it stands still with the guest's other clocks
static uint32_t SampleTime() {
    int64_t us = kernel::GuestNs() / 1000;
    return uint32_t(us * (audio::kRate / 1000) / 1000);
}

HLE_STDCALL(DirectSoundGetSampleTime, 0) { return SampleTime(); }

// a title reading the counter register 0xFE80200C itself (XACT's engine clock) gets a [[hook]] calling this,
// on_true past the read
bool ReadSampleTime(X86Context& ctx, uint8_t*) {
    ctx.eax = SampleTime();
    return true;
}
// DSSPEAKER and XC_AUDIO_FLAGS share these values
static uint32_t SpeakerSetting() {
    constexpr uint32_t kStereo = 0;
    constexpr uint32_t kMono = 1;
    constexpr uint32_t kSurroundAc3 = 0x2 | 0x10000;  // surround with Dolby Digital
    if (audio::IsSurround()) return kSurroundAc3;
    if (audio::IsMono()) return kMono;
    return kStereo;
}
HLE_STDCALL(IDirectSound_GetSpeakerConfig, 2) {
    W32(a[1], SpeakerSetting());
    return Answer("GetSpeakerConfig", a, 2, 0);
}
// a title may ask before it makes its DirectSound object, so the output opens here
uint32_t dsound::AudioFlags() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Start();
    return SpeakerSetting();
}
HLE_STDCALL(XGetAudioFlags, 0) { return dsound::AudioFlags(); }
// (this, DSCAPS): free 2D and 3D voices, then buffer SGEs and allocated memory, which the host does not run out of
HLE_STDCALL(IDirectSound_GetCaps, 2) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    FreeVoices left = CountFree();
    W32(a[1], uint32_t(left.plain));
    W32(a[1] + 4, uint32_t(left.ears));
    W32(a[1] + 8, 2046);  // all the library has
    W32(a[1] + 12, 0);
    return Answer("GetCaps", a, 2, 0);
}
// (this, effect, offset, data, size, flags): writes the effect's state
HLE_STDCALL(IDirectSound_SetEffectData, 6) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t state = EffectState(a[1], a[2], a[4]);
    if (!state || !a[3]) return Answer("SetEffectData", a, 6, kInvalidCall);
    std::memcpy(HostPtr(state + a[2]), HostPtr(a[3]), a[4]);
    return Answer("SetEffectData", a, 6, 0);
}

// the listener's and the mix's settings, recorded
#define DEVICE(name, nargs)                                          \
    static void dev_##name(const uint32_t* a);                       \
    static const Listed kList_dev_##name(#name, dev_##name);         \
    HLE_STDCALL(IDirectSound_##name, nargs) {                        \
        uint32_t args[nargs];                                        \
        for (int i = 0; i < nargs; i++) args[i] = a[i];              \
        std::lock_guard<std::recursive_mutex> lock(g_lock);          \
        auto call = RecordCall(g_settings, #name, 0, args, nargs);   \
        dev_##name(args);                                            \
        return Answer(std::move(call), 0);                           \
    }                                                                \
    static void dev_##name([[maybe_unused]] const uint32_t* a)

// a sound follows with its next 3D setting
DEVICE(EnableHeadphones, 2) {
    bool on = a[1] != 0;
    if (on == g_headphones) return;
    g_headphones = on;
    dsp::SetHeadphones(on);
    if (XDK_Listener_Unsent) return;
    g_reverb_waits = true;  // before XDK 5344 the room goes out again and every sound is placed anew
    ApplyToAll();
}
// (this, mix bin, headroom), a mask of bins in XDK 3911
DEVICE(SetMixBinHeadroom, 3) {
    for (uint32_t bin = 0; bin < kBins; bin++) {
        if (XDK_MixBins_Mask ? a[1] >> bin & 1 : a[1] == bin) g_bin_headroom[bin] = a[2] & 7;
    }
}
DEVICE(CommitDeferredSettings, 1) { ApplyToAll(0, g_listener_waits); }
DEVICE(SetDopplerFactor, 3) {
    g_doppler_factor = F32(a[1]);
    ApplyToAll(a[2]);
}
DEVICE(SetRolloffFactor, 3) {
    g_rolloff_factor = F32(a[1]);
    ApplyToAll(a[2]);
}
DEVICE(SetDistanceFactor, 3) {
    g_distance_factor = F32(a[1]);
    ApplyToAll(a[2]);
}
DEVICE(SetVelocity, 5) {
    for (int i = 0; i < 3; i++) g_velocity[i] = F32(a[1 + i]);
    ApplyToAll(a[4]);
}
// (this, DSI3DL2LISTENER, apply)
DEVICE(SetI3DL2Listener, 3) {
    if (!dsp::HasListener()) return;  // the library keeps nothing of it then
    ReadReverb(HostPtr(a[1]), g_reverb);
    g_reverb_waits = true;
    g_room_rolloff = g_reverb[2];
    g_hf_reference = g_reverb[11];
    ApplyToAll(a[2]);
}
DEVICE(SetPosition, 5) {
    for (int i = 0; i < 3; i++) g_ds_listener[i] = F32(a[1 + i]);
    FollowTitle();
    ApplyToAll(a[4]);
}
// (this, DS3DLISTENER, apply): position at +4, velocity, front at +0x1C, top, then distance, rolloff, doppler factor
DEVICE(SetAllParameters, 3) {
    for (int i = 0; i < 3; i++) {
        g_ds_listener[i] = F32(R32(a[1] + 4 + i * 4));
        g_velocity[i] = F32(R32(a[1] + 0x10 + i * 4));
        g_ds_front[i] = F32(R32(a[1] + 0x1C + i * 4));
        g_ds_top[i] = F32(R32(a[1] + 0x28 + i * 4));
    }
    FollowTitle();
    g_distance_factor = F32(R32(a[1] + 0x34));
    g_rolloff_factor = F32(R32(a[1] + 0x38));
    g_doppler_factor = F32(R32(a[1] + 0x3C));
    ApplyToAll(a[2]);
}
DEVICE(SetOrientation, 8) {
    for (int i = 0; i < 3; i++) {
        g_ds_front[i] = F32(a[1 + i]);
        g_ds_top[i] = F32(a[4 + i]);
    }
    FollowTitle();
    ApplyToAll(a[7]);
}
HLE_STDCALL(DirectSoundDoWork, 0) {
    std::unique_lock<std::recursive_mutex> lock(g_lock);
    for (auto& [obj, v] : g_voices) {
        if (!v.playing && !v.leaving && !kVoiceWithSamples) GiveVoices(v);
    }
    // one at a time, a callback may flush or release another stream
    for (size_t left = g_done.size(); left > 0 && !g_done.empty(); left--) {
        Done d = g_done.front();
        g_done.pop_front();
        lock.unlock();
        Tell(ctx, d);
        lock.lock();
    }
    return Answer("DirectSoundDoWork", a, 0, 0);
}
// starts together every voice played or unpaused with the synch playback flag
DEVICE(SynchPlayback, 1) {
    for (auto& [obj, v] : g_voices) v.sync = false;
}

// The descriptor keeps the image's effect list so the title finds its indices. State segments hold the image's plain
// state, which the host effects read (xdk/dsp_image.cpp); code, Y memory and scratch point at zeroed memory.
// loc: DSEFFECTIMAGELOC, the I3DL2 reverb's index first
static uint32_t EffectsDesc(const std::vector<uint8_t>& img, const char* name, uint32_t loc) {
    constexpr int kStateSegment = 1;
    XDK_REQUIRE("dsound", XDK_KEY(EffectsImage_Skip0), XDK_KEY(EffectsImage_Skip1), XDK_KEY(EffectsImage_Desc));
    auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= img.size()) std::memcpy(&v, &img[o], 4); return v; };
    size_t t = XDK_EffectsImage_Desc + size_t(u32(XDK_EffectsImage_Skip0) + u32(XDK_EffectsImage_Skip1)) * 4;
    uint32_t count = std::min<uint32_t>(u32(t), 64);
    LOGI("dsound: effects image %s, %u effects", name, count);
    uint32_t desc = mem::AllocSystem(8 + std::max(count, 1u) * 32);
    W32(desc, count);
    W32(desc + 4, u32(t + 4));
    std::vector<Segment> states;
    for (uint32_t i = 0; i < count; i++) {
        size_t m = t + 8 + i * 32;
        uint32_t d = desc + 8 + i * 32;
        for (int k = 0; k < 4; k++) {
            uint32_t size = u32(m + k * 8 + 4);
            uint32_t seg = mem::AllocSystem(std::max(size, 0x40u));
            std::memset(HostPtr(seg), 0, std::max(size, 0x40u));
            uint32_t at = u32(m + k * 8);
            bool inside = at <= img.size() && size <= img.size() - at;
            if (k == kStateSegment && inside) std::memcpy(HostPtr(seg), img.data() + at, size);
            if (k == kStateSegment) states.push_back({seg, size});
            W32(d + k * 8, seg);
            W32(d + k * 8 + 4, size);
        }
    }
    int32_t reverb = loc ? int32_t(R32(loc)) : -1;
    dsp::FindNumbers(g_image->file);
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    LoadEffects(img, uint32_t(t), reverb, std::move(states));
    return desc;
}

HLE_STDCALL(XAudioDownloadEffectsImage, 4) {
    std::string name = ReadCString(a[0]);
    std::vector<uint8_t> img;
    if (a[2] & 1) {
        for (auto& sec : g_image->sections)
            if (sec.name == name) img.assign(static_cast<uint8_t*>(HostPtr(sec.va)), static_cast<uint8_t*>(HostPtr(sec.va)) + sec.vsize);
    } else {
        ReadGameFile(name, img);
    }
    uint32_t desc = EffectsDesc(img, name.c_str(), a[1]);
    if (a[3]) W32(a[3], desc);
    return Answer("XAudioDownloadEffectsImage", a, 4, 0);
}

// (this, image, size, location, descriptor out): the title loaded the image itself
HLE_STDCALL(IDirectSound_DownloadEffectsImage, 5) {
    std::vector<uint8_t> img(static_cast<uint8_t*>(HostPtr(a[1])), static_cast<uint8_t*>(HostPtr(a[1])) + a[2]);
    uint32_t desc = EffectsDesc(img, "from memory", a[3]);
    if (a[4]) W32(a[4], desc);
    return Answer("DownloadEffectsImage", a, 5, 0);
}
// (this, effect, offset, data, size): reads the effect's state
HLE_STDCALL(IDirectSound_GetEffectData, 5) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t state = EffectState(a[1], a[2], a[4]);
    if (!state || !a[3]) return Answer("GetEffectData", a, 5, kInvalidCall);
    std::memcpy(HostPtr(a[3]), HostPtr(state + a[2]), a[4]);
    return Answer("GetEffectData", a, 5, 0);
}
HLE_STDCALL(IDirectSound_CommitEffectData, 1) { return Answer("CommitEffectData", a, 1, 0); }

// a DSP fraction of 24 bits
static uint32_t Fraction(double x) {
    constexpr double kOne = 1 << 23;
    if (x >= 1) return 0x7FFFFF;
    if (x <= -1) return 0x800000;
    return x >= 0 ? uint32_t(x * kOne) : 0xFFFFFF - uint32_t(-x * kOne);
}

struct PeakFilter {
    float hz, db, q;
};
constexpr uint32_t kEffectWords = 0x1C;  // where an effect's own settings begin in its state
constexpr uint32_t kFilterBytes = 20;
constexpr uint32_t kDistortionBytes = 4 + 2 * kFilterBytes;  // a gain and two filters

// b0, b1, b2, a1, a2, halved
static void WriteFilter(uint32_t at, uint32_t params) {
    PeakFilter f = {F32(R32(params)), F32(R32(params + 4)), F32(R32(params + 8))};
    double w = 2 * std::numbers::pi * f.hz / audio::kRate;
    double gain = std::pow(10.0, f.db / 40.0);
    double alpha = std::sin(w) * std::sinh(0.5 / f.q);
    double scale = 0.5 / (1 + alpha / gain);
    double b1 = -2 * std::cos(w) * scale;
    const double c[5] = {(1 + alpha * gain) * scale, b1, (1 - alpha * gain) * scale, -b1, (alpha / gain - 1) * scale};
    for (uint32_t i = 0; i < 5; i++) W32(at + i * 4, Fraction(c[i]));
}

// XAUDIOFXPARAMS: a type, then the effect's own parameters
enum EffectType : uint32_t { kDistortion = 4, kPeakFilter = 10, kReverb = 12 };
static uint32_t SettingsBytes(uint32_t type) { return type == kDistortion ? kDistortionBytes : kFilterBytes; }

// (effect, params)
static void SetEffect(const uint32_t* a) {
    uint32_t type = R32(a[1]);
    if (type == kReverb) {
        float p[12];
        ReadReverb(HostPtr(a[1] + 4), p);
        dsp::SetReverb(a[0], p);
        return;
    }
    uint32_t state = EffectState(a[0], kEffectWords, SettingsBytes(type));
    if (!state) return;
    if (type == kPeakFilter) {
        WriteFilter(state + kEffectWords, a[1] + 4);
    } else {
        W32(state + kEffectWords, Fraction(F32(R32(a[1] + 4))));
        WriteFilter(state + kEffectWords + 4, a[1] + 8);
        WriteFilter(state + kEffectWords + 4 + kFilterBytes, a[1] + 8 + sizeof(PeakFilter));
    }
}
static const Listed kListSetEffect("SetEffect", SetEffect);

// (effect, params, raw out): the state words it wrote may be asked for
HLE_STDCALL(XAudioSetEffectData, 3) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    const uint32_t args[2] = {a[0], a[1]};
    uint32_t raw = a[2];
    uint32_t type = R32(args[1]);
    if (type != kReverb && type != kPeakFilter && type != kDistortion) return kInvalidCall;
    uint32_t state = EffectState(args[0], kEffectWords, SettingsBytes(type));
    if (!state) return kInvalidCall;
    std::optional<dsound::Call> call = RecordCall(g_settings, "SetEffect", 0, args, 2);
    SetEffect(args);
    Answer(std::move(call), 0);
    if (raw && type != kReverb) {
        W32(raw, type);
        std::memcpy(HostPtr(raw + 4), HostPtr(state + kEffectWords), SettingsBytes(type));
    } else if (raw) {
        LOGR_FIRST(1, "dsound: XAudioSetEffectData gives no raw data for type %u", type);
    }
    return 0;
}
// (this, DSOUTPUTLEVELS out, reset peaks): 16 dwords of meters, silent
HLE_STDCALL(IDirectSound_GetOutputLevels, 3) {
    LOGR_FIRST(1, "dsound: GetOutputLevels has no meters");
    if (a[1]) std::memset(HostPtr(a[1]), 0, 64);
    return Answer("GetOutputLevels", a, 3, 0);
}

// buffers

HLE_STDCALL(DirectSoundCreateBuffer, 2) { return NewBuffer(a[0], a[1]); }
HLE_STDCALL(IDirectSound_CreateSoundBuffer, 4) { return NewBuffer(a[1], a[2]); }

// DSI3DL2BUFFER: direct, direct HF, room, room HF, room rolloff, then obstruction and occlusion, each an HF level and
// the ratio of it that the lows lose too
static void SetSource(Voice& v, uint32_t source) {
    int32_t direct = int32_t(R32(source));
    int32_t direct_hf = int32_t(R32(source + 4));
    int32_t room = int32_t(R32(source + 8));
    v.room_rolloff = F32(R32(source + 0x10));
    double obstruction = int32_t(R32(source + 0x14));
    double obstruction_lf = F32(R32(source + 0x18));
    double occlusion = int32_t(R32(source + 0x1C));
    double occlusion_lf = F32(R32(source + 0x20));
    v.direct_mb = direct + int32_t(float(occlusion * occlusion_lf + obstruction * obstruction_lf));
    v.direct_hf = direct_hf + int32_t(float(occlusion * (1 - occlusion_lf) + obstruction * (1 - obstruction_lf)));
    v.room_mb = room + int32_t(float(occlusion * occlusion_lf));
    v.room_hf = room + int32_t(float(occlusion * (1 - occlusion_lf)));  // the library reads room, not room HF
}

// DSFILTERDESC: mode, the equalizer's Q, then for the left and the right channel cutoff and damping, or the
// equalizer's centre and gain
static uint32_t SetFilter(Voice& v, uint32_t desc) {
    if (!desc) return 0;  // null sends the last one again
    enum Mode { kLowPass = 1, kEqualizer = 2, kBoth = 3 };  // on a 3D voice 3 is its I3DL2 filters alone
    uint32_t mode = R32(desc) & 3;
    bool mono = v.channels == 1 && !v.ears;  // its equalizer has the right channel's numbers
    bool both = mode == kBoth && mono;
    v.filtered = mode == kLowPass || both;
    v.equalized = mode == kEqualizer || both;
    for (uint32_t c = 0; c < kMaxChannels; c++) {
        uint32_t channel = desc + 8 + (c & 1) * 8;
        uint32_t centre = mono ? desc + 16 : channel;
        v.filter[c].Set(R32(channel), R32(channel + 4));
        v.equalizer[c].Set(R32(centre), R32(centre + 4), R32(desc + 4) & 7);
        if (!v.filtered) v.filter[c].Clear();
        if (!v.equalized) v.equalizer[c].Clear();
    }
    for (uint32_t k = 0; k < 2; k++) v.ear_filter[k] = R32(desc + 16 + k * 4) & 0xFFFF;
    return 0;
}

// DSENVELOPEDESC: 1 the volume envelope, 0 the one for pitch and filter cutoff
uint32_t SetEnvelope(Voice& v, uint32_t desc) {
    if (R32(desc) == 1) v.envelope.Set(static_cast<const uint32_t*>(HostPtr(desc)));
    else if (R32(desc + 32) || R32(desc + 36)) LOGR_FIRST(1, "dsound: SetEG's pitch and filter envelope is not played");
    return 0;
}

// DSLFODESC: which one, delay, delta, then the depths of pitch, cutoff and volume, the second has its pitch alone
uint32_t SetLfo(Voice& v, uint32_t desc) {
    bool second = R32(desc) == 1;
    dsound::Lfo& lfo = v.lfo[second];
    lfo.Set(static_cast<const uint32_t*>(HostPtr(desc)));
    if (second) lfo.cutoff = lfo.volume = 0;
    return 0;
}

// XBE_SOUND_KEYS: each sound as it starts, by the key a title's tables name it by (acoustics SetSpeakers, SetRecordedTails)
static bool LogsKeys() {
    static const bool on = [] {
        const char* e = std::getenv("XBE_SOUND_KEYS");
        return e && *e && std::strcmp(e, "0") != 0;
    }();
    return on;
}

#define BUFFER(name, nargs)                                          \
    static uint32_t buf_##name(Voice& v, const uint32_t* a);         \
    static const Listed kList_buf_##name(#name, false, buf_##name);  \
    HLE_STDCALL(IDirectSoundBuffer_##name, nargs) {                  \
        uint32_t args[nargs];                                        \
        for (int i = 0; i < int(nargs); i++) args[i] = a[i];         \
        std::lock_guard<std::recursive_mutex> lock(g_lock);          \
        return CallVoice(#name, buf_##name, args, nargs);            \
    }                                                                \
    static uint32_t buf_##name([[maybe_unused]] Voice& v, [[maybe_unused]] const uint32_t* a)

BUFFER(Release, 1) { return ReleaseBuffer(v); }
BUFFER(Unlock, 5) { return 0; }
BUFFER(SetBufferData, 3) {
    if (a[1] == v.data && a[2] == v.bytes) return 0;
    // the library frees its own memory, and makes it again for a size with no data
    if (v.owned != a[1]) FreeSamples(v);
    v.data = a[1];
    if (!a[1] && a[2]) MakeSamples(v, a[2]);
    v.bytes = v.play_len = v.loop_len = a[2];
    v.play_start = v.loop_start = 0;
    EndBuffer(v);
    ForgetBlocks(v);
    if (dsound::g_capture) CaptureRunning(v);
    if (kVoiceWithSamples || !v.bytes) GiveVoices(v);
    bool takes = kVoiceWithSamples && v.bytes && !v.deferred;
    return takes && !TakeVoices(v) ? kInvalidCall : 0;
}
BUFFER(Play, 4) {
    if (!TakeVoices(v)) return kInvalidCall;
    v.heard.key = SampleKey(v);
    v.heard.body = audio::acoustics::RecordedBody(v.heard.key);
    if (LogsKeys()) LOGR("dsound: play s%08X, %u bytes%s", v.heard.key, v.bytes, a[3] & 1 ? ", looped" : "");
    if (!v.playing) {
        StartSound(v);
        v.sync = a[3] & 4 && !XDK_Voices_Shared;  // the oldest libraries do not hold a start
        if (v.sync) v.pos = 0;  // a held start forgets where the sound was stopped
    }
    v.playing = true;
    v.looping = a[3] & 1 || v.effect_bin;
    if (a[3] & 2 && !XDK_MixBins_Mask) v.pos = 0;  // 3911 knows no start over
    return 0;
}
BUFFER(Stop, 1) {
    StopBuffer(v);
    if (kVoiceWithSamples) GiveVoices(v);
    return 0;
}
// (this, time low, time high, flags): takes effect now, the timestamp is not honored
BUFFER(StopEx, 4) {
    enum Flag { kFadeOut = 1, kLeaveLoop = 2 };
    if (!v.playing) return 0;
    if (!(a[3] & kFadeOut)) {
        StopBuffer(v);
        return 0;
    }
    if (a[3] & kLeaveLoop) v.looping = false;
    v.envelope.Release();
    if (!v.envelope.Ended() || IsHeard(v)) return 0;  // a sound that is heard ends with its next frame
    EndBuffer(v);
    v.leaving = true;
    return 0;
}
// (this, flags): 0 resumes, 1 pauses, 2 holds until IDirectSound_SynchPlayback
BUFFER(Pause, 2) {
    if (!IsOn(v)) return a[1];
    if (a[1] > 2) return kFail;
    v.paused = a[1] == 1;
    v.sync = a[1] == 2;
    return 0;
}
BUFFER(SetEG, 2) { return SetEnvelope(v, a[1]); }
// a region without a length goes to the end, and its start is not checked
static bool Fits(uint32_t start, uint32_t length, uint32_t whole) {
    return !length || (start <= whole && length <= whole - start);
}
// (this, start, length) in bytes. The loop becomes the whole region.
BUFFER(SetPlayRegion, 3) {
    if (!Fits(a[1], a[2], v.bytes)) return kInvalidCall;
    v.play_start = std::min(a[1], v.bytes);
    v.play_len = v.loop_len = a[2] ? a[2] : v.bytes - v.play_start;
    v.loop_start = 0;
    v.pos = 0;
    ForgetBlocks(v);
    return 0;
}
BUFFER(SetLoopRegion, 3) {
    if (!Fits(a[1], a[2], v.play_len)) return kInvalidCall;
    bool whole = !a[2] && XDK_MixBins_Mask;  // 3911 forgets the start then
    v.loop_start = whole ? 0 : std::min(a[1], v.play_len);
    v.loop_len = a[2] ? a[2] : v.play_len - v.loop_start;
    return 0;
}
BUFFER(GetStatus, 2) {
    enum Status : uint32_t { kPlaying = 1, kPaused = 2, kLooping = 4 };
    bool on = IsOn(v);
    uint32_t status = on && (v.paused || v.sync) ? kPaused : kPlaying;
    if (v.looping) status |= kLooping;
    W32(a[1], on || v.leaving ? status : 0);
    return 0;
}
static uint32_t WriteCursor(const Voice& v) {
    uint32_t play = BytesOf(v, uint32_t(v.pos));
    if (!v.playing) return play;
    // the chip has the next 32 samples or ADPCM block already
    bool in_loop = v.looping && play >= v.loop_start && play < v.loop_start + v.loop_len;
    uint32_t write = play + (v.tag == 0x69 ? 36u * v.channels : BytesOf(v, 32));
    return in_loop ? v.loop_start + write % v.loop_len : write % std::max(v.bytes, 1u);
}
BUFFER(GetCurrentPosition, 3) {
    if (a[1]) W32(a[1], BytesOf(v, uint32_t(v.pos)));
    if (a[2]) W32(a[2], WriteCursor(v));
    return 0;
}
BUFFER(SetCurrentPosition, 2) {
    if (v.playing && a[1] >= v.loop_start + v.loop_len) v.looping = false;  // past the loop it plays on to the end
    v.pos = FramesOf(v, a[1]);
    return 0;
}
BUFFER(Lock, 8) {
    enum Flag { kFromWriteCursor = 1, kEntireBuffer = 2 };
    uint32_t start = a[7] & kFromWriteCursor ? WriteCursor(v) : a[1];
    uint32_t bytes = a[7] & kEntireBuffer ? v.bytes : a[2];
    uint32_t first = std::min(bytes, v.bytes - start);
    W32(a[3], v.data + start);
    W32(a[4], first);
    if (!a[5] || !a[6]) return 0;
    W32(a[5], bytes > first ? v.data : 0);
    W32(a[6], bytes - first);
    return 0;
}
BUFFER(SetVolume, 2) {
    v.volume_mb = int32_t(a[1]);
    return 0;
}
BUFFER(SetFrequency, 2) {
    v.pitch = FrequencyToPitch(a[1] ? a[1] : v.rate);
    return 0;
}
BUFFER(SetFilter, 2) { return SetFilter(v, a[1]); }
BUFFER(SetHeadroom, 2) {
    v.headroom_mb = int32_t(a[1]);
    return 0;
}
BUFFER(SetMixBinVolumes, kMixBinVolumeArgs) {
    if (XDK_MixBins_Mask) SetBinMaskVolumes(v, a[1], a[2]);
    else SetBinVolumes(v, a[1]);
    return 0;
}
BUFFER(SetMixBins, 2) {
    SetBinsArg(v, a[1]);
    return 0;
}
BUFFER(SetMaxDistance, 3) {
    v.max_dist = F32(a[1]);
    return Apply(v, a[2]);
}
BUFFER(SetMinDistance, 3) {
    v.min_dist = F32(a[1]);
    return Apply(v, a[2]);
}
BUFFER(SetPosition, 5) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(a[1 + i]);
    return Move(v, a[4]);
}
BUFFER(SetVelocity, 5) {
    for (int i = 0; i < 3; i++) v.velocity[i] = F32(a[1 + i]);
    return Apply(v, a[4]);
}
BUFFER(SetI3DL2Source, 3) {
    SetSource(v, a[1]);
    return Apply(v, a[2]);
}
// (this, DS3DMODE, apply)
BUFFER(SetMode, 3) {
    v.mode = a[1];
    return Move(v, a[2]);
}
BUFFER(SetDopplerFactor, 3) {
    v.doppler_factor = F32(a[1]);
    return Apply(v, a[2]);
}
BUFFER(SetRolloffFactor, 3) {
    v.rolloff_factor = F32(a[1]);
    return Apply(v, a[2]);
}
BUFFER(SetDistanceFactor, 3) {
    v.distance_factor = F32(a[1]);
    return Apply(v, a[2]);
}
// (this, inner, outer, apply)
BUFFER(SetConeAngles, 4) {
    v.cone_inner = a[1];
    v.cone_outer = a[2];
    return Apply(v, a[3]);
}
BUFFER(SetConeOrientation, 5) {
    for (int i = 0; i < 3; i++) v.cone[i] = F32(a[1 + i]);
    return Apply(v, a[4]);
}
BUFFER(SetConeOutsideVolume, 3) {
    v.cone_mb = int32_t(a[1]);
    return Apply(v, a[2]);
}
// (this, DS3DBUFFER, apply): position at +4, velocity, the cone at +0x1C, distances, mode and factors at +0x34
BUFFER(SetAllParameters, 3) {
    for (int i = 0; i < 3; i++) {
        v.p[i] = F32(R32(a[1] + 4 + i * 4));
        v.velocity[i] = F32(R32(a[1] + 0x10 + i * 4));
        v.cone[i] = F32(R32(a[1] + 0x24 + i * 4));
    }
    v.cone_inner = R32(a[1] + 0x1C);
    v.cone_outer = R32(a[1] + 0x20);
    v.cone_mb = int32_t(R32(a[1] + 0x30));
    v.min_dist = F32(R32(a[1] + 0x34));
    v.max_dist = F32(R32(a[1] + 0x38));
    v.mode = R32(a[1] + 0x3C);
    v.distance_factor = F32(R32(a[1] + 0x40));
    v.rolloff_factor = F32(R32(a[1] + 0x44));
    v.doppler_factor = F32(R32(a[1] + 0x48));
    return Move(v, a[2]);
}
// (this, points, count, apply)
BUFFER(SetRolloffCurve, 4) {
    v.curve.clear();
    for (uint32_t i = 0; a[1] && i < std::min<uint32_t>(a[2], 64); i++) v.curve.push_back(F32(R32(a[1] + i * 4)));
    return Apply(v, a[3]);
}
BUFFER(SetOutputBuffer, 2) { return SetOutput(v, a[1]); }
BUFFER(AddRef, 1) { return uint32_t(++v.refs); }
BUFFER(GetVoiceProperties, 2) {
    WriteVoiceProps(v, a[1]);
    return 0;
}
BUFFER(Set3DVoiceData, 2) {
    ReadVoiceData(v, a[1]);
    return 0;
}
BUFFER(Use3DVoiceData, 2) {
    v.use_data = v.has_data && a[1];
    return 0;
}
BUFFER(SetPitch, 2) {
    v.pitch = int32_t(a[1]);
    return 0;
}
BUFFER(SetLFO, 2) { return SetLfo(v, a[1]); }
BUFFER(SetFormat, 2) {
    v.playing = false;
    ReadFormat(v, a[1]);
    SetBinsArg(v, 0);  // back to the format's own
    ForgetBlocks(v);
    return RetakeVoices(v);
}

// streams, the object carries the XDK's own vtable

// (this, DSSTREAMDESC): flags, packets, format, callback, context, mix bins
static uint32_t CreateStream(Voice& v, const uint32_t* a) {
    uint32_t desc = a[1];
    uint32_t flags = R32(desc);
    v.stream = true;
    v.max_packets = std::max<uint32_t>(R32(desc + 4), 1);
    ReadFormat(v, R32(desc + 8));
    v.callback = R32(desc + 12);
    v.context = R32(desc + 16);
    v.is3d = flags & 0x10;              // DSBCAPS_CTRL3D
    v.ears = flags & kEarsFlags;
    v.has_data = v.use_data = flags & kDataFlags;
    v.mute_past_max = flags & 0x20000;  // DSBCAPS_MUTE3DATMAXDISTANCE
    if (!TakeVoices(v)) return kInvalidCall;
    SetBinsArg(v, R32(desc + 20));
    v.headroom_mb = DefaultHeadroom(flags);
    return 0;
}
static const Listed kListCreateStream("CreateStream", true, CreateStream);

static uint32_t NewStream(uint32_t desc, uint32_t out) {
    XDK_REQUIRE("dsound", XDK_KEY(CDirectSoundStream_Vtable), XDK_KEY(CDirectSoundStream_Vtable2),
                XDK_DATA(DSound_StreamVtable), XDK_DATA(DSound_StreamVtable2));
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Start();
    uint32_t obj = mem::AllocSystem(0x80);
    std::memset(HostPtr(obj), 0, 0x80);
    W32(obj + XDK_CDirectSoundStream_Vtable, kStreamVtable);
    W32(obj + XDK_CDirectSoundStream_Vtable2, kStreamVtable2);
    g_voices[obj].obj = obj;
    const uint32_t a[2] = {obj, desc};
    if (uint32_t error = CallVoice("CreateStream", CreateStream, a, 2)) {
        EndVoice(g_voices[obj]);
        return error;
    }
    W32(out, obj);
    return 0;
}

HLE_STDCALL(DirectSoundCreateStream, 2) { return NewStream(a[0], a[1]); }
HLE_STDCALL(IDirectSound_CreateSoundStream, 4) { return NewStream(a[1], a[2]); }

#define STREAM_EXPORT(symbol, name, nargs)                          \
    static uint32_t str_##name(Voice& v, const uint32_t* a);        \
    static const Listed kList_str_##name(#name, true, str_##name);  \
    HLE_STDCALL(symbol, nargs) {                                    \
        uint32_t args[nargs];                                       \
        for (int i = 0; i < int(nargs); i++) args[i] = a[i];        \
        uint32_t r;                                                 \
        std::vector<Done> flushed;                                  \
        {                                                           \
            std::lock_guard<std::recursive_mutex> lock(g_lock);     \
            r = CallVoice(#name, str_##name, args, nargs);          \
            flushed.swap(t_flushed);                                \
        }                                                           \
        for (const Done& d : flushed) Tell(ctx, d);                 \
        return r;                                                   \
    }                                                               \
    static uint32_t str_##name([[maybe_unused]] Voice& v, [[maybe_unused]] const uint32_t* a)
#define STREAM(name, nargs) STREAM_EXPORT(CDirectSoundStream_##name, name, nargs)

// the stream's packets the title has not heard of, in order, go to the calling thread
static void FlushStream(Voice& v) {
    CutStream(v);
    for (auto it = g_done.begin(); it != g_done.end();) {
        if (it->voice != v.obj) {
            ++it;
            continue;
        }
        t_flushed.push_back(*it);
        it = g_done.erase(it);
    }
    v.stopped = false;
}

STREAM(AddRef, 1) { return uint32_t(++v.refs); }
STREAM(SetFormat, 2) {
    FlushStream(v);
    ReadFormat(v, a[1]);
    SetBinsArg(v, 0);  // back to the format's own
    ForgetBlocks(v);
    return RetakeVoices(v);
}
STREAM(Release, 1) {
    if (--v.refs > 0) return uint32_t(v.refs);
    FlushStream(v);
    EndVoice(v);
    return 0;
}
STREAM(GetInfo, 2) {
    uint32_t info = a[1];
    uint32_t block = v.tag == 0x69 ? 36u * v.channels : v.align;
    W32(info, XDK_MixBins_Mask ? 0x15 : 5);
    W32(info + 4, block);
    W32(info + 8, 0);
    W32(info + 12, v.tag == 0x69 ? 2 * block : 64 * block);  // two of the chip's frames or ADPCM blocks ahead
    return 0;
}
STREAM(GetStatus, 2) {
    enum Status : uint32_t {
        kTakesPacket = 1,
        kPlaying = 0x10000,
        kPaused = 0x20000,
        kStarved = 0x40000,
        kReleased = 0x80000,
    };
    uint32_t status = TakesPacket(v) ? kTakesPacket : 0;
    if (v.released) status |= kReleased;
    if (v.active && !XDK_MixBins_Mask) {  // 3911 tells the first alone
        if (v.packets.empty() && !v.leaving) status |= kPaused | kStarved;
        else status |= v.paused || v.sync || v.stopped ? kPaused : kPlaying;
    }
    W32(a[1], status);
    return 0;
}
STREAM(Process, 3) {
    uint32_t in = a[1];
    if (!in) return 0;
    // a packet starts it over, but one that comes after the whole fade is dropped
    if ((v.leaving || v.faded) && !v.envelope.Ended()) CutStream(v);
    if (!TakesPacket(v)) return kInvalidCall;
    Packet pk{R32(in), R32(in + 4), R32(in + 8), R32(in + 12), R32(in + 16)};
    if (pk.completed_ptr) W32(pk.completed_ptr, 0);
    if (pk.status_ptr) W32(pk.status_ptr, kPacketPending);
    v.packets.push_back(pk);
    if (v.released) return 0;
    if (!v.active) {
        StartSound(v);  // after going quiet a stream starts fresh
        v.heard.key = StreamKey(v, pk.data, pk.size);
        if (LogsKeys()) {
            LOGR("dsound: stream s%08X, first packet %u bytes, %u Hz, %u channels, tag %X", v.heard.key, pk.size, v.rate,
                 uint32_t(v.channels), uint32_t(v.tag));
        }
    }
    v.active = true;
    v.ending = false;
    return 0;
}
STREAM(Discontinuity, 1) {
    if (!v.packets.empty()) v.ending = true;
    else if (v.active && XDK_MixBins_Mask) FlushStream(v);  // 3911 tells its packets at once
    else if (v.active) v.leaving = true;
    return 0;
}
STREAM(Flush, 1) {
    FlushStream(v);
    return 0;
}
// (this, time low, time high, flags): takes effect now, the timestamp is not honored
STREAM(FlushEx, 4) {
    enum Flag { kFadeOut = 2, kFadeOutAndStay = 4 };
    if (!a[3]) {
        FlushStream(v);
        return 0;
    }
    if (!v.active) return 0;
    if (a[3] & (kFadeOut | kFadeOutAndStay)) {
        v.stay_silent = a[3] & kFadeOutAndStay;
        v.envelope.Release();
        v.leaving = v.envelope.Ended() && !IsHeard(v);  // nobody mixes a held stream to its end
    } else {
        v.paused = v.sync = false;
        v.leaving = true;
    }
    return 0;
}
static uint32_t PauseStream(Voice& v, uint32_t how) {
    if (how > 3) return kFail;  // 3 resumes as 0 does
    v.paused = how == 1;
    v.sync = how == 2;
    return 0;
}
STREAM(Pause, 2) { return PauseStream(v, a[1]); }
// (this, time low, time high, flags): takes effect now, the timestamp is not honored
STREAM(PauseEx, 4) { return PauseStream(v, a[3]); }
STREAM(SetVolume, 2) {
    v.volume_mb = int32_t(a[1]);
    return 0;
}
STREAM(SetFrequency, 2) {
    v.pitch = FrequencyToPitch(a[1] ? a[1] : v.rate);
    return 0;
}
STREAM(SetFilter, 2) { return SetFilter(v, a[1]); }
STREAM(SetOutputBuffer, 2) {
    if (a[1] != v.output) FlushStream(v);
    return SetOutput(v, a[1]);
}
STREAM(GetVoiceProperties, 2) {
    WriteVoiceProps(v, a[1]);
    return 0;
}
STREAM(Set3DVoiceData, 2) {
    ReadVoiceData(v, a[1]);
    return 0;
}
STREAM(Use3DVoiceData, 2) {
    v.use_data = v.has_data && a[1];
    return 0;
}
STREAM(SetPitch, 2) {
    v.pitch = int32_t(a[1]);
    return 0;
}
STREAM(SetLFO, 2) { return SetLfo(v, a[1]); }
STREAM_EXPORT(IDirectSoundStream_SetEG, SetEG, 2) { return SetEnvelope(v, a[1]); }
STREAM(SetHeadroom, 2) {
    v.headroom_mb = int32_t(a[1]);
    return 0;
}
STREAM(SetMixBinVolumes, kMixBinVolumeArgs) {
    if (XDK_MixBins_Mask) SetBinMaskVolumes(v, a[1], a[2]);
    else SetBinVolumes(v, a[1]);
    return 0;
}
STREAM(SetMixBins, 2) {
    SetBinsArg(v, a[1]);
    return 0;
}
STREAM(SetMaxDistance, 3) {
    v.max_dist = F32(a[1]);
    return Apply(v, a[2]);
}
STREAM(SetMinDistance, 3) {
    v.min_dist = F32(a[1]);
    return Apply(v, a[2]);
}
STREAM(SetPosition, 5) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(a[1 + i]);
    return Move(v, a[4]);
}
STREAM(SetVelocity, 5) {
    for (int i = 0; i < 3; i++) v.velocity[i] = F32(a[1 + i]);
    return Apply(v, a[4]);
}
STREAM(SetRolloffFactor, 3) {
    v.rolloff_factor = F32(a[1]);
    return Apply(v, a[2]);
}
STREAM(SetMode, 3) {
    v.mode = a[1];
    return Move(v, a[2]);
}
// (this, inner, outer, apply)
STREAM(SetConeAngles, 4) {
    v.cone_inner = a[1];
    v.cone_outer = a[2];
    return Apply(v, a[3]);
}
STREAM(SetConeOrientation, 5) {
    for (int i = 0; i < 3; i++) v.cone[i] = F32(a[1 + i]);
    return Apply(v, a[4]);
}
STREAM(SetConeOutsideVolume, 3) {
    v.cone_mb = int32_t(a[1]);
    return Apply(v, a[2]);
}
STREAM(SetI3DL2Source, 3) {
    SetSource(v, a[1]);
    return Apply(v, a[2]);
}

// dsound::StopStream
static uint32_t str_StopStream(Voice& v, const uint32_t*) {
    v.stopped = true;
    return 0;
}
static const Listed kList_str_StopStream("StopStream", true, str_StopStream);

bool dsound::StreamPlaying(uint32_t stream) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Voice* v = Find(stream);
    return v && v->active && !v->paused && !v->stopped;
}

void dsound::SetRoomPace(float seconds) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_room_pace = seconds;
}

void dsound::SetMixHook(MixHook hook, bool effects) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_mix_hook = hook;
    g_own_effects = effects;
}

void dsound::MuteStream(uint32_t stream, bool (*muted)()) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (Voice* v = Find(stream)) v->muted = muted;
}

void dsound::StopStream(uint32_t stream) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    CallVoice("StopStream", str_StopStream, &stream, 1);
}

namespace audio::sounds {

uint32_t Play(std::shared_ptr<const Sample> sample, const Shot& shot) {
    if (!sample || sample->pcm.empty() || !sample->rate) return 0;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!g_started || g_host_voices >= kVoices) return 0;
    uint32_t obj;
    do obj = kHostFirst + g_host_next++ % kHostCount;
    while (g_voices.count(obj));
    Voice& v = g_voices[obj];
    v.obj = obj;
    v.rate = sample->rate;
    v.pitch = FrequencyToPitch(uint32_t(std::clamp(double(sample->rate) * shot.pitch, 100.0, 384000.0)));
    v.bytes = v.play_len = v.loop_len = uint32_t(sample->pcm.size()) * 2;
    v.host = std::move(sample);
    v.is3d = v.ears = v.has_data = v.use_data = true;
    v.mode = shot.relative ? 1 : 0;
    std::memcpy(v.p, shot.pos, sizeof v.p);
    v.min_dist = shot.min_distance;
    v.max_dist = shot.max_distance;
    v.host_gain = shot.loop ? shot.gain : std::max(shot.volume, 1.0f);
    v.looping = shot.loop;
    v.volume_mb = shot.volume > 0 ? LevelOf(shot.volume) : kSilent;
    // the crosstalk pairs in the library's order, the left ear's two and then the right's: in the bins' own order the
    // right ear played at the back pair's level, silent on a stereo console
    static constexpr uint8_t kEarBins[4] = {kCrosstalkFrontLeft, kCrosstalkBackLeft, kCrosstalkFrontRight,
                                            kCrosstalkBackRight};
    v.nbins = 4;
    std::copy_n(kEarBins, v.nbins, v.bin);
    StartSound(v);
    v.pos = std::floor(double(v.host->pcm.size()) * std::clamp(shot.from, 0.0f, 0.999f));
    v.playing = true;
    g_host_voices++;
    return obj;
}

bool Move(uint32_t id, const float pos[3], float volume, float pitch) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!HostId(id)) return false;
    auto it = g_voices.find(id);
    if (it == g_voices.end() || !it->second.host || !it->second.playing) return false;
    Voice& v = it->second;
    std::memcpy(v.p, pos, sizeof v.p);
    v.volume_mb = volume > 0 ? LevelOf(volume) : kSilent;
    if (!v.looping) v.host_gain = std::max(volume, 1.0f);
    v.pitch = FrequencyToPitch(uint32_t(std::clamp(double(v.host->rate) * pitch, 100.0, 384000.0)));
    v.host_unsaid = 0;
    ::Move(v, 0);
    return true;
}

void Stop(uint32_t id) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!HostId(id)) return;
    auto it = g_voices.find(id);
    if (it != g_voices.end() && it->second.host) it->second.playing = false;  // Render lets it go
}

}  // namespace audio::sounds
