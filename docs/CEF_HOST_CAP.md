# CefHostCap: the launcher overlay frame cap

## What it is

On installations where the server launcher draws its interface through CEF, the overlay clamps its own
frame pacing to 144 and the game sits at that value even on a faster display. A live session shows the
shape of it: with the overlay page open the renderer reported `Render=38-47 FPS` while `Gpu=3.59ms` and
`RTms=2.34/0.05/0.29` - the frame was waiting on the overlay, not on the GPU - and the same build
reported `Render=456-706 FPS` with the page closed.

The constant is compiled into the packed `UPX0` section of the launcher's game-side `loader.dll`, which is
a module already mapped into our process. `CefHostCap=1` rewrites it from 144 (`0x90`) to 1000 (`0x3E8`).

## Scope: this process only

The same constant also exists in the launcher's `cef_host.exe` child. That is a different process, and
reaching it would mean `OpenProcess(PROCESS_VM_WRITE)`, `VirtualProtectEx` and `WriteProcessMemory` in the
import table of `ModernCore.asi` - the exact shape an AV heuristic or a server-side import check is
written to notice. No off-by-default key makes that trade worth taking, so it is out of scope here: the
plugin patches the loader's own bytes through the same protection/write/flush path as every other patch it
applies, and imports nothing new.

Whether the loader-side site alone moves the cap is not established - the measurements above cover both
sides together. If a focused session shows `Render=` unchanged with this on, the clamp lives in
`cef_host.exe` and this feature cannot be done from inside the plugin at all; the honest outcome then is
to remove it rather than keep a key that pretends to work.

## Enablement

`ModernCore.ini`:

```ini
CefHostCap=0
```

`0` is the default. The key is read once at boot; there is no `/mc` toggle, because undoing a patch that
the loader has already run past is not the same operation as applying it.

## What exactly is patched

| Module | Section | Sites | Bytes (from -> to) |
|---|---|---|---|
| `loader.dll` | `UPX0` | 1 | `3D 90 00 00 00 89 C3 B8 90 00 00 00` -> `3D E8 03 00 00 89 C3 B8 E8 03 00 00` |

The site is matched as a whole, including the surrounding instructions: a partial match is not a match.

## Compatibility

The pattern was taken from one launcher build. There is no attempt to recognise another build:

- if the pattern is absent, nothing is written;
- if the pattern matches twice, nothing is written: the pattern no longer identifies one site;
- the log carries the module `TimeDateStamp` and `SizeOfImage`, so a build that does not match can be
  reported with something actionable;
- a launcher update will most likely disable the feature until the table is refreshed. That is the
  intended behaviour, not a bug: guessing at a shifted site means writing into an unknown instruction.

## Failure behaviour

| Stage | Failure | What happens |
|---|---|---|
| Headers | `loader.dll` not loaded, unreadable, or `UPX0` absent | nothing is patched, one log line |
| Headers | DOS/NT signature, optional header, section table or `SizeOfImage` inconsistent | nothing is patched, the exact reason is logged |
| Scan | no match | nothing is patched |
| Scan | two matches | nothing is patched |
| Scan | the site already holds the replacement | counted as patched, not rewritten |
| Write | the page could not be made writable, or did not hold what the scan saw | the failing site is reverted, then anything written before it, in reverse order |
| Verify | the bytes do not read back | same rollback, reported as `read-back mismatch` |
| Rollback | a revert itself failed | counted and logged as the one state that needs a game restart |

Nothing is retried after the first attempt: a failed run ends with one line per stage that failed and
leaves the cap as it was.

## Threading and blocking

- The walk runs on one worker thread created from the device-ready callback, so a 64 KiB-window scan over
  the section never happens inside device creation. `DllMain` is not touched: no thread may be started
  under the loader lock, and the loader has to be fully mapped before its `UPX0` section is worth reading.
- The scan is bounded: sections larger than 64 MiB are not walked, and the walk itself is 64 KiB windows
  with pattern overlap, so a self-contradicting header cannot turn it into a long read.
- `InstallCefHostCap()` is single-shot: a second call (for example a second device-ready after a device
  loss) logs and returns instead of racing a second scan against the first one's writes.

## What it does not do

- it does not touch another process, and it does not open one;
- it does not touch launcher configuration files, only code bytes already mapped in our address space;
- it does not retry, resume, or schedule another attempt later in the session;
- it does not try to be version-agnostic;
- it makes no assumption about whether the server tolerates a rewritten cap. On a setup that inspects the
  module it is loaded into, this is exactly the kind of change that can be treated as tampering, which is
  why the feature is off by default and documented before it is switched on.

## Reporting a mismatch

Three log lines are enough:

```
CefHostCap: headers: loader.dll UPX0 at 0x... size ..., image ... bytes, stamp ........
CefHostCap: scan: loader.dll UPX0 has no match of the 12-byte clamp #0 (launcher build differs?)
CefHostCap: headers:  (or) write:  (or) rollback:  ... with the reason
```
