# PSP cursor and page-load responsiveness fix

This build keeps the earlier cursor/input diagnostic instrumentation and adds
three targeted changes based on `links2.log`.

## Changes

1. **Analog pointer movement no longer runs document hit-testing.**
   `pspgu_mouse_move()` now updates and redraws the PSP pointer without calling
the browser's full mouse-event handler for analog `B_MOVE` or `B_DRAG` samples.
   The trace showed those per-sample callbacks taking tens to hundreds of
   milliseconds on complex pages. Button-edge `B_DOWN` and `B_UP` events still
   use the normal browser handler. The deliberate trade-off is that analog
   drag-selection and dragging page objects are disabled; ordinary pointer
   movement and button clicks remain available.

2. **PSP TLS handshakes run away from the browser event loop.**
   `wolfSSL_connect()` runs on one lower-priority PSP worker at a time. The main
   loop polls for completion and installs the normal socket readiness handler
   when wolfSSL returns WANT_READ/WANT_WRITE. New TLS sessions are queued while
   a worker is active so the PSP backend's shared RNG seed state is not touched
   concurrently. TLS reads/writes on other connections are briefly deferred
   while the worker owns wolfSSL. Cancelling its connection detaches the
   worker-owned SSL object and socket until the poll callback reaps the worker;
   SSL frees for other connections are queued until wolfSSL is idle. If PSP
   cannot create or start the worker, that HTTPS request fails instead of
   falling back to a blocking handshake on the UI thread.

3. **Image decoding is chunked during HTML formatting.**
   `insert_image()` now processes at most the existing `RESTART_SIZE` chunk
   (8 KiB) instead of looping until every already-downloaded byte of an image
   has been decoded inside the page-formatting callback. The decoder receives
   a direct pointer when the chunk is in one cache fragment, or a temporary
   copy of only that chunk when it spans fragments; the complete image is no
   longer defragmented/copied just to decode its first chunk. Remaining chunks
   are processed by the existing image draw/refresh path.

## Diagnostic records

- `CURSOR_ANALOG_MOVE_SKIPPED`: records why passive move hit-testing was skipped.
- `CURSOR_ANALOG_DRAG_DISPATCH`: records restored drag dispatch for scrollbar and
  other held-button interactions.
- `TLS_WORKER`: records worker start, completion, cancellation and creation
  failures.
- Existing `CALLBACK_SLOW`, `INPUT_GAP`, `GU_FRAME_GAP`, `INPUT_SAMPLE`, and
  `CURSOR_APPLY_*` records are retained.

## Validation and limitations

- PSP-mode GNU89 syntax checks passed for `connect.c`, `sched.c`, and `img.c`
  using temporary host-side PSP/wolfSSL header stubs.
- The updated `pspgu_mouse_move()` passed a C++11 syntax check, as did the
  `links.h` header-compatibility check.
- A focused host test passed for cache chunks wholly within one fragment,
  spanning adjacent fragments, and stopping at a gap.
- A real EBOOT/PRX build and PSP runtime test were not possible here because
  the PSPSDK/PSPDEV cross-toolchain is not installed. The PSP-specific worker
  and GU behavior therefore still require testing on the target device.

## Follow-up from run 2

The second run confirmed that the previous blanket skip was too broad: all
2,218 analog movement events were marked skipped, including held-button drag
samples required by the document and bookmarks scrollbars. This revision
restores every `B_DRAG` event while continuing to omit passive `B_MOVE` events.
The new `CURSOR_ANALOG_DRAG_DISPATCH` record makes this distinction visible.

The second run also still contains long callbacks outside the pointer path,
including `image_timer` and `object_timer`; these are retained as separate
known sources of remaining page-load stalls and are not claimed fixed by this
scrollbar regression correction.

## Follow-up from run 2

The second run confirms the previous blanket skip was too broad. The trace
contains 2,218 analog cursor dispatch records: 1,870 were passive `B_MOVE`
records and 348 were held-button `B_DRAG` records. The latter are required by
the document and bookmarks scrollbars. This revision restores every `B_DRAG`
event while continuing to omit passive `B_MOVE` hit-testing. A new
`CURSOR_ANALOG_DRAG_DISPATCH` record makes the distinction visible.

TLS handshakes are now running through the worker path rather than appearing as
long synchronous `psp_ssl_handshake_step` callbacks in the main loop. However,
the second run still shows long non-TLS callbacks: `object_timer` reached
1,006 ms (180 slow records), and `image_timer` reached 685 ms. This revision
adds per-request upcall timing and phase timing around HTML interpretation,
page drawing, script scanning/execution, session transitions, and each image
refresh object. These records are diagnostic only; no speculative changes to
HTML parsing or image conversion have been made before identifying the exact
slow phase.
