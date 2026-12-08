#pragma once

// NOVA audio file decoding: WAV (PCM 8 / 16 / 24 / 32-bit, IEEE float 32 / 64, WAVE_FORMAT_EXTENSIBLE) and
// Ogg Vorbis (.ogg, stb_vorbis). Everything decodes to float AudioClip (mono, or interleaved stereo; more than
// two channels are folded down to stereo). Decoding allocates: call it on a loading thread, never in mix().

#include "nova/audio/spatial_audio.hpp"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace nova::audio {

enum class AudioFileFormat : u8 { Unknown = 0, Wav = 1, Ogg = 2 };

// Sniffs the first bytes ("RIFF....WAVE" / "OggS").
[[nodiscard]] AudioFileFormat detect_audio_format(std::span<const u8> bytes) noexcept;

// True for the extensions the engine can load (.wav, .ogg; case-insensitive).
[[nodiscard]] bool is_supported_audio_extension(const std::filesystem::path& path);

// True when this build can decode Ogg Vorbis (stb_vorbis compiled in).
[[nodiscard]] bool ogg_vorbis_supported() noexcept;

[[nodiscard]] std::shared_ptr<AudioClip> decode_wav(std::span<const u8> bytes, std::string* error = nullptr);
[[nodiscard]] std::shared_ptr<AudioClip> decode_ogg(std::span<const u8> bytes, std::string* error = nullptr);
// Picks the decoder from the content (not the extension).
[[nodiscard]] std::shared_ptr<AudioClip> decode_audio(std::span<const u8> bytes, std::string* error = nullptr);
[[nodiscard]] std::shared_ptr<AudioClip> load_audio_file(const std::filesystem::path& path, std::string* error = nullptr);

// 16-bit PCM WAV of a clip (tools, tests, bounce-to-disk).
[[nodiscard]] std::vector<u8> encode_wav16(const AudioClip& clip);

// Length in seconds (0 for an empty clip).
[[nodiscard]] f32 clip_duration_seconds(const AudioClip& clip) noexcept;

} // namespace nova::audio
