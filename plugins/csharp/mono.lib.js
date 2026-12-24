// What Mono asks of JavaScript in a web player (MonoEntry.c), in place of .NET's own dotnet.runtime.js
addToLibrary({
  // Work for the page's event loop, one request at a time: finalizers and the thread pool, then timers
  $n2Mono: { background: false, timer: undefined },

  schedule_background_exec__deps: ['$n2Mono', 'n2_mono_background', '$callUserCallback'],
  schedule_background_exec: () => {
    if (n2Mono.background) return;
    n2Mono.background = true;
    setTimeout(() => {
      n2Mono.background = false;
      callUserCallback(() => _n2_mono_background());
    }, 0);
  },

  mono_wasm_schedule_timer__deps: ['$n2Mono', 'n2_mono_timer', '$callUserCallback'],
  mono_wasm_schedule_timer: (milliseconds) => {
    clearTimeout(n2Mono.timer);
    n2Mono.timer = setTimeout(() => callUserCallback(() => _n2_mono_timer()), milliseconds);
  },

  mono_wasm_browser_entropy: (buffer, length) => {
    // getRandomValues takes at most 64 KB
    for (let at = 0; at < length; at += 65536) {
      crypto.getRandomValues(HEAPU8.subarray(buffer + at, buffer + Math.min(at + 65536, length)));
    }
    return 0;
  },
  mono_wasm_process_current_pid: () => 1,
  mono_wasm_console_clear: () => {},

  // The interpreter's compiler to WebAssembly, switched off by MonoEntry.c. 1: this method stays interpreted
  mono_interp_tier_prepare_jiterpreter: () => 1,
  mono_interp_record_interp_entry: () => {},
  mono_interp_jit_wasm_entry_trampoline: () => 0,
  mono_interp_jit_wasm_jit_call_trampoline: () => {},
  mono_interp_invoke_wasm_jit_call_trampoline: () => {},
  mono_interp_flush_jitcall_queue: () => {},
  mono_wasm_free_method_data: () => {},
});
