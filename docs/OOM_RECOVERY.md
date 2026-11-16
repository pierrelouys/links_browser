# PSP out-of-memory recovery

The PSP build now treats an allocation failure as a recoverable browser event
rather than immediately calling `fatal_tty_exit()`.

## Recovery sequence

1. `mem_alloc`, `mem_calloc`, and `mem_realloc` use PSP-aware allocator wrappers
   that record the requested size and source location.
2. On the first failure, the runtime releases its 96 KiB emergency reserve and
   makes up to 16 bounded `SH_FREE_ALL` cache sweeps. It deliberately keeps the
   cache-upcall registry intact; it does not call `free_all_caches()`.
3. The failed allocation is retried once. Successful retries are recorded as
   `OOM_RECOVERED` and execution continues.
4. If the retry still fails, the PSP `setjmp` fallback unwinds protected browser
   callbacks to the main event loop. The active page load and deferred navigation
   are canceled. The current frame tree is reset with `reinit_f_data_c()` while
   preserving URL history; this detaches any partially formatted document before
   the error dialog is dismissed and the underlying window is redrawn.
5. The 96 KiB emergency reserve remains released after recovery. It is not
   immediately reallocated while the alert is visible, avoiding a second memory
   shortage during dialog teardown and redraw. A localized `Out of memory` modal
   is displayed and the event loop continues so the user can keep browsing.
6. A second OOM while constructing the recovery dialog is detected and
   suppressed to prevent recursive recovery loops.

## Diagnostics

The persistent log records:

- `OUT_OF_MEMORY`: operation, requested bytes, allocation file/line, last
  sampled available memory, PSP free/largest block, request ID and URL.
- `OOM_RECLAIM`: cache-release start/end and PSP free-memory figures.
- `OOM_RECOVERED`: an allocation succeeded after cache reclamation.
- `OOM_RECOVERY`: request cancellation, frame-tree reset, dialog display and recovery completion.
- `OOM_DIALOG_ACK`: confirms the OK action ran immediately before the dialog window is removed and the underlying terminal is redrawn.

The PSP memory sampler remains separate from the browser allocator. It is not
used as an allocation guarantee; the actual allocator result decides whether
an allocation can proceed.

## Scope and validation

The recovery path covers Links2 `mem_alloc`, `mem_calloc`, `mem_realloc`, and
PSP bitmap/icon allocations that previously called `malloc_oom()` directly.
It preserves the browser's existing cache registry and aborts the in-progress
page load rather than discarding bookmarks or the previous page.

The modified PSP C sources pass GNU89 syntax checks with local PSPSDK stubs,
and the shared header passes C++11 syntax validation. A real PSPSDK link and
on-device recovery test still need to be performed.
