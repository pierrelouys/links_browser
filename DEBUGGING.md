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
kept open and reused; logging creates no worker thread or semaphore. Records
are written as the relevant operations occur.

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
