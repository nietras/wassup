# wassup - Windows Application Startup System Usage Profiler

`wassup`?! A tiny (~15 KB) startup profiler written in C ([`wassup.c`](wassup.c)
without C runtime) for measuring how long Windows GUI apps take to become ready.
Tastefully vibe coded.

⭐ Please star this project if you like it. ⭐

[![Wassup?](https://media.giphy.com/media/MI4BWxZhZjnvXot8JT/giphy-downsized.gif)](https://media.giphy.com/media/MI4BWxZhZjnvXot8JT/giphy-downsized.gif)

It also grabs the target's handle, thread, module, memory, and I/O usage
snapshot. (No beer required.)

For profiling Windows shell UI opened by keyboard shortcuts, see the related
standalone tool [whenup](https://github.com/nietras/whenup).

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

## Build and test

Run from a Visual Studio Developer PowerShell:

```powershell
.\build.ps1
.\test.ps1
```

Package the release executables for the active compiler architecture:

```powershell
.\pack.ps1
```

This creates `release\wassup-win-x64.zip` and
`release\minwin-win-x64.zip` for an x64 build, or the corresponding
`win-arm64.zip` files for an ARM64 build.

[`minwin.c`](minwin.c) is the baseline: an extremely minimal no-CRT Windows GUI app with one
blank window and no controls. Its 117-byte icon is included, yet `minwin.exe` is
only 2,688 bytes.

`test.ps1` profiles this baseline first, then the installed apps it finds.
