# PSPLINK run loop

This repository includes a one-command build-and-launch loop for a PSP that is
already running **PSPLINK** and waiting for the PC over USB.

## Run

From the repository root:

```sh
./psplink-run.sh
```

Or:

```sh
make psplink-run
```

The script builds the normal `EBOOT.PBP` and PSPLINK-compatible unencrypted
`Links2.prx`, starts `usbhostfs_pc` with the repository root mapped as `host0:/`,
waits for the PSPLINK connection, runs `./Links2.prx` through `pspsh`, and then
leaves an interactive `pspsh` shell open. No PRX path or PSP-side shell command
is required.

The PSP must already be booted into PSPLINK before the script starts. This is
the only PSP-side action: PSPLINK must be running and waiting for the USB
connection. The app itself is launched automatically by the script.

The PC needs the PSPDEV toolchain plus the PSPLINK host tools (`usbhostfs_pc`
and `pspsh`) on `PATH`, normally through `$PSPDEV/bin`. The script uses
`nproc` for parallel compilation. The default port is `10000`; override it with
`PSPLINK_PORT=10001 ./psplink-run.sh` or `./psplink-run.sh --port 10001`.

## WSL2 / Windows USB passthrough

On WSL2, the runner detects the PSP Type-B USB device (`054c:01c9`) and calls
`attach-psp-wsl.ps1` through Windows PowerShell.

Windows elevation is only needed for the first `usbipd bind` of a USB device.
The helper requests UAC for that operation only. `usbipd bind` is persistent;
subsequent runs use the ordinary, non-elevated `usbipd attach --wsl`, so UAC
should not appear every time. This matches Microsoft's usbipd-win guidance.

The Windows helper is intentionally retained at
`tools/psplink/attach-psp-wsl.ps1`.

## Linux USB permissions

`usbhostfs_pc` runs as the current user by default; the runner does not ask for
a sudo password every time. If USB access is denied, install the narrowly
matched PSP Type-B udev rule once:

```sh
sudo ./tools/psplink/install-udev-rule.sh
```

Then reconnect the PSP (or detach and reattach it in WSL) and run the launcher
normally. As a temporary fallback, use `./psplink-run.sh --sudo-usb`.

The rule grants access only to USB devices with Sony vendor/product IDs
`054c:01c9`. Review `tools/psplink/50-psplink.rules` before installing it.

## What remains running

After the PRX is launched, `pspsh` stays interactive and `usbhostfs_pc` remains
running so the PSPLINK host filesystem is available for diagnostics. Press
Ctrl-C in that terminal to stop the host connection.
