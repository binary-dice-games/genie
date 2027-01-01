// MIT License © 2026 Binary Dice Games
/**
 * @file main_thread.hpp
 * @brief Runs a function on the browser's main thread, where Web Audio lives.
 */
#pragma once

#include <type_traits>

#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#endif

namespace bdg::genie {

// Runs @p fn on the browser main thread and waits for it, in the browser
// (Emscripten pthreads) build; elsewhere just calls it. miniaudio's Web
// Audio backend reaches window.miniaudio and AudioContext through EM_ASM,
// which only exist on the main thread, while an audio_manager is built and
// destroyed on an RMI worker thread (spec/20_webassembly/DESIGN.md section
// 7). The main thread keeps servicing proxied calls even while it waits on
// a lock, so this can't deadlock against the render frame.
template <typename Fn>
void run_on_browser_main_thread(Fn&& fn) {
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
  if (!emscripten_is_main_browser_thread()) {
    using fn_t = std::remove_reference_t<Fn>;
    emscripten_proxy_sync(
        emscripten_proxy_get_system_queue(),
        emscripten_main_runtime_thread_id(),
        [](void* arg) { (*static_cast<fn_t*>(arg))(); },
        &fn);
    return;
  }
#endif
  fn();
}

} // namespace bdg::genie
