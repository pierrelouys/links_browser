# Links2 PSP diagnostics

## Exact filename and location

The log basename is **`links2.log`**. Its directory is not
hardcoded: startup calls `getcwd()` and constructs the log path from the
working directory supplied by the PSP launcher. No storage-device prefix
or application installation directory is embedded in the logger. It does not
fall back to a guessed device root or install folder if `getcwd()` fails; that
failure and its errno are recorded in the log when logging is available.

When the launcher sets the working directory to the directory containing
`EBOOT.PBP`, the log is created beside `EBOOT.PBP`. The resolved path is
written in the log header. `stdout` and `stderr` are redirected to the log; explicit critical PSP dialogs remain on screen. This
makes the actual launch directory observable rather than assuming a fixed
installation layout.

The file is truncated at each launch and records one run. One PSP I/O handle is
kept open and reused; logging creates no worker thread. A kernel semaphore
serializes complete records from the main and GU-renderer threads. Records are
written as the relevant operations occur.

## Exact issue being investigated

The browser displays **`No more processes`** while loading a page, and PPSSPP
reports **`sceKernelDeleteThread(...): cannot delete current thread`**. The
log is narrowly intended to determine whether the page error is returned by
DNS, `socket()`, nonblocking `connect()`, `read()` or `write()`, and whether a
PSP cleanup path attempts to delete the currently executing thread.

It records:

- The startup URL and `create_session_info()` entry/allocation result.
- Network module, INET stack, resolver and APCTL result codes.
- DNS hostname lookup, returned address, errno and failure.
- TCP `socket()`, nonblocking `fcntl()`, `connect()` and
  `getsockopt(SO_ERROR)` results, including numeric errno.
- Failed nonblocking `read()` / `write()` operations and retryable `EAGAIN`,
  `EWOULDBLOCK` and `EINTR` events.
- Links connection state, numeric errno and the exact `strerror()` text.
- PSP worker and GU-renderer thread UIDs, create/start/exit/wait/delete results,
  plus caller and target IDs.

It does **not** log page bodies, cookies, browsing history or form contents.

## What to send

Reproduce the page-load failure once, then attach **`links2.log`**
from the launch-time working directory (beside `EBOOT.PBP` when the launcher
uses the EBOOT directory as its working directory). The PPSSPP console log is
separate; include it too only if the file log shows a thread UID that needs
correlating with the emulator warning.


## R7: DNS result / EAGAIN diagnosis

The R5 log showed `gethostbyname()` returning a non-NULL host entry whose first
address was `0.0.0.0`. Links incorrectly treated that as success and called
`connect()` on the unspecified address. The PSP network stack returned errno
11 (`EAGAIN`), which the browser rendered as “No more processes”.

R7 bypasses PSP libc `gethostbyname()` for PSP builds and uses the resolver
context created during network startup via `sceNetResolverStartNtoA()`. The
resolver's SCE return value is logged separately from libc errno. The result is
validated before it reaches `dns_found()` and `connect()`.

Inspect `[NET_INIT] resolver NtoA ...` and `[DNS] synchronous result ...`
for resolver success and the returned address. `[NET] DNS callback` logs the
exact dotted IPv4 address passed into the socket setup. A 0.0.0.0 result is
rejected before socket creation.



## R9: connect readiness and import ordering

R8's log ended after `connect pending; waiting for completion`. Its pending
branch registered `connected()` as both writable and exception callback.
Links' select loop processes snapshots of the fd sets, so clearing handlers
inside one callback cannot remove a second callback already present in the
same snapshot. R9 registers the pending TCP connect for writable readiness
only, then reads `SO_ERROR` to obtain the connection result.

R10 still explicitly listed `pspnet_inet`, `pspnet_resolver`, `psputility`
and `pspsdk`. Those are already injected by the `psp-gcc` `*lib` specs. The
duplicates split each module's stub group and trigger the import-fixer warning.
R11 removes those duplicates; only `pspgum` and `pspgu` remain explicit.

Run `make clean && make LINK_VERBOSE=1 FIXUP_VERBOSE=1` to print both the
spec-expanded linker command and the import-fixer stub traversal.

The PSP text-search homepage is `https://lite.duckduckgo.com/lite/`; Google Search
may show a browser-update page to this legacy renderer. `[SELECT] wait` and
`[SELECT] return` log records show the watched descriptor and select result.
`[HTTP] final headers` records the status and content encodings; `TLS_IO` records
decrypted read/write byte counts and errors.

## R11 import-stub fix

The exact R10 link line still repeated four PSP GCC spec-provided libraries.
Do not add `pspnet_inet`, `pspnet_resolver`, `psputility`, `psprtc`, `pspsdk`,
`pspmodinfo`, or `pspuser` to `LIBS`; the compiler driver supplies these. R11
only explicitly links `pspgum` and `pspgu`, then leaves the PSPSDK default and
compiler-spec imports in their intended trailing groups.


## PSP select readiness compatibility

The PPSSPP trace showed `select()` returning zero while fd bits still appeared
set in the diagnostic output. A zero return is a timeout; because some PSP
select layers may leave the input sets untouched on timeout, Links now logs and
clears those stale bits rather than dispatching false read/error callbacks.
Positive-count mismatches are logged separately. Look for `[SELECT] timeout
retained` and `[SELECT] ready count mismatch` in `links2.log`.

The log file is now named `links2.log` and is created in the launch working
directory (normally beside `EBOOT.PBP`). Routine stdio output goes there too;
critical triangle-to-continue dialogs remain visible on the PSP screen.

## Cursor / analog-stick stall trace (2026-11-15)

This diagnostic pass adds observation only. It does not change the stick scale,
input timer interval, cursor bounds, event dispatch, or renderer scheduling.
The controller is sampled by the Links `pspInputThread()` timer callback in the
main select/event-loop thread; it is not polled by the GU render thread. The
callback names below are captured at timer, fd-handler, and bottom-half
registration sites, so the logs can correlate a missed sample with the last
browser callback that occupied the event loop.

### Input-to-cursor records

- `[INPUT_START]`: confirms `pspInputThread()` as the controller-sampling
  callback, its 10 ms timer rearm, 1 ms yield, analog centre and speed factor.
- `[INPUT_AXIS_START]` / `[INPUT_AXIS_RELEASE]`: transition into or out of a
  non-centred analog-stick reading (`Lx` or `Ly` differs from 128).
- `[INPUT_SAMPLE]`: at most once per 50 ms while the stick is off centre.
  Includes raw axes, axis change since the previous report, raw offset from
  centre, the integer-scaled `(dx,dy)`, configured speed factor, buttons,
  L-trigger state, cursor coordinates, and callback-context snapshot.
- `[INPUT_BUTTON]`: controller latch make/break/press masks and prior button
  mask. `[INPUT_READ_ERROR]` records negative controller API results.
- `[INPUT_NO_CURSOR_MOVE]`: the stick is off centre, the cursor is not in
  viewport-pan or Danzeff mode, and the cursor coordinates did not change
  after dispatch. It reports raw axes, calculated delta, before/after cursor
  coordinates, repeat count, duration of the no-movement run, device/handler
  availability, and the active/recent callback context. The `reason` field
  distinguishes `scaled_delta_zero`, `cursor_at_boundary`,
  `missing_device_or_handler`, and a coordinate-unchanged dispatch that needs
  inspection.
- `[INPUT_CURSOR_SUPPRESSED]`: the stick is off centre but pointer dispatch is
  routed elsewhere: `mode=viewport_pan` means the L-trigger is routing the
  stick to viewport offsets; `mode=danzeff` means the on-screen keyboard owns
  the input. This is separate from a failed cursor dispatch.
- `[INPUT_VIEWPORT_PAN]`: actual viewport offset movement while the L-trigger
  is held.

### Cursor application and active function

- `[CURSOR_APPLY_BEGIN]` / `[CURSOR_APPLY_END]`: raw delta, cursor coordinates
  before and after clamping, virtual-screen bounds, event flags, active device
  and mouse-handler availability, whether the cursor moved, mouse-handler
  runtime, redraw runtime, total runtime, dirty state and callback context.
  These records are throttled to one pair per 50 ms while non-zero movement is
  being applied.
- `[CURSOR_HANDLER_SKIP]`: cursor coordinates changed or were evaluated but
  there was no current device or mouse handler to receive the event.
- `[CURSOR_SET]`: other direct cursor coordinate assignments through
  `pspSetMouse()`.
- `[CALLBACK_SLOW]`: a timer, fd read/write/error callback, bottom half, mouse
  handler, or terminal redraw taking at least 4 ms. Each record names the
  callback kind and function and includes its registered detail string and
  measured duration. `[INPUT_CALLBACK_SLOW]` separately records the
  `pspInputThread()` body taking at least 4 ms; the enclosing timer callback
  record includes its explicit 1 ms yield and timer rearm.
- `[INPUT_GAP]`: more than 20 ms between successive controller timer callbacks.
  The context snapshot contains the active callback and most recently
  completed callback, including its measured duration. Any callback taking at
  least 4 ms also has its own `[CALLBACK_SLOW]` record with the full registered
  detail string, plus time spent waiting for the log semaphore and inside
  `sceIoWrite()`. The context snapshot also carries those two logger timings
  for the most recently completed callback. This is intended to expose the
  function that delayed the next sample and quantify logger overhead rather
  than assuming it.
- `[SELECT_GAP]` records a select-loop timer-check gap of at least 20 ms;
  `[SELECT_WAIT]` records `loop_select()` waits of at least 20 ms.

### Renderer correlation

- `[GU_FRAME_GAP]`: at least 50 ms between dirty-frame render starts; includes
  the GU thread UID.
- `[GU_FRAME_SLOW]`: a dirty frame taking at least 30 ms, including the vblank
  wait and buffer swap; includes the GU thread UID.

Sampling and cursor records are rate-limited to 20 reports per second per
continuous condition; slow callbacks and gaps are logged when they cross their
thresholds. `CALLBACK_SLOW` distinguishes callback runtime from diagnostic
logging semaphore wait and file-write time, so a slow callback is not
attributed to file output without measurements. Timestamps use `sceKernelGetSystemTimeLow()` microseconds and wrap
with the PSP clock counter. The structured output remains in `links2.log` in
the launch working directory.

### Reproduction and evidence to return

Open the page that normally causes the pause, then hold the analog stick away
from centre during the pause for at least a few controller samples. Release
and repeat once with the L-trigger not held, if possible. Return the complete
`links2.log` from that run. The key sequence to compare is:

`INPUT_SAMPLE` → `INPUT_NO_CURSOR_MOVE` or `INPUT_CURSOR_SUPPRESSED` →
`CURSOR_APPLY_BEGIN` / `CURSOR_APPLY_END` → `INPUT_GAP` / `CALLBACK_SLOW` /
`SELECT_GAP` → `GU_FRAME_GAP` / `GU_FRAME_SLOW`.

A log captured on the affected page is required to identify the actual culprit;
source inspection alone cannot establish which callback is stalling on the
user's device.


### Follow-up page-load callback detail

The next diagnostic build adds these records for residual page-load stalls:

- `[OBJECT_UPCALL_SLOW]`: duration of the callback invoked by `object_timer`,
  request ID, callback family (`fd_loaded`, `ses_finished_1st_state`, or
  `other`), request state, received byte count, and a bounded URL.
- `[PAGE_PHASE_SLOW]`: slow `html_interpret` or `draw_fd` phases inside
  `fd_loaded`, plus script tag scanning and script queue execution when enabled.
- `[SESSION_WTD_SLOW]`: time spent in the session's `wtd` transition callback.
- `[IMAGE_REFRESH_OBJECT_SLOW]`: time spent drawing one image-refresh object,
  including object bounds and draw callback address.
- `[CURSOR_ANALOG_DRAG_DISPATCH]`: confirms that a held-button analog drag
  sample is delivered to the browser mouse handler. Passive `B_MOVE` continues
  to be skipped and is logged as `[CURSOR_ANALOG_MOVE_SKIPPED]`.
