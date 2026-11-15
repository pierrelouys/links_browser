# PSP network recovery notes — 2026-11-15

## What the attached run showed

At about 74.626 seconds, the browser began receiving negative results from its main-loop `loop_select()` call. The log then contained 2,873 `SELECT` failures through the end of the run. The first group reported `errno=0`; later failures reported `errno=11`. The input and timer callbacks continued, but after the first failure the log no longer showed normal HTTP response progress or TLS-worker completions. That is consistent with the browser continuing to run its timers while failing to dispatch socket readiness callbacks.

The trace does **not** prove that the remote servers or Wi-Fi link failed. It shows the local socket wait path stopped delivering events. The log also showed successful DNS resolution, TCP completion and HTTPS responses shortly before the collapse.

## What changed

- PSP socket waiting now uses the native `sceNetInetPoll()` API with millisecond timeouts, rather than routing socket readiness through the newlib `select()` wrapper.
- The PSP socket poll is built from the existing Links read/write/error handler registrations and maps readiness back to the existing event-loop callbacks.
- If an aggregate poll call fails, the code probes registered descriptors individually. `POLLNVAL` and per-descriptor `EBADF` are sent through the descriptor's existing cleanup callback, so one invalid socket need not starve other connections.
- Successful zero-time descriptor probes are not mistaken for a real timeout. If none is ready, the code performs a blocking native `sceNetInetSelect()` wait; this avoids a tight event-loop spin while aggregate poll is failing.
- If aggregate and per-descriptor poll calls are unavailable, the code falls back to native `sceNetInetSelect()` with the PSPSDK `SceNetInetTimeval` layout. If that aggregate select also fails, it probes each descriptor separately, dispatching invalid-fd cleanup and preserving readiness from healthy descriptors.
- `POLLHUP` is dispatched through one handler only (read first, or write for write-only connecting sockets). This prevents a close/EOF callback from freeing connection state before a second callback for the same descriptor runs.
- The PSP signal wakeup pipe is no longer registered. This port does not install POSIX signal handlers, so the pipe had no producer and was not needed in the PSP event loop.
- A failed wait no longer emits the misleading “Network event loop failed” prompt on every pass or dispatches the undefined fd sets returned by a failed wait. The loop backs off briefly and retries while preserving timers.

## Diagnostics to inspect in the next run

- `SELECT_POLL aggregate poll failed`: aggregate native poll failed; includes the PSP errno, newlib errno, active descriptor count and timeout.
- `SELECT_POLL member`: fd number, requested event mask, active callback names and connection data pointer.
- `SELECT_POLL single-fd probe failed`: identifies an individual descriptor that cannot be polled.
- `SELECT_POLL individual poll recovery dispatched`: confirms that ready sockets were recovered despite aggregate poll failure.
- `SELECT_POLL POLLNVAL`: the PSP poll API reported an invalid descriptor; the registered callback will be invoked for cleanup.
- `SELECT_POLL native sceNetInetSelect fallback failed`: both aggregate native poll and the correctly typed native select fallback failed.
- `SELECT_POLL native single-fd select probe failed`: shows which individual descriptors still fail the native select probe.
- `SELECT_POLL native individual recovery dispatched`: indicates readiness/invalid-fd callbacks were recovered even after aggregate poll and select failed.

The underlying trigger for the original negative `select()` results is not established by the old log because it did not record the input fd-set membership or the raw socket-library error separately. The new diagnostics are intended to expose that cause if the native poll path also encounters it.

## Validation limits

The PSP poll mapping, timeout conversion, blocking fallback after successful zero-time probes, single-callback HUP handling, per-fd poll recovery and per-fd native-select recovery were compiled and exercised with host-side PSP API stubs. The full PSPSDK cross-compiler is not installed in this environment, so an actual EBOOT build and on-device/PPSSPP runtime test have not been performed.
