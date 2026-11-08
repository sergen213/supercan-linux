// Native float decoding and selected original mode6 software PCM16 DSP; SDL output is diagnostic.
#include <SDL3/SDL.h>
#include "assets/resource.hpp"
#include "audio/decode.hpp"
#include "audio/software_mixer.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cfenv>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
namespace {
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
constexpr std::array<std::string_view, 2> archive_order{"update_v0", "ses_v0"};
constexpr std::uint32_t mixed_sample_rate = 44100;
constexpr std::size_t pcm_byte_limit = 256u * 1024u * 1024u;

[[noreturn]] void fail(const std::string& reason) { throw std::runtime_error(reason); }
void sdl_check(bool okay, const char* operation) {
    if (!okay) fail(std::string(operation) + ": " + SDL_GetError());
}

struct Options {
    fs::path assets, pcm, mixed_pcm;
    std::string audio;
    std::optional<double> seconds;
    bool play{}, software_mix{};
};
Options options(int argc, char** argv) {
    Options out;
    std::set<std::string> seen;
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        if (flag == "--help") {
            std::cout << "supercan-audio --assets IMPORTED_ROOT --audio EXACT_MEMBER\n"
                         "  [--play [--seconds N] [--software-mix]] [--pcm NEW_OUTPUT.f32]\n"
                         "  [--mixed-pcm NEW_OUTPUT.s16]\n"
                         "Reads update_v0 then ses_v0 in IMPORTED_ROOT/Data; exact resource lookup, no aliases.\n"
                         "Default: decode only, deterministic JSON; no audio-device initialization.\n"
                         "--pcm exclusively creates a new file with the complete, unmodified interleaved\n"
                         "native-endian IEEE float32 PCM, even when --seconds limits playback.\n"
                         "--seconds: positive finite seconds, at most the clip duration, rounded up to frames.\n"
                         "--play: real SDL default output at diagnostic gain 0.1, not original FMOD behavior.\n"
                         "--software-mix: original mode6 PCM16 DSP before diagnostic SDL playback.\n"
                         "--mixed-pcm: exclusively create complete raw little-endian stereo PCM16 at 44100 Hz;\n"
                         "implies software mixing, even without --play. --seconds never shortens exports.\n"
                         "Software mixing uses native decoded floats, not proven original Vorbis waveform parity,\n"
                         "and native rounding state, not an observed original Windows x87 control word.\n"
                         "This is an offline one-voice DSP diagnostic, not live game scheduling or an FMOD SDK.\n"
                         "Playback/software mixing supports mono/stereo; decode and --pcm retain all source channels.\n"
                         "Device/queue diagnostics go to stderr; consumption does not establish audibility.\n";
            std::exit(0);
        }
        if (!seen.insert(flag).second) fail("duplicate option: " + flag);
        if (flag == "--play") { out.play = true; continue; }
        if (flag == "--software-mix") { out.software_mix = true; continue; }
        if (flag != "--assets" && flag != "--audio" && flag != "--seconds" && flag != "--pcm" &&
            flag != "--mixed-pcm")
            fail("unknown option: " + flag);
        if (++i == argc) fail("missing value for " + flag);
        const std::string value = argv[i];
        if (flag == "--assets") out.assets = value;
        if (flag == "--audio") out.audio = value;
        if (flag == "--pcm") {
            if (value.empty()) fail("--pcm must name a new output file");
            out.pcm = value;
        }
        if (flag == "--mixed-pcm") {
            if (value.empty()) fail("--mixed-pcm must name a new output file");
            out.mixed_pcm = value;
        }
        if (flag == "--seconds") {
            double seconds{};
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), seconds);
            if (error != std::errc{} || end != value.data() + value.size() ||
                !std::isfinite(seconds) || seconds <= 0.0)
                fail("--seconds requires a positive finite number");
            out.seconds = seconds;
        }
    }
    if (out.assets.empty()) fail("--assets must name the verified native import root containing Data");
    if (out.audio.empty()) fail("--audio must name an exact archive member including its extension");
    if (out.seconds && !out.play) fail("--seconds is only valid with --play");
    if (out.software_mix && !out.play && out.mixed_pcm.empty())
        fail("--software-mix requires --play or --mixed-pcm");
    out.software_mix = out.software_mix || !out.mixed_pcm.empty();
    if (!out.pcm.empty() && out.pcm == out.mixed_pcm)
        fail("--pcm and --mixed-pcm must name different new output files");
    return out;
}

void json_string(std::ostream& out, std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    out.put('"');
    for (const unsigned char byte : text) {
        if (byte == '"' || byte == '\\') { out.put('\\'); out.put(static_cast<char>(byte)); }
        else if (byte < 0x20) {
            out << "\\u00";
            out.put(hex[byte >> 4]);
            out.put(hex[byte & 0x0f]);
        } else out.put(static_cast<char>(byte));
    }
    out.put('"');
}

void write_pcm(const fs::path& path, std::span<const std::byte> pcm, bool little_endian_words = false) {
    // C11 exclusive mode rejects existing files and symlinks; never truncate an archive or other source.
    const auto close_file = [](std::FILE* handle) { (void)std::fclose(handle); };
    std::unique_ptr<std::FILE, decltype(close_file)> file(std::fopen(path.c_str(), "wbx"), close_file);
    if (!file) fail("exclusively create PCM '" + path.string() + "' (choose a new writable path): " + std::strerror(errno));
    const auto write_bytes = [&](std::span<const std::byte> bytes) {
        errno = 0;
        if (std::fwrite(bytes.data(), 1, bytes.size(), file.get()) != bytes.size())
            fail("write PCM '" + path.string() + "' (new file may be incomplete): " +
                 (errno ? std::string(std::strerror(errno)) : std::string("short write")));
    };
    if (little_endian_words && std::endian::native != std::endian::little) {
        std::array<std::byte, 4096> buffer{};
        for (std::size_t offset = 0; offset < pcm.size();) {
            const std::size_t size = std::min(buffer.size(), pcm.size() - offset);
            for (std::size_t i = 0; i < size; i += 2) {
                buffer[i] = pcm[offset + i + 1];
                buffer[i + 1] = pcm[offset + i];
            }
            write_bytes(std::span(buffer).first(size));
            offset += size;
        }
    } else write_bytes(pcm);
    errno = 0;
    if (std::fclose(file.release()) != 0)
        fail("close/flush PCM '" + path.string() + "' (new file may be incomplete): " + std::strerror(errno));
}

std::string_view native_rounding_name() {
    switch (std::fegetround()) {
    case FE_TONEAREST: return "nearest_ties_even";
    case FE_DOWNWARD: return "toward_negative_infinity";
    case FE_UPWARD: return "toward_positive_infinity";
    case FE_TOWARDZERO: return "toward_zero";
    default: return "unknown";
    }
}

std::vector<std::int16_t> render_software_pcm16(const supercan::AudioClip& clip) {
    if (clip.channels < 1 || clip.channels > 2)
        fail("mode6 software mixing requires mono/stereo source PCM; no SDL fallback or downmix is performed");
    const std::uint64_t source_frames = clip.frame_count();
    if (clip.sample_rate < 8000 || clip.sample_rate > 192000 || source_frames == 0 ||
        clip.samples.size() % clip.channels != 0 ||
        clip.samples.size() > pcm_byte_limit / sizeof(float) ||
        source_frames > std::uint64_t{clip.sample_rate} * 1800)
        fail("software-mix source PCM is invalid or exceeds the 256-MiB/30-minute limit");
    auto sample = supercan::make_software_sample(clip);
    supercan::SoftwareVoice voice{};
    // Original loader defaults: mono pan128, stereo pan-1 (1001ef82..1001ef8b).
    supercan::prepare_software_voice(voice, sample, mixed_sample_rate,
                                    static_cast<std::int32_t>(clip.sample_rate), 255,
                                    clip.channels == 1 ? 128 : -1);
    // Mode6 discards the fraction step's low16 bits, so nominal rate ratios can truncate the tail.
    const std::uint64_t step_q16 = (std::uint64_t{voice.integer_step} << 16) |
                                   (voice.fraction_step >> 16);
    if (voice.direction != 1 || step_q16 == 0)
        fail("software-mix initialized cursor must have a positive forward step");
    const std::uint64_t source_q16 = std::uint64_t{sample.frames} << 16;
    const std::uint64_t frames = source_q16 / step_q16 + (source_q16 % step_q16 != 0);
    if (frames > pcm_byte_limit / (2 * sizeof(std::int16_t)) ||
        frames > std::uint64_t{mixed_sample_rate} * 1800)
        fail("complete 44100-Hz stereo software output exceeds the 256-MiB/30-minute limit");
    std::vector<std::int16_t> output(static_cast<std::size_t>(frames) * 2);
    for (std::size_t offset = 0; offset < output.size();) {
        const std::size_t words = std::min<std::size_t>(2048, output.size() - offset);
        supercan::mix_software_pcm16(std::span(output).subspan(offset, words),
                                   std::span(&voice, 1), mixed_sample_rate);
        offset += words;
    }
    return output;
}

class AudioSubsystem {
public:
    AudioSubsystem() {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            const std::string error = SDL_GetError();
            SDL_Quit();
            fail("initialize real SDL audio (check SDL_AUDIO_DRIVER and the sound-server/device configuration): " + error);
        }
    }
    ~AudioSubsystem() { SDL_QuitSubSystem(SDL_INIT_AUDIO); SDL_Quit(); }
    AudioSubsystem(const AudioSubsystem&) = delete;
    AudioSubsystem& operator=(const AudioSubsystem&) = delete;
};

struct QueueState { int queued{}, available{}; };
QueueState queue_state(SDL_AudioStream* stream) {
    const int queued = SDL_GetAudioStreamQueued(stream);
    if (queued < 0) sdl_check(false, "query queued source PCM");
    const int available = SDL_GetAudioStreamAvailable(stream);
    if (available < 0) sdl_check(false, "query available converted PCM");
    return {queued, available};
}
void queue_log(QueueState state, int initial, double elapsed) {
    std::cerr << "SDL queue: initial_source_bytes=" << initial << " queued_source_bytes=" << state.queued
              << " available_converted_bytes=" << state.available << " elapsed_seconds=" << elapsed << '\n';
}

void play(const SDL_AudioSpec& input, const void* pcm, std::size_t frames, bool software_mix) {
    const std::size_t bytes = frames * input.channels * SDL_AUDIO_BYTESIZE(input.format);
    if (bytes == 0 || bytes > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        fail("playback PCM size is empty or exceeds SDL's signed-int queue limit");
    AudioSubsystem audio;
    const char* driver = SDL_GetCurrentAudioDriver();
    if (!driver) sdl_check(false, "identify actual SDL audio driver");
    if (std::string_view(driver) == "dummy" || std::string_view(driver) == "disk")
        fail("refusing non-real SDL audio driver '" + std::string(driver) +
             "'; unset SDL_AUDIO_DRIVER or select a real output driver (for example pipewire, pulseaudio or alsa)");

    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream(
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &input, nullptr, nullptr),
        &SDL_DestroyAudioStream);
    if (!stream) sdl_check(false, "open SDL default playback device (check the sound server and output-device permissions)");
    // Destruction closes the stream-owned device before audio shutdown and before the borrowed clip dies.
    sdl_check(SDL_PauseAudioStreamDevice(stream.get()), "pause SDL output before queueing");
    sdl_check(SDL_SetAudioStreamGain(stream.get(), 0.1f), "set diagnostic SDL stream gain");
    const SDL_AudioDeviceID device = SDL_GetAudioStreamDevice(stream.get());
    if (!device) sdl_check(false, "identify stream-owned output device");
    const char* name = SDL_GetAudioDeviceName(device);
    if (!name) sdl_check(false, "query actual output-device name");
    SDL_AudioSpec output{};
    int buffer_frames{};
    sdl_check(SDL_GetAudioDeviceFormat(device, &output, &buffer_frames), "query actual output-device format");
    if (output.freq <= 0 || output.channels <= 0 || buffer_frames <= 0)
        fail("SDL reported an invalid output-device format/buffer size");
    std::cerr << "SDL diagnostic playback: driver=";
    json_string(std::cerr, driver);
    std::cerr << " device_id=" << device << " device=";
    json_string(std::cerr, name);
    std::cerr << " device_format=" << SDL_GetAudioFormatName(output.format) << " device_sample_rate=" << output.freq
              << " device_channels=" << output.channels << " device_buffer_frames=" << buffer_frames
              << " source_format=" << SDL_GetAudioFormatName(input.format) << " source_sample_rate=" << input.freq
              << " source_channels=" << input.channels << " playback_frames=" << frames
              << " stream_gain=0.1 ("
              << (software_mix ? "post-mode6 diagnostic SDL gain, not part of original DSP" : "diagnostic, not FMOD")
              << ")\n";

    // SDL 3.4 borrows immutable PCM; its owner outlives this stream, including error unwinding.
    sdl_check(SDL_PutAudioStreamDataNoCopy(stream.get(), pcm, static_cast<int>(bytes), nullptr, nullptr),
              software_mix ? "queue mode6 PCM16 without copying" : "queue original PCM without copying");
    sdl_check(SDL_FlushAudioStream(stream.get()), "flush final PCM/resampler tail");
    QueueState previous = queue_state(stream.get());
    const int initial = previous.queued;
    if (initial != static_cast<int>(bytes)) fail("SDL did not retain the complete paused playback queue");
    queue_log(previous, initial, 0.0);
    sdl_check(SDL_ResumeAudioStreamDevice(stream.get()), "resume default output device");

    using Clock = std::chrono::steady_clock;
    const double duration = static_cast<double>(frames) / input.freq;
    const auto started = Clock::now();
    const auto deadline = started + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(duration + 5.0));
    auto progressed = started;
    auto logged = started;
    bool consumed = false;
    for (;;) {
        const QueueState state = queue_state(stream.get());
        const auto now = Clock::now();
        const double elapsed = std::chrono::duration<double>(now - started).count();
        const bool first_consumption = !consumed && state.queued < initial;
        if (state.queued < previous.queued || state.available < previous.available) progressed = now;
        consumed = consumed || state.queued < initial;
        if (first_consumption || now - logged >= std::chrono::seconds(1) ||
            (state.queued == 0 && state.available == 0)) {
            queue_log(state, initial, elapsed);
            logged = now;
        }
        if (state.queued == 0 && state.available == 0) {
            if (!consumed) fail("SDL exhausted the queue without observed source consumption; check the real output device");
            break;
        }
        if (now >= deadline)
            fail("SDL playback exceeded the clip-duration + 5-second queue deadline; check the output device/sound server");
        if (now - progressed >= std::chrono::seconds(5))
            fail(consumed ? "SDL playback queue stalled for 5 seconds; check the output device/sound server" :
                            "SDL output consumed no PCM for 5 seconds; check the output device/sound server");
        previous = state;
        SDL_Delay(10);
    }
    // Stream exhaustion is not hardware-buffer exhaustion; allow two device buffers, capped at one second.
    const double drain_ms = std::clamp(2000.0 * buffer_frames / output.freq + 20.0, 20.0, 1000.0);
    SDL_Delay(static_cast<Uint32>(std::ceil(drain_ms)));
    sdl_check(SDL_PauseAudioStreamDevice(stream.get()), "pause SDL output after bounded device-buffer drain");
    const QueueState final = queue_state(stream.get());
    queue_log(final, initial, std::chrono::duration<double>(Clock::now() - started).count());
    if (final.queued != 0 || final.available != 0) fail("SDL PCM remained after the bounded device-buffer drain");
    std::cerr << "SDL source queue and converted output exhausted; device-buffer drain_ms=" << std::ceil(drain_ms)
              << "; queue consumption is not proof of audibility.\n";
}

int run(const Options& config) {
    supercan::Resources resources(config.assets, archive_order);
    const auto resource = resources.get(config.audio);
    const auto clip = [&] {
        try { return supercan::decode_audio(resource.bytes); }
        catch (const std::exception& error) { fail("original audio '" + resource.origin + "': " + error.what()); }
    }();
    std::size_t frames = clip.frame_count();
    if (config.seconds) {
        const double duration = static_cast<double>(frames) / clip.sample_rate;
        if (*config.seconds > duration) fail("--seconds exceeds the decoded clip duration");
        const double requested = std::max(1.0, std::ceil(*config.seconds * clip.sample_rate));
        frames = std::min(frames, static_cast<std::size_t>(requested));
    }
    if (config.play && !config.software_mix && clip.channels > 2)
        fail("--play supports mono/stereo only: source multichannel order is not guaranteed to match SDL's layout; "
             "omit --play to inspect JSON or export original PCM with --pcm");
    const std::string_view rounding = config.software_mix ? native_rounding_name() : std::string_view{};
    const auto mixed = config.software_mix ? render_software_pcm16(clip) : std::vector<std::int16_t>{};
    std::size_t mixed_playback_frames = mixed.size() / 2;
    if (config.seconds && config.software_mix) {
        const double requested = std::max(1.0, std::ceil(*config.seconds * mixed_sample_rate));
        mixed_playback_frames = std::min(mixed_playback_frames, static_cast<std::size_t>(requested));
    }
    if (!config.pcm.empty()) write_pcm(config.pcm, std::as_bytes(std::span(clip.samples)));
    if (!config.mixed_pcm.empty()) write_pcm(config.mixed_pcm, std::as_bytes(std::span(mixed)), true);
    if (config.play) {
        if (config.software_mix) {
            const SDL_AudioSpec input{SDL_AUDIO_S16, 2, static_cast<int>(mixed_sample_rate)};
            play(input, mixed.data(), mixed_playback_frames, true);
        } else {
            const SDL_AudioSpec input{SDL_AUDIO_F32, static_cast<int>(clip.channels), static_cast<int>(clip.sample_rate)};
            play(input, clip.samples.data(), frames, false);
        }
    }
    std::cout << "{\"origin\":";
    json_string(std::cout, resource.origin);
    std::cout << ",\"codec\":";
    json_string(std::cout, supercan::audio_codec_name(clip.codec));
    std::cout << ",\"sample_rate\":" << clip.sample_rate << ",\"channels\":" << clip.channels
              << ",\"frame_count\":" << clip.frame_count() << ",\"pcm_format\":\"f32\",\"pcm_endian\":\""
              << (std::endian::native == std::endian::little ? "little" : "big")
              << "\",\"pcm_layout\":\"interleaved_source_channel_order\"";
    if (config.software_mix) {
        std::cout << ",\"software_mix\":{\"mode\":6,\"route\":\"offline_nonloop_pcm16\","
                     "\"sample_rate\":" << mixed_sample_rate << ",\"channels\":2,\"frame_count\":" << mixed.size() / 2
                  << ",\"pcm_format\":\"s16\",\"pcm_endian\":\"little\",\"pcm_layout\":\"interleaved_left_right\""
                  << ",\"volume\":255,\"pan\":" << (clip.channels == 1 ? 128 : -1)
                  << ",\"pcm16_quantization\":\"native_fenv_rounding_masked_fistp32_then_signed_clamp\""
                     ",\"native_rounding_mode\":";
        json_string(std::cout, rounding);
        std::cout << ",\"original_windows_control_word\":\"unobserved\","
                     "\"original_codec_waveform_bit_parity_proven\":false";
        if (config.play)
            std::cout << ",\"playback_frame_count\":" << mixed_playback_frames << ",\"diagnostic_post_dsp_sdl_gain\":0.1";
        std::cout << '}';
    }
    std::cout << "}\n";
    std::cout.flush();
    if (!std::cout) fail("write JSON metadata to stdout");
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try { return run(options(argc, argv)); }
    catch (const std::exception& error) { std::cerr << "supercan-audio: " << error.what() << '\n'; return 1; }
}
