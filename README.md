# wassup - Windows Application Startup System Usage Profiler

`wassup`?! A tiny (~15 KB) startup profiler written in C ([`wassup.c`](wassup.c)
without C runtime) for measuring how long Windows GUI apps take to become ready.
Tastefully vibe coded.

⭐ Please star this project if you like it. ⭐

[![Wassup?](https://media.giphy.com/media/MI4BWxZhZjnvXot8JT/giphy-downsized.gif)](https://media.giphy.com/media/MI4BWxZhZjnvXot8JT/giphy-downsized.gif)

It also grabs the target's handle, thread, module, memory, and I/O usage
snapshot. (No beer required.)

To define a lower bound repository includes a `minwin.exe` baseline, an
extremely minimal (~3 KB) no-CRT Windows GUI app with one blank window and no
controls, yet features a minimal file and window icon (like `wassup`).

## Usage

```powershell
.\wassup.exe -- notepad.exe
.\wassup.exe -n 5 --kill -- "C:\Path With Spaces\App.exe" "quoted argument"
.\wassup.exe -n 3 -t 15 -- my-app.exe /some-argument
```

Example output for `.\wassup.exe -n 5 -k -- .\minwin.exe`:

```text
# .\minwin.exe

| Run  | Status  | ReadyUs | Handles | Threads | Modules | PrivateBytes | WorkingSetBytes | ReadBytes | WriteBytes | ReadOps | WriteOps | Pid    | Association | Win32Error |
| ---: | :------ | ------: | ------: | ------: | ------: | -----------: | --------------: | --------: | ---------: | ------: | -------: | -----: | :---------- | ---------: |
|    1 | Success |   12058 |      87 |       4 |      18 |      1314816 |         8208384 |      3456 |          0 |       1 |        0 |   2344 | Direct      |          - |
|    2 | Success |    8559 |      87 |       4 |      18 |      1323008 |         8220672 |         0 |          0 |       0 |        0 |  22804 | Direct      |          - |
|    3 | Success |    8178 |      87 |       4 |      18 |      1323008 |         8228864 |         0 |          0 |       0 |        0 |  35920 | Direct      |          - |
|    4 | Success |    8084 |      87 |       4 |      18 |      1331200 |         8220672 |         0 |          0 |       0 |        0 |  34280 | Direct      |          - |
|    5 | Success |    8664 |      87 |       4 |      18 |      1318912 |         8216576 |         0 |          0 |       0 |        0 |   9808 | Direct      |          - |
| Min  |       - |    8084 |      87 |       4 |      18 |      1314816 |         8208384 |         0 |          0 |       0 |        0 |      - |           - |          - |
| Mean |       - |    9108 |      87 |       4 |      18 |      1322188 |         8219033 |       691 |          0 |       0 |        0 |      - |           - |          - |
| Max  |       - |   12058 |      87 |       4 |      18 |      1331200 |         8228864 |      3456 |          0 |       1 |        0 |      - |           - |          - |
```

Options: `-n/--runs` 1-1024, `-t/--timeout` 1-3600 seconds, `-k/--kill`, `--help`. Keep `--` before the target command.

## Readiness and safety

- Readiness means a visible, top-level, unowned window has been observed for the
  launched process, a job-managed descendant, or a qualifying same-image
  handoff. Detection comes from window show/foreground events and periodic
  window enumeration delivered through `wassup`'s own message pump, after job
  assignment and resume. There is no check of the target's message pump,
  input-idle state, or window responsiveness.
- This is **not** a measurement of when pixels reach the display, when the
  window finishes rendering, or when the application is usable; it only
  measures when Windows exposes a qualifying window event.
- `--kill` terminates only new processes, never one that existed before launch.
- Launch-to-readiness includes the brief job assignment and resume step. It
  measured 11-22 us locally for the minimal baseline.

Some existing job restrictions can prevent the target from launching.

## Unsupported targets

Packaged Windows apps reached through a different-image launcher are not
currently associated with the launched command. For example, Windows 11
`calc.exe` hands off to the packaged Calculator app, which means `wassup` cannot
reliably find its readiness window with the current process/job matching.

## whenup - Windows Hotkey Event-to-Notification UI Profiler

[`whenup.c`](whenup.c) is a separate, no-CRT companion for measuring how long
Windows shell UI takes to open. It doesn't launch, profile, or terminate the
processes hosting that UI.

```powershell
.\whenup.exe run
.\whenup.exe start -n 10 -c
.\whenup.exe quick-settings -n 5 --close
.\whenup.exe search -n 5 -c
.\whenup.exe notification-center -t 1
```

| Preset | Shortcut | Readiness |
| --- | --- | --- |
| `run` | Win+R | Run is visible and foreground |
| `start` | Tap Win | The Start surface is visible and uncloaked |
| `quick-settings` | Win+A | Quick Settings is visible and uncloaked |
| `search` | Win+Q | Search is visible, uncloaked, and foreground |
| `notification-center` | Win+N | Notification Center is visible, uncloaked, and foreground |

`ReadyUs` is measured from just before injecting the shortcut to observing the
matching surface. `ComposedUs` additionally waits for the next DWM composition frame. The same
per-run timeout bounds that wait. Like `wassup`, `whenup` uses WinEvents and a
periodic window check as a fallback. The timings include input dispatch and
observation or composition delay, not animation completion or readiness to
type.
`ComposedUs` is DWM-composition timed but does not prove that the matched
surface supplied that particular frame. Repeated trials usually measure opening
a surface in a warm host.

Run on an interactive Windows 11 desktop with the target closed, and avoid
interacting with the desktop during measurement. Presets match the shell host
and window class, which can change across Windows builds. By default the target
stays open. `-c`/`--close` is required for multiple runs: it dismisses the surface
with Esc (or a second Win tap for Start) only if focus is still with the
observed surface or Start's Search host, then waits until the surface is
closed (Run) or hidden (the other presets) and no longer holds the foreground.
For Run, `whenup` also waits for the dialog thread to exit. By default, trials
are spaced at least 100 ms apart after dismissal to avoid measuring immediate
reopens. `-i N`/`--interval N` sets this gap in milliseconds for any preset.
The gap is not part of `ReadyUs`.
A failed trial stops the run. The Markdown table reports `Success`, `Timeout`,
or `Failure`; a readiness time is retained when dismissal fails after it was
observed. Failure details go to stderr. Use `-h`/`--help` to list options.

## Build and test

Run from a Visual Studio Developer PowerShell:

```powershell
.\build.ps1
.\test.ps1
```

On an interactive Windows 11 desktop, run `.\shell.ps1` to measure all five
`whenup` presets.

Package the release executables for the active compiler architecture:

```powershell
.\pack.ps1
```

This creates `release\wassup-win-x64.zip`, `release\minwin-win-x64.zip`, and
`release\whenup-win-x64.zip` for an x64 build, or the corresponding
`win-arm64.zip` files for an ARM64 build.

[`minwin.c`](minwin.c) is the baseline: an extremely minimal no-CRT Windows GUI app with one
blank window and no controls. Its 117-byte icon is included, yet `minwin.exe` is
only 2,688 bytes.

`test.ps1` profiles this baseline first, then the installed apps it finds.
