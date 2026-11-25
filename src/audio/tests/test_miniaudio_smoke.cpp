// MIT License © 2026 Binary Dice Games
// Smoke test for the vendored miniaudio dependency itself
// (spec/10_audio/DESIGN.md) -- not genie::audio_manager, which doesn't exist
// yet at this step. Proves a `noDevice` engine (no real audio hardware touched,
// safe for any CI runner) can decode and mix a tiny in-memory-generated WAV
// file.
#include <gtest/gtest.h>

#include <miniaudio.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

// Builds a minimal 16-bit PCM mono WAV file containing a short sine wave.
// Content doesn't matter for this test beyond "not silence" and "has a
// finite, known length" -- this is the simplest format miniaudio decodes
// without any external fixture file.
std::vector<std::uint8_t> make_sine_wav(std::uint32_t sample_rate, std::uint32_t frame_count) {
  std::vector<std::int16_t> samples(frame_count);
  for (std::uint32_t i = 0; i < frame_count; ++i) {
    double t = static_cast<double>(i) / static_cast<double>(sample_rate);
    samples[i] = static_cast<std::int16_t>(8000.0 * std::sin(2.0 * 3.14159265358979323846 * 440.0 * t));
  }

  std::uint32_t data_bytes = frame_count * sizeof(std::int16_t);
  std::uint32_t byte_rate = sample_rate * sizeof(std::int16_t);
  std::uint16_t block_align = sizeof(std::int16_t);

  std::vector<std::uint8_t> out;
  auto put_bytes = [&](const void* p, std::size_t n) {
    const auto* b = static_cast<const std::uint8_t*>(p);
    out.insert(out.end(), b, b + n);
  };
  auto put_u32 = [&](std::uint32_t v) { put_bytes(&v, sizeof(v)); };
  auto put_u16 = [&](std::uint16_t v) { put_bytes(&v, sizeof(v)); };

  out.reserve(44 + data_bytes);
  put_bytes("RIFF", 4);
  put_u32(36 + data_bytes);
  put_bytes("WAVE", 4);
  put_bytes("fmt ", 4);
  put_u32(16); // fmt chunk size
  put_u16(1); // PCM
  put_u16(1); // mono
  put_u32(sample_rate);
  put_u32(byte_rate);
  put_u16(block_align);
  put_u16(16); // bits per sample
  put_bytes("data", 4);
  put_u32(data_bytes);
  put_bytes(samples.data(), data_bytes);
  return out;
}

} // namespace

TEST(MiniaudioSmokeTest, NoDeviceEngineConstructsAndTearsDownRepeatedly) {
  for (int i = 0; i < 3; ++i) {
    ma_engine_config config = ma_engine_config_init();
    config.noDevice = MA_TRUE;
    config.channels = 2;
    config.sampleRate = 48000;

    ma_engine engine;
    ASSERT_EQ(ma_engine_init(&config, &engine), MA_SUCCESS);
    ma_engine_uninit(&engine);
  }
}

TEST(MiniaudioSmokeTest, NoDeviceEngineMixesAndFinishesATinyClip) {
  constexpr std::uint32_t kSampleRate = 48000;
  constexpr std::uint32_t kFrameCount = kSampleRate / 10; // 100ms clip

  auto wav_bytes = make_sine_wav(kSampleRate, kFrameCount);

  auto tmp_path = std::filesystem::temp_directory_path() / "genie_miniaudio_smoke.wav";
  {
    std::ofstream out(tmp_path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(wav_bytes.data()), static_cast<std::streamsize>(wav_bytes.size()));
  }

  ma_engine_config config = ma_engine_config_init();
  config.noDevice = MA_TRUE;
  config.channels = 2;
  config.sampleRate = kSampleRate;

  ma_engine engine;
  ASSERT_EQ(ma_engine_init(&config, &engine), MA_SUCCESS);

  ma_sound sound;
  // MA_SOUND_FLAG_DECODE: fully decode up front (no ASYNC) so the sound is
  // immediately ready to read from -- appropriate for a fixture this small;
  // real playback (audio_manager, Step 19) always uses ASYNC/STREAM instead,
  // since it runs on the shared render thread and must never block on a
  // synchronous decode.
  ASSERT_EQ(
      ma_sound_init_from_file(
          &engine, tmp_path.string().c_str(), MA_SOUND_FLAG_DECODE, nullptr, nullptr, &sound),
      MA_SUCCESS);
  ASSERT_EQ(ma_sound_start(&sound), MA_SUCCESS);

  std::vector<float> mix_buffer(2 * 1024, 0.0f);
  bool heard_non_silence = false;
  bool finished = false;
  for (int iter = 0; iter < 200 && !finished; ++iter) {
    ma_uint64 frames_read = 0;
    ASSERT_EQ(ma_engine_read_pcm_frames(&engine, mix_buffer.data(), 1024, &frames_read), MA_SUCCESS);
    for (ma_uint64 i = 0; i < frames_read * 2; ++i) {
      if (mix_buffer[i] != 0.0f) {
        heard_non_silence = true;
        break;
      }
    }
    if (ma_sound_at_end(&sound))
      finished = true;
  }

  EXPECT_TRUE(heard_non_silence);
  EXPECT_TRUE(finished);
  EXPECT_FALSE(ma_sound_is_playing(&sound));

  ma_sound_uninit(&sound);
  ma_engine_uninit(&engine);

  std::error_code ec;
  std::filesystem::remove(tmp_path, ec);
}
