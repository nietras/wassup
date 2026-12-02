#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>

enum {
    DefaultRuns = 1,
    DefaultTimeoutSeconds = 1,
    DefaultIntervalMilliseconds = 100,
    MaximumRuns = 1024,
    MaximumTimeoutSeconds = 3600,
    MaximumIntervalMilliseconds = 60000,
    MaximumArgumentLength = 31,
    MaximumWindowClassLength = 63,
    DismissTimeoutMilliseconds = 5000,
    WindowCheckIntervalMilliseconds = 1,
    MicrosecondsPerSecond = 1000000,
    MillisecondsPerSecond = 1000,
    MicrosecondsPerMillisecond = MicrosecondsPerSecond / MillisecondsPerSecond,
    KeyDownMask = 0x8000,
    WinKeyOnly = 0,
    MaximumUnsignedDigits = 20,
    RunColumnWidth = 4,
    StatusColumnWidth = 7,
    ReadyUsColumnWidth = 10,
    ComposedUsColumnWidth = 10,
    TableColumnPadding = sizeof("  |") - 1,
    MaximumTableLineLength = sizeof("|" "\r\n") + 4 * TableColumnPadding
        + RunColumnWidth + StatusColumnWidth + ReadyUsColumnWidth + ComposedUsColumnWidth
};

typedef struct Preset {
    const WCHAR* name;
    const char* label;
    WORD key;
    const WCHAR* windowClass;
    const WCHAR* executable;
    BOOL requireForeground;
} Preset;

typedef struct Options {
    DWORD runs;
    DWORD timeoutSeconds;
    DWORD intervalMilliseconds;
    BOOL closeAfterReadiness;
    const Preset* preset;
} Options;

typedef enum WaitPhase {
    WaitReady,
    WaitFocus,
    WaitClosed,
    WaitInterval
} WaitPhase;

typedef enum WaitResult {
    WaitSuccess,
    WaitTimeout,
    WaitError
} WaitResult;

typedef enum RunStatus {
    RunSuccess,
    RunFailure,
    RunTimeout
} RunStatus;

typedef struct RunResult {
    ULONGLONG readyUs;
    ULONGLONG composedUs;
    RunStatus status;
    const char* error;
    BOOL hasReady;
    BOOL hasComposed;
} RunResult;

typedef struct ReadyState {
    DWORD shellProcessId;
    BOOL measuring;
    DWORD triggerTick;
    HWND window;
    LARGE_INTEGER timestamp;
} ReadyState;

static const WCHAR coreWindowClass[] = L"Windows.UI.Core.CoreWindow";

static const Preset presets[] = {
    // Win+R
    { L"run", "Run", 'R', L"#32770", NULL, TRUE },
    // Tap and release Win.
    { L"start", "Start", WinKeyOnly, coreWindowClass, L"StartMenuExperienceHost.exe", FALSE },
    // Win+A
    { L"quick-settings", "Quick Settings", 'A', L"ControlCenterWindow", L"ShellHost.exe", FALSE },
    // Win+Q
    { L"search", "Search", 'Q', coreWindowClass, L"SearchHost.exe", TRUE },
    // Win+N
    { L"notification-center", "Notification Center", 'N', coreWindowClass, L"ShellExperienceHost.exe", TRUE }
};

static Options options;
static ReadyState readyState;

static DWORD TextLength(const char* text)
{
    DWORD length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

static void WriteText(DWORD stream, const char* text)
{
    DWORD written;
    WriteFile(GetStdHandle(stream), text, TextLength(text), &written, NULL);
}

static void OutputText(const char* text)
{
    WriteText(STD_OUTPUT_HANDLE, text);
}

static void ErrorText(const char* text)
{
    WriteText(STD_ERROR_HANDLE, text);
}

static void PrintUsage(void)
{
    OutputText(
        "whenup - Windows Hotkey Event-to-Notification UI Profiler\r\n"
        "Usage: whenup <run|start|quick-settings|search|notification-center> [options]\r\n"
        "  -n, --runs N       Number of runs (1-1024; default 1)\r\n"
        "  -t, --timeout N    Readiness timeout in seconds (1-3600; default 1)\r\n"
        "  -i, --interval N   Milliseconds after close before the next run (0-60000; default 100)\r\n"
        "  -c, --close        Dismiss the observed surface (required for multiple runs)\r\n"
        "  -h, --help         Show this help\r\n"
        "\r\n"
        "ReadyUs:    Shortcut injection to matching visible window observation.\r\n"
        "ComposedUs: Shortcut injection to the following DWM composition.\r\n");
}

static const WCHAR* NextArgument(const WCHAR* text, WCHAR* argument, DWORD capacity)
{
    while (*text == L' ' || *text == L'\t') {
        ++text;
    }
    BOOL quoted = FALSE;
    DWORD length = 0;
    while (*text != L'\0') {
        if (*text == L'"') {
            quoted = !quoted;
        } else if (!quoted && (*text == L' ' || *text == L'\t')) {
            break;
        } else if (argument != NULL) {
            if (length + 1 == capacity) {
                return NULL;
            }
            argument[length++] = *text;
        }
        ++text;
    }
    if (argument != NULL) {
        argument[length] = L'\0';
    }
    return quoted ? NULL : text;
}

static BOOL ParseNumber(const WCHAR* text, DWORD maximum, DWORD* result)
{
    if (*text == L'\0') {
        return FALSE;
    }
    DWORD value = 0;
    while (*text >= L'0' && *text <= L'9') {
        value = value * 10 + (DWORD)(*text++ - L'0');
        if (value > maximum) {
            return FALSE;
        }
    }
    *result = value;
    return *text == L'\0';
}

static BOOL IsHelp(const WCHAR* argument)
{
    return lstrcmpW(argument, L"-h") == 0 || lstrcmpW(argument, L"--help") == 0;
}

static BOOL ParseOptions(BOOL* helpRequested)
{
    WCHAR argument[MaximumArgumentLength + 1];
    *helpRequested = FALSE;
    options.runs = DefaultRuns;
    options.timeoutSeconds = DefaultTimeoutSeconds;
    options.intervalMilliseconds = DefaultIntervalMilliseconds;
    const WCHAR* cursor = NextArgument(GetCommandLineW(), NULL, 0);
    if (cursor != NULL) {
        cursor = NextArgument(cursor, argument, ARRAYSIZE(argument));
    }
    if (cursor == NULL) {
        return FALSE;
    }
    if (IsHelp(argument)) {
        *helpRequested = TRUE;
        return TRUE;
    }
    for (DWORD i = 0; i < ARRAYSIZE(presets); ++i) {
        if (lstrcmpW(argument, presets[i].name) == 0) {
            options.preset = &presets[i];
            break;
        }
    }
    if (options.preset == NULL) {
        return FALSE;
    }
    while ((cursor = NextArgument(cursor, argument, ARRAYSIZE(argument))) != NULL) {
        if (*argument == L'\0') {
            return *cursor == L'\0' && (options.runs <= 1 || options.closeAfterReadiness);
        }
        if (lstrcmpW(argument, L"-c") == 0 || lstrcmpW(argument, L"--close") == 0) {
            options.closeAfterReadiness = TRUE;
        } else if (IsHelp(argument)) {
            *helpRequested = TRUE;
            return TRUE;
        } else {
            const BOOL isRuns = lstrcmpW(argument, L"-n") == 0 || lstrcmpW(argument, L"--runs") == 0;
            const BOOL isInterval = lstrcmpW(argument, L"-i") == 0 || lstrcmpW(argument, L"--interval") == 0;
            if (!isRuns && !isInterval && lstrcmpW(argument, L"-t") != 0 && lstrcmpW(argument, L"--timeout") != 0) {
                return FALSE;
            }
            cursor = NextArgument(cursor, argument, ARRAYSIZE(argument));
            if (cursor == NULL) {
                return FALSE;
            }
            const DWORD maximum = isInterval ? MaximumIntervalMilliseconds
                : isRuns ? MaximumRuns : MaximumTimeoutSeconds;
            DWORD value;
            if (!ParseNumber(argument, maximum, &value) || (value == 0 && !isInterval)) {
                return FALSE;
            }
            if (isInterval) {
                options.intervalMilliseconds = value;
            } else if (isRuns) {
                options.runs = value;
            } else {
                options.timeoutSeconds = value;
            }
        }
    }
    return FALSE;
}

static BOOL ClassMatches(HWND window, const WCHAR* expected)
{
    WCHAR name[MaximumWindowClassLength + 1];
    return GetClassNameW(window, name, ARRAYSIZE(name)) != 0 && lstrcmpW(name, expected) == 0;
}

static BOOL ProcessMatches(DWORD pid, const WCHAR* expected)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == NULL) {
        return FALSE;
    }
    WCHAR path[MAX_PATH];
    DWORD length = ARRAYSIZE(path);
    const BOOL found = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!found) {
        return FALSE;
    }
    const WCHAR* name = path + length;
    while (name != path && name[-1] != L'\\') {
        --name;
    }
    return lstrcmpiW(name, expected) == 0;
}

static BOOL SurfaceVisible(HWND window)
{
    DWORD cloaked;
    return IsWindowVisible(window)
        && SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))
        && cloaked == 0;
}

static BOOL MatchesSurface(HWND window)
{
    const Preset* preset = options.preset;
    if (!ClassMatches(window, preset->windowClass)
        || GetAncestor(window, GA_ROOT) != window || !SurfaceVisible(window)) {
        return FALSE;
    }
    DWORD pid;
    if (GetWindowThreadProcessId(window, &pid) == 0) {
        return FALSE;
    }
    if (preset->executable != NULL) {
        return ProcessMatches(pid, preset->executable);
    }
    const HWND combo = FindWindowExW(window, NULL, L"ComboBox", NULL);
    return pid == readyState.shellProcessId && combo != NULL
        && FindWindowExW(combo, NULL, L"Edit", NULL) != NULL;
}

static BOOL IsStartSearch(HWND window)
{
    DWORD pid;
    return options.preset->key == WinKeyOnly && ClassMatches(window, coreWindowClass) && SurfaceVisible(window)
        && GetWindowThreadProcessId(window, &pid) != 0 && ProcessMatches(pid, L"SearchHost.exe");
}

static HWND FindOpenSurface(BOOL requireForeground)
{
    const HWND foreground = GetForegroundWindow();
    if (MatchesSurface(foreground)) {
        return foreground;
    }
    if (requireForeground) {
        return NULL;
    }
    HWND window = NULL;
    // EnumWindows omits some immersive shell windows.
    while ((window = FindWindowExW(NULL, window, options.preset->windowClass, NULL)) != NULL) {
        if (MatchesSurface(window)) {
            return window;
        }
    }
    return NULL;
}

static void CALLBACK OnWindowEvent(
    HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child, DWORD thread, DWORD time)
{
    UNREFERENCED_PARAMETER(hook);
    UNREFERENCED_PARAMETER(thread);
    if (!readyState.measuring || readyState.window != NULL || object != OBJID_WINDOW || child != CHILDID_SELF
        || (LONG)(time - readyState.triggerTick) < 0
        || (event != EVENT_SYSTEM_FOREGROUND && event != EVENT_OBJECT_SHOW && event != EVENT_OBJECT_UNCLOAKED)) {
        return;
    }
    LARGE_INTEGER observed;
    QueryPerformanceCounter(&observed);
    if ((!options.preset->requireForeground || GetForegroundWindow() == window) && MatchesSurface(window)) {
        readyState.timestamp = observed;
        readyState.window = window;
    }
}

static BOOL ModifiersHeld(void)
{
    return (GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN) | GetAsyncKeyState(VK_SHIFT)
        | GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & KeyDownMask;
}

static BOOL SendKeys(INPUT* keys, UINT count)
{
    UINT sent = SendInput(count, keys, sizeof(*keys));
    if (sent == count) {
        return TRUE;
    }
    // Release any keys whose down event was inserted without its matching up event.
    for (UINT i = sent; i < count; ++i) {
        if ((keys[i].ki.dwFlags & KEYEVENTF_KEYUP) != 0 && count - 1 - i < sent) {
            SendInput(1, &keys[i], sizeof(*keys));
        }
    }
    return FALSE;
}

static BOOL CanDismiss(void)
{
    HWND foreground = GetForegroundWindow();
    if (foreground == readyState.window) {
        return MatchesSurface(readyState.window);
    }
    // Start can put foreground focus in the separate SearchHost window.
    return IsStartSearch(foreground) && MatchesSurface(readyState.window);
}

static BOOL DismissalObserved(void)
{
    const HWND foreground = GetForegroundWindow();
    return foreground != NULL && foreground != readyState.window
        && !IsStartSearch(foreground)
        && (options.preset->executable == NULL ? !IsWindow(readyState.window) : !SurfaceVisible(readyState.window));
}

static WaitResult WaitFor(WaitPhase phase, ULONGLONG deadline)
{
    for (;;) {
        MSG message;
        const BOOL hasMessage = PeekMessageW(&message, NULL, 0, 0, PM_REMOVE);
        if (hasMessage && message.message == WM_QUIT) {
            return WaitError;
        }
        if ((phase == WaitReady && readyState.window != NULL)
            || (phase == WaitFocus && CanDismiss())
            || (phase == WaitClosed && DismissalObserved())) {
            return WaitSuccess;
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return phase == WaitInterval ? WaitSuccess : WaitTimeout;
        }
        if (hasMessage) {
            DispatchMessageW(&message);
            continue;
        }
        const ULONGLONG remaining = deadline - now;
        const DWORD interval = phase != WaitInterval && remaining > WindowCheckIntervalMilliseconds
            ? WindowCheckIntervalMilliseconds : (DWORD)remaining;
        const DWORD wait = MsgWaitForMultipleObjectsEx(
            0, NULL, interval, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wait == WAIT_FAILED) {
            return WaitError;
        }
        if (phase == WaitReady && wait == WAIT_TIMEOUT && GetTickCount64() < deadline) {
            LARGE_INTEGER observed;
            QueryPerformanceCounter(&observed);
            const HWND window = FindOpenSurface(options.preset->requireForeground);
            if (window != NULL) {
                readyState.timestamp = observed;
                readyState.window = window;
                return WaitSuccess;
            }
        }
    }
}

static const char* DismissSurface(INPUT* keys, UINT count)
{
    if (WaitFor(WaitFocus, GetTickCount64() + DismissTimeoutMilliseconds) != WaitSuccess
        || ModifiersHeld() || (GetAsyncKeyState(keys[0].ki.wVk) & KeyDownMask) || !CanDismiss()) {
        return "cannot safely dismiss the surface";
    }

    HANDLE thread = NULL;
    if (options.preset->executable == NULL) {
        // Run's dialog thread can still be cleaning up after its HWND is destroyed.
        const DWORD threadId = GetWindowThreadProcessId(readyState.window, NULL);
        thread = threadId != 0 ? OpenThread(SYNCHRONIZE, FALSE, threadId) : NULL;
        if (thread == NULL) {
            return "could not observe Run dialog thread";
        }
    }

    const char* error = NULL;
    const ULONGLONG deadline = GetTickCount64() + DismissTimeoutMilliseconds;
    if (!CanDismiss()) {
        error = "cannot safely dismiss the surface";
    } else if (!SendKeys(keys, count)) {
        error = "could not inject the dismissal shortcut";
    } else {
        const WaitResult closed = WaitFor(WaitClosed, deadline);
        if (closed != WaitSuccess) {
            error = closed == WaitTimeout ? "timed out waiting for dismissal" : "waiting for dismissal failed";
        } else if (thread != NULL) {
            const ULONGLONG now = GetTickCount64();
            const DWORD remaining = now < deadline ? (DWORD)(deadline - now) : 0;
            const DWORD wait = WaitForSingleObject(thread, remaining);
            if (wait != WAIT_OBJECT_0) {
                error = wait == WAIT_TIMEOUT ? "timed out waiting for Run dialog thread exit"
                    : "waiting for Run dialog thread exit failed";
            }
        }
    }
    if (thread != NULL) {
        CloseHandle(thread);
    }
    return error;
}

static WaitResult WaitForDwmFrame(
    ULONGLONG minimumTimestamp,
    ULONGLONG deadline,
    LARGE_INTEGER* timestamp)
{
    DWM_TIMING_INFO previous;
    previous.cbSize = sizeof(previous);
    if (FAILED(DwmGetCompositionTimingInfo(NULL, &previous))) {
        return WaitError;
    }

    for (;;) {
        MSG message;
        const BOOL hasMessage = PeekMessageW(&message, NULL, 0, 0, PM_REMOVE);
        if (hasMessage) {
            if (message.message == WM_QUIT) {
                return WaitError;
            }
            DispatchMessageW(&message);
        }

        DWM_TIMING_INFO current;
        current.cbSize = sizeof(current);
        if (FAILED(DwmGetCompositionTimingInfo(NULL, &current))) {
            return WaitError;
        }
        if (current.cFrame != previous.cFrame && current.qpcCompose >= minimumTimestamp) {
            timestamp->QuadPart = (LONGLONG)current.qpcCompose;
            return WaitSuccess;
        }

        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return WaitTimeout;
        }
        if (hasMessage) {
            continue;
        }
        const ULONGLONG remaining = deadline - now;
        const DWORD interval = remaining > WindowCheckIntervalMilliseconds
            ? WindowCheckIntervalMilliseconds : (DWORD)remaining;
        if (MsgWaitForMultipleObjectsEx(
            0, NULL, interval, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED) {
            return WaitError;
        }
    }
}

static RunResult Measure(ULONGLONG frequency)
{
    const WORD key = options.preset->key;
    const DWORD timeoutMilliseconds = options.timeoutSeconds * MillisecondsPerSecond;
    if (FindOpenSurface(FALSE) != NULL || IsStartSearch(GetForegroundWindow())) {
        return (RunResult){ .status = RunFailure, .error = "surface is already open" };
    }
    if (ModifiersHeld() || (key != WinKeyOnly && (GetAsyncKeyState(key) & KeyDownMask))) {
        return (RunResult){ .status = RunFailure, .error = "trigger keys are held" };
    }
    INPUT keys[] = {
        { .type = INPUT_KEYBOARD, .ki = { .wVk = VK_LWIN, .dwFlags = KEYEVENTF_EXTENDEDKEY } },
        { .type = INPUT_KEYBOARD, .ki = { .wVk = key } },
        { .type = INPUT_KEYBOARD, .ki = { .wVk = key, .dwFlags = KEYEVENTF_KEYUP } },
        { .type = INPUT_KEYBOARD, .ki = { .wVk = VK_LWIN, .dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP } },
    };
    UINT count = ARRAYSIZE(keys);
    if (key == WinKeyOnly) {
        keys[1].ki.wVk = VK_LWIN;
        keys[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
        count = 2;
    }
    readyState.window = NULL;
    const ULONGLONG startTick = GetTickCount64();
    readyState.triggerTick = (DWORD)startTick;
    LARGE_INTEGER start;
    readyState.measuring = TRUE;
    QueryPerformanceCounter(&start);
    const BOOL sent = SendKeys(keys, count);
    const WaitResult ready = sent ? WaitFor(WaitReady, startTick + timeoutMilliseconds) : WaitError;
    readyState.measuring = FALSE;
    if (!sent) {
        return (RunResult){ .status = RunFailure, .error = "could not inject the shortcut" };
    }
    if (ready != WaitSuccess) {
        return ready == WaitTimeout ? (RunResult){ .status = RunTimeout }
            : (RunResult){ .status = RunFailure, .error = "waiting for readiness failed" };
    }
    const ULONGLONG readyTicks =
        (ULONGLONG)(readyState.timestamp.QuadPart - start.QuadPart);
    const ULONGLONG readyUs = (readyTicks / frequency) * MicrosecondsPerSecond
        + (readyTicks % frequency) * MicrosecondsPerSecond / frequency;
    RunResult result = {
        .readyUs = readyUs,
        .status = RunSuccess,
        .hasReady = TRUE
    };

    LARGE_INTEGER composed;
    const WaitResult dwm = WaitForDwmFrame(
        (ULONGLONG)readyState.timestamp.QuadPart,
        startTick + timeoutMilliseconds,
        &composed);
    if (dwm == WaitSuccess) {
        const ULONGLONG composedTicks =
            (ULONGLONG)(composed.QuadPart - start.QuadPart);
        result.composedUs = (composedTicks / frequency) * MicrosecondsPerSecond
            + (composedTicks % frequency) * MicrosecondsPerSecond / frequency;
        result.hasComposed = TRUE;
        if (result.composedUs >= (ULONGLONG)timeoutMilliseconds * MicrosecondsPerMillisecond) {
            result.status = RunTimeout;
        }
    } else if (dwm == WaitTimeout) {
        result.status = RunTimeout;
    } else {
        result.status = RunFailure;
        result.error = "DWM timing unavailable";
    }

    if (options.closeAfterReadiness) {
        INPUT dismiss[] = {
            { .type = INPUT_KEYBOARD, .ki = { .wVk = VK_ESCAPE } },
            { .type = INPUT_KEYBOARD, .ki = { .wVk = VK_ESCAPE, .dwFlags = KEYEVENTF_KEYUP } },
        };
        if (key == WinKeyOnly) {
            dismiss[0] = keys[0];
            dismiss[1] = keys[1];
        }
        const char* cleanupError = DismissSurface(dismiss, ARRAYSIZE(dismiss));
        if (result.status == RunSuccess && cleanupError != NULL) {
            result.status = RunFailure;
            result.error = cleanupError;
        } else if (cleanupError != NULL && result.error == NULL) {
            result.error = cleanupError;
        }
    }
    return result;
}

static char* AppendTableCell(char* line, const char* text, DWORD width, BOOL right)
{
    DWORD length = TextLength(text);
    if (length > width) {
        length = width;
    }
    const DWORD start = right ? width - length : 0;
    *line++ = ' ';
    for (DWORD i = 0; i < width; ++i) {
        const DWORD index = i - start;
        *line++ = index < length ? text[index] : ' ';
    }
    *line++ = ' ';
    *line++ = '|';
    return line;
}

static void PrintRow(
    const char* run,
    const char* status,
    const char* ready,
    const char* composed,
    BOOL numericRun,
    BOOL numericReady,
    BOOL numericComposed)
{
    char row[MaximumTableLineLength];
    char* end = row;
    *end++ = '|';
    end = AppendTableCell(end, run, RunColumnWidth, numericRun);
    end = AppendTableCell(end, status, StatusColumnWidth, FALSE);
    end = AppendTableCell(end, ready, ReadyUsColumnWidth, numericReady);
    end = AppendTableCell(end, composed, ComposedUsColumnWidth, numericComposed);
    *end++ = '\r';
    *end++ = '\n';
    *end = '\0';
    OutputText(row);
}

static void FormatTableRule(char* text, DWORD width, BOOL right)
{
    const DWORD colon = right ? width - 1 : 0;
    for (DWORD i = 0; i < width; ++i) {
        text[i] = i == colon ? ':' : '-';
    }
    text[width] = '\0';
}

static void PrintTableHeader(void)
{
    char runRule[RunColumnWidth + 1];
    char statusRule[StatusColumnWidth + 1];
    char readyRule[ReadyUsColumnWidth + 1];
    char composedRule[ComposedUsColumnWidth + 1];
    FormatTableRule(runRule, RunColumnWidth, TRUE);
    FormatTableRule(statusRule, StatusColumnWidth, FALSE);
    FormatTableRule(readyRule, ReadyUsColumnWidth, TRUE);
    FormatTableRule(composedRule, ComposedUsColumnWidth, TRUE);
    PrintRow("Run", "Status", "ReadyUs", "ComposedUs", FALSE, FALSE, FALSE);
    PrintRow(runRule, statusRule, readyRule, composedRule, FALSE, FALSE, FALSE);
}

static const char* FormatNumber(char* end, ULONGLONG value)
{
    *--end = '\0';
    do {
        *--end = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    return end;
}

static void PrintTimedRow(
    const char* run,
    const char* status,
    BOOL hasReady,
    ULONGLONG ready,
    BOOL hasComposed,
    ULONGLONG composed,
    BOOL numericRun)
{
    char readyDigits[MaximumUnsignedDigits + 1];
    char composedDigits[MaximumUnsignedDigits + 1];
    PrintRow(
        run,
        status,
        hasReady ? FormatNumber(readyDigits + sizeof(readyDigits), ready) : "-",
        hasComposed ? FormatNumber(composedDigits + sizeof(composedDigits), composed) : "-",
        numericRun,
        TRUE,
        TRUE);
}

static const char* RunStatusText(RunStatus status)
{
    if (status == RunSuccess) {
        return "Success";
    }
    return status == RunTimeout ? "Timeout" : "Failure";
}

void __stdcall main(void)
{
    BOOL helpRequested;
    if (!ParseOptions(&helpRequested)) {
        PrintUsage();
        ExitProcess(2);
    }
    if (helpRequested) {
        PrintUsage();
        ExitProcess(0);
    }
    LARGE_INTEGER frequency;
    if (!QueryPerformanceFrequency(&frequency)) {
        ErrorText("whenup: performance counter unavailable\r\n");
        ExitProcess(1);
    }
    if (options.preset->executable == NULL
        && GetWindowThreadProcessId(GetShellWindow(), &readyState.shellProcessId) == 0) {
        ErrorText("whenup: desktop shell not found\r\n");
        ExitProcess(1);
    }
    const HWINEVENTHOOK foreground = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, OnWindowEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    const HWINEVENTHOOK visibility = SetWinEventHook(
        EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, NULL, OnWindowEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    const HWINEVENTHOOK cloak = SetWinEventHook(
        EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, NULL, OnWindowEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    DWORD successful = 0;
    if (foreground == NULL || visibility == NULL || cloak == NULL) {
        ErrorText("whenup: could not install window event hooks\r\n");
    } else {
        ULONGLONG readyMinimum = MAXULONGLONG;
        ULONGLONG readyMaximum = 0;
        ULONGLONG readySum = 0;
        ULONGLONG composedMinimum = MAXULONGLONG;
        ULONGLONG composedMaximum = 0;
        ULONGLONG composedSum = 0;
        const char* error = NULL;
        DWORD readyCount = 0;
        DWORD composedCount = 0;
        OutputText("# ");
        OutputText(options.preset->label);
        OutputText("\r\n\r\n");
        PrintTableHeader();
        for (DWORD run = 1; run <= options.runs; ++run) {
            const RunResult result = Measure((ULONGLONG)frequency.QuadPart);
            char digits[RunColumnWidth + 1];
            const char* runText = FormatNumber(digits + sizeof(digits), run);
            PrintTimedRow(
                runText,
                RunStatusText(result.status),
                result.hasReady,
                result.readyUs,
                result.hasComposed,
                result.composedUs,
                TRUE);
            if (result.hasReady) {
                ++readyCount;
                readySum += result.readyUs;
                if (result.readyUs < readyMinimum) {
                    readyMinimum = result.readyUs;
                }
                if (result.readyUs > readyMaximum) {
                    readyMaximum = result.readyUs;
                }
            }
            if (result.hasComposed) {
                ++composedCount;
                composedSum += result.composedUs;
                if (result.composedUs < composedMinimum) {
                    composedMinimum = result.composedUs;
                }
                if (result.composedUs > composedMaximum) {
                    composedMaximum = result.composedUs;
                }
            }
            if (result.status != RunSuccess) {
                error = result.error;
                break;
            }
            ++successful;
            if (run < options.runs && options.intervalMilliseconds != 0
                && WaitFor(WaitInterval, GetTickCount64() + options.intervalMilliseconds) != WaitSuccess) {
                error = "waiting for the next trial failed";
                break;
            }
        }
        if (options.runs > 1 && (readyCount > 0 || composedCount > 0)) {
            PrintTimedRow(
                "Min",
                "-",
                readyCount > 0,
                readyMinimum,
                composedCount > 0,
                composedMinimum,
                FALSE);
            PrintTimedRow(
                "Mean",
                "-",
                readyCount > 0,
                readyCount > 0 ? readySum / readyCount : 0,
                composedCount > 0,
                composedCount > 0 ? composedSum / composedCount : 0,
                FALSE);
            PrintTimedRow(
                "Max",
                "-",
                readyCount > 0,
                readyMaximum,
                composedCount > 0,
                composedMaximum,
                FALSE);
        }
        OutputText("\r\n");
        if (error != NULL) {
            ErrorText("whenup: ");
            ErrorText(error);
            ErrorText("\r\n");
        }
    }
    if (cloak != NULL) {
        UnhookWinEvent(cloak);
    }
    if (visibility != NULL) {
        UnhookWinEvent(visibility);
    }
    if (foreground != NULL) {
        UnhookWinEvent(foreground);
    }
    ExitProcess(successful == options.runs ? 0 : 1);
}
