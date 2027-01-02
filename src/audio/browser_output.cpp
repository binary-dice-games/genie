// MIT License © 2026 Binary Dice Games
/// @file browser_output.cpp
/// @brief The browser build's audio output: a mixing thread, a ring buffer in
///        the shared wasm memory, and an AudioWorklet that plays it.
#include "src/audio/browser_output.hpp"

#include "src/audio/main_thread.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <utility>

#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
#include <emscripten/em_js.h>

// Runs in the AudioWorklet, on the browser's audio thread. Its source is a
// string so that Closure does not rename what the worklet API looks up.
static const char* const kWorklet = R"js(
registerProcessor('genie-output', class extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const [memory, ring, frames] = options.processorOptions;
    this.counters = new Uint32Array(memory, ring, 4); // written, played, missed, closed
    this.samples = new Float32Array(memory, ring + 16, frames * 2);
    this.mask = frames - 1;
  }
  process(inputs, outputs) {
    const c = this.counters, [left, right] = outputs[0], n = left.length;
    if (Atomics.load(c, 3)) return false;
    const written = Atomics.load(c, 0), played = Atomics.load(c, 1);
    if (((written - played) >>> 0) < n) {
      if (written) Atomics.add(c, 2, 1);
      return true; // silence
    }
    for (let i = 0; i < n; ++i) {
      const at = ((played + i) & this.mask) * 2;
      left[i] = this.samples[at];
      right[i] = this.samples[at + 1];
    }
    Atomics.store(c, 1, played + n);
    return true;
  }
});
)js";

// clang-format off
// Main thread only. Returns an id, 0 without Web Audio worklets. The browser
// keeps the context suspended until the player touches the page.
EM_JS(int, genie_audio_open, (const char* worklet, void* ring, int frames), {
  var Context = globalThis.AudioContext || globalThis.webkitAudioContext;
  if (!Context || !globalThis.AudioWorkletNode) return 0;
  var context = new Context({"latencyHint": "interactive"});
  if (!context.audioWorklet) { context.close(); return 0; }
  var wake = function() {
    if (context.state !== "running" && context.state !== "closed") context.resume().catch(function() {});
  };
  ["touchend", "click", "keydown"].forEach(function(type) { document.addEventListener(type, wake, true); });
  var url = URL.createObjectURL(new Blob([UTF8ToString(worklet)], {"type": "text/javascript"}));
  context.audioWorklet.addModule(url).then(function() {
    if (context.state === "closed") return;
    var node = new AudioWorkletNode(context, "genie-output", {
      "numberOfInputs": 0, "outputChannelCount": [2], "processorOptions": [HEAPU8.buffer, ring, frames]});
    node.connect(context.destination);
  }).catch(function(e) { console.error("[genie] no sound: " + e); })
    .finally(function() { URL.revokeObjectURL(url); });
  var all = globalThis["genieAudio"] = globalThis["genieAudio"] || [];
  return all.push({"context": context, "wake": wake});
});

EM_JS(int, genie_audio_rate, (int id), {
  return globalThis["genieAudio"][id - 1]["context"].sampleRate;
});

EM_JS(void, genie_audio_close, (int id), {
  var output = globalThis["genieAudio"][id - 1];
  ["touchend", "click", "keydown"].forEach(function(type) {
    document.removeEventListener(type, output["wake"], true);
  });
  output["context"].close();
});
// clang-format on
#endif

namespace bdg::genie {

std::unique_ptr<browser_output> browser_output::open() {
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
  auto ring = std::make_unique<output_ring>();
  int id = 0, rate = 0;
  run_on_browser_main_thread([&] {
    id = genie_audio_open(kWorklet, ring.get(), output_ring::kFrames);
    rate = id ? genie_audio_rate(id) : 0;
  });
  if (!id)
    return nullptr;
  std::unique_ptr<browser_output> out{new browser_output};
  out->ring_ = ring.release();
  out->id_ = id;
  out->sample_rate_ = static_cast<std::uint32_t>(rate);
  return out;
#else
  return nullptr;
#endif
}

browser_output::~browser_output() {
  stop_ = true;
  if (thread_.joinable())
    thread_.join();
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
  ring_->closed = 1;
  run_on_browser_main_thread([this] { genie_audio_close(id_); });
#endif
}

void browser_output::start(mix_function mix) {
  mix_ = std::move(mix);
  thread_ = std::thread([this] { run(); });
}

void browser_output::run() {
  constexpr std::uint32_t kBlock = 256;
  std::array<float, kBlock * 2> block;
  output_pacer pacer(sample_rate_);
  while (!stop_) {
    std::uint32_t written = ring_->written;
    for (std::uint32_t due = pacer.due(written, ring_->played, ring_->missed); due > 0 && !stop_;) {
      const std::uint32_t frames = std::min(due, kBlock);
      mix_(block.data(), frames);
      const std::uint32_t at = written & (output_ring::kFrames - 1);
      const std::uint32_t first = std::min(frames, output_ring::kFrames - at);
      std::memcpy(ring_->samples + at * 2, block.data(), first * 2 * sizeof(float));
      std::memcpy(ring_->samples, block.data() + first * 2, (frames - first) * 2 * sizeof(float));
      written += frames;
      ring_->written = written; // the worklet may read them from here on
      due -= frames;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  }
}

} // namespace bdg::genie
