// MIT License © 2026 Binary Dice Games
/**
 * @file ogg_video_decoder.hpp
 * @brief genie::ogg_video_decoder -- demuxes an Ogg file and decodes its
 *        Theora video and Vorbis audio streams (spec/16_video/DESIGN.md).
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace bdg::genie {

/**
 * @brief Software decoder for one Ogg Theora (+ optional Vorbis) file.
 *
 * Reads the file through `genie::vfs`, so files inside mounted packages
 * work. `read()` returns the next decoded video frame or audio block in file
 * order; `rewind()` restarts from the first frame for looping. Not
 * thread-safe: one instance is owned by one thread (a video track's decode
 * thread, or a thumbnail worker). No Xiph type is visible in this header.
 */
class ogg_video_decoder {
 public:
  /// @brief One decoded video frame, converted to RGBA.
  struct video_frame {
    std::vector<std::uint8_t> rgba; ///< `width * height * 4` bytes, top row first.
    int width = 0;
    int height = 0;
    double pts_seconds = 0.0; ///< Presentation time from the start of the stream.
  };

  /// @brief What `read()` produced.
  enum class result {
    video,         ///< `frame` holds a new frame.
    audio,         ///< `pcm` holds interleaved f32 samples.
    end_of_stream, ///< Every packet has been decoded.
    error,         ///< Corrupt data or a read failure; nothing more will decode.
  };

  ogg_video_decoder();
  ~ogg_video_decoder();
  ogg_video_decoder(const ogg_video_decoder&) = delete;
  ogg_video_decoder& operator=(const ogg_video_decoder&) = delete;

  /**
   * @brief Open @p path and parse the headers of its first Theora and first
   *        Vorbis stream; any other logical stream is ignored.
   * @return `false` if the file cannot be read, is not Ogg, or has no Theora
   *         stream.
   */
  bool open(const std::filesystem::path& path);

  /// @brief Displayed picture width in pixels (0 before a successful open()).
  int width() const;
  /// @brief Displayed picture height in pixels.
  int height() const;
  /// @brief Duration of one video frame in seconds (1/30 if the stream does
  ///        not declare a frame rate).
  double frame_duration() const;
  /// @brief Whether the file has a Vorbis audio stream.
  bool has_audio() const;
  /// @brief Audio channel count (0 without audio).
  std::uint32_t audio_channels() const;
  /// @brief Audio sample rate in Hz (0 without audio).
  std::uint32_t audio_sample_rate() const;

  /**
   * @brief Decode until the next video frame or audio block is available.
   * @param[out] frame  Written when the result is `result::video`.
   * @param[out] pcm    Written (replaced) with interleaved f32 samples,
   *                    `audio_channels()` per frame, when the result is
   *                    `result::audio`.
   */
  result read(video_frame& frame, std::vector<float>& pcm);

  /**
   * @brief Decode the next audio block only, reading as far ahead in the file
   *        as needed; video packets met on the way stay buffered for
   *        read_video(). Lets a player keep its audio fed while it holds
   *        back video (interleaving is coarse: a page of audio can follow a
   *        second of video).
   * @return `result::audio`, `result::end_of_stream` (also without audio) or
   *         `result::error`.
   */
  result read_audio(std::vector<float>& pcm);

  /// @brief Decode the next video frame only, as read_audio().
  result read_video(video_frame& frame);

  /// @brief Drop the audio packets buffered so far (a player with no audio
  ///        output, which would otherwise keep them all in memory).
  void discard_audio();

  /**
   * @brief Restart decoding from the first frame. Timestamps restart at 0.
   * @return `false` if the file could not be re-read.
   */
  bool rewind();

  /**
   * @brief Go to @p seconds: the next read_video() returns the frame shown at
   *        that time (the last one past the end), and audio starts there too.
   *
   * Reads from the start of the file, but decodes only the picture from the
   * last keyframe before the target.
   * @param cancel  Gives up as soon as it is true; may be null.
   * @return `false` if cancelled or the file could not be re-read.
   */
  bool seek(double seconds, const std::atomic<bool>* cancel = nullptr);

  /**
   * @brief Length of the video in seconds, by counting the frames from the
   *        current position (call it on a fresh decoder). Consumes the stream.
   * @return The seconds counted; 0 if cancelled.
   */
  double scan_duration(const std::atomic<bool>* cancel = nullptr);

 private:
  struct impl;
  std::unique_ptr<impl> impl_;
};

/**
 * @brief Convert one 8-bit Y'CbCr frame to RGBA using BT.601 limited range
 *        (Theora's color spaces), cropping to the picture rectangle.
 *
 * Exposed for tests. Planes are top row first.
 * @param planes      Y', Cb, Cr plane pointers.
 * @param strides     Bytes between rows of each plane.
 * @param x_dec       1 if chroma is halved horizontally, else 0.
 * @param y_dec       1 if chroma is halved vertically, else 0.
 * @param pic_x       Left of the picture rectangle in luma pixels.
 * @param pic_y       Top of the picture rectangle in luma pixels.
 * @param width       Picture width.
 * @param height      Picture height.
 * @param[out] rgba   Resized to `width * height * 4`, alpha 255.
 */
void ycbcr_to_rgba(const std::uint8_t* const planes[3], const int strides[3], int x_dec, int y_dec, int pic_x,
    int pic_y, int width, int height, std::vector<std::uint8_t>& rgba);

} // namespace bdg::genie
