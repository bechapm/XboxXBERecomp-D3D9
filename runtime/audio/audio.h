#pragma once
#include <atomic>
#include <cstdint>
#include <functional>

namespace audio {

constexpr uint32_t kRate = 48000;
// the console's speaker bins: front left, front right, centre, sub, back left, back right
constexpr uint32_t kChannels = 6;

// starts the platform output, which pulls interleaved float frames of kChannels from render.
// Returns once the device is open and IsSurround is known.
void StartOutput(std::function<void(float* out, uint32_t frames)> render);

// the mix is 5.1: by the audio output setting, or on automatic when the default device has 5.1 speakers
bool IsSurround();
// the audio output setting is mono: the stereo mix plays as one channel on the front pair
bool IsMono();

// audio output setting, any thread; a change applies at once
constexpr uint32_t kOutputAuto = 0;
constexpr uint32_t kOutputStereo = 1;
constexpr uint32_t kOutputSurround = 2;
constexpr uint32_t kOutputMono = 3;
void SetOutputMode(uint32_t mode);
// Any thread: the mix is made for headphones (acoustics::SetHeadphones), each sound already placed in its two ears. On
// automatic it then stays stereo on a device with 5.1 speakers too, as a virtual 5.1 headset is one: split over the front
// and back pairs those ears are placed a second time (30 Dec 2026). A 5.1 output picked by hand is kept
void SetForHeadphones(bool on);
void SetPaused(bool paused);  // any thread: the output stops and holds its queue

// for the sound capture: what was left to play when the last block was asked for, and how often nothing was
inline std::atomic<uint32_t> g_queue_ms{0};
inline std::atomic<uint32_t> g_starved{0};

}  // namespace audio
