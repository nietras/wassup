#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

enum {
    DefaultRuns = 1,
    DefaultTimeoutSeconds = 30,
    MaximumRuns = 1024,
    MaximumTimeoutSeconds = 3600,
    MaximumCommandLength = 32767,
    MaximumProcesses = 4096,
    ProcessTerminationTimeoutMilliseconds = 5000,
    MaximumTableLineLength = 1200,
    MicrosecondsPerSecond = 1000000,
    MillisecondsPerSecond = 1000
};

typedef struct Options {
    DWORD runs;
    DWORD timeoutSeconds;
    BOOL killAfterSnapshot;
    WCHAR* targetCommand;
} Options;

typedef struct Snapshot {
    DWORD handles;
    DWORD threads;
    DWORD modules;
    SIZE_T workingSet;
    SIZE_T privateBytes;
    ULONGLONG readBytes;
    ULONGLONG writeBytes;
    ULONGLONG readOperations;
    ULONGLONG writeOperations;
} Snapshot;

typedef enum RunStatus {
    RunSuccess,
    RunFailure,
    RunTimeout
} RunStatus;

typedef enum AssociationKind {
    AssociationNone,
    AssociationDirect,
    AssociationDescendant,
    AssociationHandoff
} AssociationKind;

typedef struct RunResult {
    ULONGLONG elapsedUs;
    RunStatus status;
    DWORD error;
    DWORD readinessProcessId;
    AssociationKind association;
    BOOL hasElapsed;
    BOOL hasSnapshot;
    Snapshot snapshot;
} RunResult;

typedef enum RunMetric {
    MetricReadyUs,
    MetricHandles,
    MetricThreads,
    MetricModules,
    MetricPrivateBytes,
    MetricWorkingSetBytes,
    MetricIoReadBytes,
    MetricIoWriteBytes,
    MetricIoReadOps,
    MetricIoWriteOps,
    MetricCount
} RunMetric;

typedef enum SummaryKind {
    SummaryMinimum,
    SummaryMean,
    SummaryMaximum
} SummaryKind;

typedef enum TableColumn {
    ColumnRun,
    ColumnStatus,
    ColumnReadyUs,
    ColumnHandles,
    ColumnThreads,
    ColumnModules,
    ColumnPrivateBytes,
    ColumnWorkingSetBytes,
    ColumnReadBytes,
    ColumnWriteBytes,
    ColumnReadOps,
    ColumnWriteOps,
    ColumnPid,
    ColumnAssociation,
    ColumnWin32Error,
    ColumnCount
} TableColumn;

static const char* tableColumnNames[] = {
    "Run",
    "Status",
    "ReadyUs",
    "Handles",
    "Threads",
    "Modules",
    "PrivateBytes",
    "WorkingSetBytes",
    "ReadBytes",
    "WriteBytes",
    "ReadOps",
    "WriteOps",
    "Pid",
    "Association",
    "Win32Error"
};

static const DWORD tableColumnWidths[] = {
    4,
    7,
    7,
    7,
    7,
    7,
    12,
    15,
    9,
    10,
    7,
    8,
    6,
    11,
    10
};

static const TableColumn metricTableColumns[] = {
    ColumnReadyUs,
    ColumnHandles,
    ColumnThreads,
    ColumnModules,
    ColumnPrivateBytes,
    ColumnWorkingSetBytes,
    ColumnReadBytes,
    ColumnWriteBytes,
    ColumnReadOps,
    ColumnWriteOps
};

typedef struct MetricSummary {
    ULONGLONG minimum;
    ULONGLONG total;
    ULONGLONG maximum;
} MetricSummary;

typedef struct ReadyState {
    DWORD launchedProcessId;
    DWORD processId;
    DWORD preExistingCount;
    DWORD* preExistingProcessIds;
    WCHAR* executablePath;
    ULONGLONG launchTick;
    FILETIME launchTime;
    HANDLE job;
    HANDLE process;
    HANDLE handoffKillProcess;
    DWORD handoffKillError;
    BOOL found;
    BOOL handoffAllowed;
    BOOL handoffKillEligible;
    AssociationKind association;
    LARGE_INTEGER timestamp;
} ReadyState;

static Options options;
static ReadyState readyState;
static LARGE_INTEGER performanceFrequency;
static MetricSummary metricSummaries[MetricCount];

static BOOL IsCommandSpace(WCHAR value)
{
    return value == L' ' || value == L'\t';
}

static const WCHAR* SkipCommandSpaces(const WCHAR* text)
{
    while (IsCommandSpace(*text)) {
        ++text;
    }
    return text;
}

static const WCHAR* EndCommandToken(const WCHAR* text)
{
    BOOL quoted = FALSE;
    while (*text != L'\0') {
        if (*text == L'"') {
            quoted = !quoted;
        } else if (!quoted && IsCommandSpace(*text)) {
            break;
        }
        ++text;
    }
    return text;
}

static BOOL TokenEquals(const WCHAR* start, const WCHAR* end, const WCHAR* expected)
{
    while (start != end && *expected != L'\0') {
        if (*start != *expected) {
            return FALSE;
        }
        ++start;
        ++expected;
    }
    return start == end && *expected == L'\0';
}

static BOOL ParseUnsignedToken(const WCHAR* start, const WCHAR* end, DWORD maximum, DWORD* value)
{
    ULONGLONG parsed = 0;
    if (start == end) {
        return FALSE;
    }
    while (start != end) {
        if (*start < L'0' || *start > L'9') {
            return FALSE;
        }
        parsed = (parsed * 10) + (ULONGLONG)(*start - L'0');
        if (parsed > maximum) {
            return FALSE;
        }
        ++start;
    }
    if (parsed == 0) {
        return FALSE;
    }
    *value = (DWORD)parsed;
    return TRUE;
}

static BOOL CopyTargetCommand(const WCHAR* text)
{
    DWORD length = 0;
    while (text[length] != L'\0') {
        if (length == MaximumCommandLength) {
            return FALSE;
        }
        options.targetCommand[length] = text[length];
        ++length;
    }
    options.targetCommand[length] = L'\0';
    return length != 0;
}

static void WriteText(HANDLE handle, const char* text)
{
    DWORD length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    if (handle != NULL && handle != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(handle, text, length, &written, NULL);
    }
}

static void OutputText(const char* text)
{
    WriteText(GetStdHandle(STD_OUTPUT_HANDLE), text);
}

static void ErrorText(const char* text)
{
    WriteText(GetStdHandle(STD_ERROR_HANDLE), text);
}

static void OutputWideText(const WCHAR* text, DWORD length)
{
    char encoded[512];
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (output == NULL || output == INVALID_HANDLE_VALUE) {
        return;
    }
    while (length != 0) {
        DWORD wideLength = length > 120 ? 120 : length;
        if (wideLength < length
            && text[wideLength - 1] >= 0xD800
            && text[wideLength - 1] <= 0xDBFF) {
            --wideLength;
        }
        DWORD byteLength = WideCharToMultiByte(
            CP_UTF8,
            0,
            text,
            wideLength,
            encoded,
            sizeof(encoded),
            NULL,
            NULL);
        if (byteLength != 0) {
            DWORD written;
            WriteFile(output, encoded, byteLength, &written, NULL);
        }
        text += wideLength;
        length -= wideLength;
    }
}

static void AppendText(char* buffer, DWORD capacity, DWORD* length, const char* text)
{
    while (*text != '\0' && *length + 1 < capacity) {
        buffer[(*length)++] = *text++;
    }
    buffer[*length] = '\0';
}

static void AppendUnsigned(char* buffer, DWORD capacity, DWORD* length, ULONGLONG value)
{
    char reversed[32];
    DWORD count = 0;
    do {
        reversed[count++] = (char)('0' + (value % 10));
        value /= 10;
    } while (value != 0);
    while (count != 0 && *length + 1 < capacity) {
        buffer[(*length)++] = reversed[--count];
    }
    buffer[*length] = '\0';
}

static void PrintUsage(void)
{
    OutputText(
        "wassup - Windows Application Startup System Usage Profiler\r\n"
        "Usage: wassup [options] -- executable.exe [target arguments...]\r\n"
        "\r\n"
        "Options:\r\n"
        "  -n, --runs N       Number of runs (1-1024; default 1)\r\n"
        "  -t, --timeout N    Per-run timeout in seconds (1-3600; default 30)\r\n"
        "  -k, --kill         Terminate newly launched processes after readiness\r\n"
        "      --help         Show this help\r\n");
}

static BOOL ParseOptions(BOOL* helpRequested)
{
    const WCHAR* commandLine = GetCommandLineW();
    const WCHAR* token = EndCommandToken(commandLine);
    BOOL haveSeparator = FALSE;

    *helpRequested = FALSE;
    options.runs = DefaultRuns;
    options.timeoutSeconds = DefaultTimeoutSeconds;
    options.killAfterSnapshot = FALSE;

    commandLine = SkipCommandSpaces(token);
    while (*commandLine != L'\0') {
        const WCHAR* start = commandLine;
        const WCHAR* end = EndCommandToken(start);

        if (TokenEquals(start, end, L"--help")) {
            *helpRequested = TRUE;
            return TRUE;
        }
        if (TokenEquals(start, end, L"--")) {
            const WCHAR* target = SkipCommandSpaces(end);
            haveSeparator = TRUE;
            if (!CopyTargetCommand(target)) {
                ErrorText("wassup: the target command after -- is missing or too long\r\n");
                return FALSE;
            }
            break;
        }
        if (TokenEquals(start, end, L"-k") || TokenEquals(start, end, L"--kill")) {
            options.killAfterSnapshot = TRUE;
        } else if (TokenEquals(start, end, L"-n") || TokenEquals(start, end, L"--runs")
            || TokenEquals(start, end, L"-t") || TokenEquals(start, end, L"--timeout")) {
            BOOL isRuns = TokenEquals(start, end, L"-n") || TokenEquals(start, end, L"--runs");
            const WCHAR* valueStart = SkipCommandSpaces(end);
            const WCHAR* valueEnd = EndCommandToken(valueStart);
            DWORD value;
            if (valueStart == valueEnd
                || !ParseUnsignedToken(
                    valueStart,
                    valueEnd,
                    isRuns ? MaximumRuns : MaximumTimeoutSeconds,
                    &value)) {
                ErrorText("wassup: invalid or out-of-range option value\r\n");
                return FALSE;
            }
            if (isRuns) {
                options.runs = value;
            } else {
                options.timeoutSeconds = value;
            }
            end = valueEnd;
        } else {
            ErrorText("wassup: unknown option before --\r\n");
            return FALSE;
        }
        commandLine = SkipCommandSpaces(end);
    }

    if (!haveSeparator) {
        ErrorText("wassup: mandatory -- separator is missing\r\n");
        return FALSE;
    }
    return TRUE;
}

static ULONGLONG CounterDeltaToMicroseconds(LONGLONG start, LONGLONG end)
{
    const ULONGLONG ticks = (ULONGLONG)(end - start);
    const ULONGLONG frequency = (ULONGLONG)performanceFrequency.QuadPart;
    const ULONGLONG wholeSeconds = ticks / frequency;
    const ULONGLONG remainder = ticks % frequency;
    return (wholeSeconds * MicrosecondsPerSecond)
        + ((remainder * MicrosecondsPerSecond) / frequency);
}

static BOOL CopyPath(WCHAR* destination, DWORD capacity, const WCHAR* source)
{
    DWORD index = 0;
    while (source[index] != L'\0') {
        if (index + 1 >= capacity) {
            return FALSE;
        }
        destination[index] = source[index];
        ++index;
    }
    destination[index] = L'\0';
    return TRUE;
}

static BOOL PathsEqual(const WCHAR* first, const WCHAR* second)
{
    return lstrcmpiW(first, second) == 0;
}

static BOOL CanonicalizeExecutablePath(
    const WCHAR* source,
    WCHAR* destination,
    DWORD capacity)
{
    HANDLE file = CreateFileW(
        source,
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD length =
            GetFinalPathNameByHandleW(file, destination, capacity, VOLUME_NAME_DOS);
        CloseHandle(file);
        if (length != 0 && length < capacity) {
            CharUpperBuffW(destination, length);
            return TRUE;
        }
    }

    DWORD length = GetFullPathNameW(source, capacity, destination, NULL);
    if (length == 0 || length >= capacity) {
        return FALSE;
    }
    CharUpperBuffW(destination, length);
    return TRUE;
}

static BOOL ResolveTargetExecutablePath(WCHAR* destination, DWORD capacity)
{
    const WCHAR* commandLine = SkipCommandSpaces(options.targetCommand);
    WCHAR executable[MaximumCommandLength + 1];
    WCHAR resolved[MaximumCommandLength + 1];
    DWORD copied = 0;

    if (*commandLine == L'"') {
        ++commandLine;
        while (*commandLine != L'\0' && *commandLine != L'"') {
            if (copied == MaximumCommandLength) {
                return FALSE;
            }
            executable[copied++] = *commandLine++;
        }
        if (*commandLine != L'"') {
            return FALSE;
        }
    } else {
        while (*commandLine != L'\0' && !IsCommandSpace(*commandLine)) {
            if (copied == MaximumCommandLength) {
                return FALSE;
            }
            executable[copied++] = *commandLine++;
        }
    }
    if (copied == 0) {
        return FALSE;
    }
    executable[copied] = L'\0';

    DWORD required = SearchPathW(
        NULL,
        executable,
        L".exe",
        MaximumCommandLength + 1,
        resolved,
        NULL);
    if (required == 0 || required > MaximumCommandLength) {
        if (!CopyPath(resolved, MaximumCommandLength + 1, executable)) {
            return FALSE;
        }
    }
    return CanonicalizeExecutablePath(resolved, destination, capacity);
}

static BOOL GetOpenProcessExecutablePath(HANDLE process, WCHAR* path, DWORD capacity)
{
    WCHAR queried[MaximumCommandLength + 1];
    DWORD length = MaximumCommandLength + 1;
    return QueryFullProcessImageNameW(process, 0, queried, &length)
        && CanonicalizeExecutablePath(queried, path, capacity);
}

static BOOL ProcessMatchesTargetExecutable(HANDLE process)
{
    WCHAR imagePath[MaximumCommandLength + 1];
    return GetOpenProcessExecutablePath(
        process,
        imagePath,
        MaximumCommandLength + 1)
        && PathsEqual(imagePath, readyState.executablePath);
}

static BOOL SnapshotPreExistingProcesses(DWORD* error)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    readyState.preExistingCount = 0;
    if (snapshot == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return FALSE;
    }

    PROCESSENTRY32 entry;
    entry.dwSize = sizeof(entry);
    if (Process32First(snapshot, &entry)) {
        do {
            if (readyState.preExistingCount == MaximumProcesses) {
                CloseHandle(snapshot);
                *error = ERROR_INSUFFICIENT_BUFFER;
                return FALSE;
            }
            readyState.preExistingProcessIds[readyState.preExistingCount++] =
                entry.th32ProcessID;
        } while (Process32Next(snapshot, &entry));
    }
    DWORD snapshotError = GetLastError();
    CloseHandle(snapshot);
    if (snapshotError != ERROR_NO_MORE_FILES) {
        *error = snapshotError;
        return FALSE;
    }
    return TRUE;
}

static BOOL IsPreExistingProcess(DWORD processId)
{
    for (DWORD index = 0; index < readyState.preExistingCount; ++index) {
        if (readyState.preExistingProcessIds[index] == processId) {
            return TRUE;
        }
    }
    return FALSE;
}

static ULONGLONG FileTimeValue(FILETIME time)
{
    return ((ULONGLONG)time.dwHighDateTime << 32) | time.dwLowDateTime;
}

static ULONGLONG ProcessCreationTime(HANDLE process)
{
    FILETIME created;
    FILETIME exited;
    FILETIME kernel;
    FILETIME user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) {
        return 0;
    }
    return FileTimeValue(created);
}

static BOOL ProcessStartedAfterLaunch(HANDLE process)
{
    return ProcessCreationTime(process) > FileTimeValue(readyState.launchTime);
}

static BOOL TerminateAndReap(HANDLE process, DWORD* error)
{
    if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0 && !TerminateProcess(process, 1)) {
        DWORD terminateError = GetLastError();
        if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) {
            *error = terminateError;
            return FALSE;
        }
    }
    DWORD waitResult = WaitForSingleObject(
        process,
        ProcessTerminationTimeoutMilliseconds);
    if (waitResult != WAIT_OBJECT_0) {
        *error = waitResult == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
        return FALSE;
    }
    return TRUE;
}

static BOOL TerminateJobAndWait(HANDLE job, DWORD* error)
{
    if (!TerminateJobObject(job, 1)) {
        *error = GetLastError();
        return FALSE;
    }
    const ULONGLONG deadline =
        GetTickCount64() + ProcessTerminationTimeoutMilliseconds;
    for (;;) {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting;
        if (!QueryInformationJobObject(
            job, JobObjectBasicAccountingInformation, &accounting, sizeof(accounting), NULL)) {
            *error = GetLastError();
            return FALSE;
        }
        if (accounting.ActiveProcesses == 0) {
            return TRUE;
        }
        if (GetTickCount64() >= deadline) {
            *error = ERROR_TIMEOUT;
            return FALSE;
        }
        Sleep(10);
    }
}

static BOOL IsCandidateWindow(HWND window)
{
    if (readyState.found || window == NULL || !IsWindowVisible(window)) {
        return FALSE;
    }
    LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if ((style & WS_CHILD) != 0 || GetWindow(window, GW_OWNER) != NULL
        || GetAncestor(window, GA_ROOT) != window) {
        return FALSE;
    }
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    return processId != 0;
}

static AssociationKind ClassifyWindowProcess(HANDLE process, DWORD processId, DWORD event)
{
    if (processId == readyState.launchedProcessId) {
        return AssociationDirect;
    }
    BOOL inJob = FALSE;
    if (IsProcessInJob(process, readyState.job, &inJob) && inJob) {
        return AssociationDescendant;
    }
    if (event != 0 && readyState.handoffAllowed
        && (event == EVENT_SYSTEM_FOREGROUND || !IsPreExistingProcess(processId))
        && ProcessMatchesTargetExecutable(process)) {
        return AssociationHandoff;
    }
    return AssociationNone;
}

static void RecordReadyWindow(HWND window, DWORD event, ULONGLONG timestamp)
{
    if (!IsCandidateWindow(window)) {
        return;
    }
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId == 0) {
        return;
    }
    HANDLE process = OpenProcess(
        PROCESS_QUERY_INFORMATION | PROCESS_VM_READ,
        FALSE,
        processId);
    if (process != NULL) {
        AssociationKind association = ClassifyWindowProcess(process, processId, event);
        DWORD currentProcessId = 0;
        GetWindowThreadProcessId(window, &currentProcessId);
        if (association == AssociationNone || currentProcessId != processId) {
            CloseHandle(process);
            return;
        }
        readyState.timestamp.QuadPart = (LONGLONG)timestamp;
        readyState.processId = processId;
        readyState.process = process;
        readyState.association = association;
        readyState.handoffKillEligible =
            association == AssociationHandoff
            && !IsPreExistingProcess(processId)
            && ProcessStartedAfterLaunch(process);
        if (readyState.handoffKillEligible) {
            readyState.handoffKillProcess = OpenProcess(
                PROCESS_TERMINATE | SYNCHRONIZE,
                FALSE,
                processId);
            if (readyState.handoffKillProcess == NULL) {
                readyState.handoffKillError = GetLastError();
            }
        }
        readyState.found = TRUE;
    }
}

static ULONGLONG EventTimeToTicks64(DWORD eventTime)
{
    const ULONGLONG now = GetTickCount64();
    const DWORD elapsed = (DWORD)now - eventTime;
    return now - (ULONGLONG)elapsed;
}

static void CALLBACK WinEventCallback(
    HWINEVENTHOOK hook,
    DWORD event,
    HWND window,
    LONG idObject,
    LONG idChild,
    DWORD eventThread,
    DWORD eventTime)
{
    UNREFERENCED_PARAMETER(hook);
    UNREFERENCED_PARAMETER(eventThread);
    if (idObject == OBJID_WINDOW
        && idChild == CHILDID_SELF
        && (event == EVENT_OBJECT_SHOW || event == EVENT_SYSTEM_FOREGROUND)
        && EventTimeToTicks64(eventTime) >= readyState.launchTick) {
        LARGE_INTEGER timestamp;
        QueryPerformanceCounter(&timestamp);
        RecordReadyWindow(window, event, (ULONGLONG)timestamp.QuadPart);
    }
}

static BOOL CALLBACK EnumWindowCallback(HWND window, LPARAM parameter)
{
    UNREFERENCED_PARAMETER(parameter);
    LARGE_INTEGER timestamp;
    QueryPerformanceCounter(&timestamp);
    RecordReadyWindow(window, 0, (ULONGLONG)timestamp.QuadPart);
    return !readyState.found;
}

static void PumpMessages(void)
{
    MSG message;
    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

static BOOL RemainingWaitMilliseconds(
    LONGLONG start,
    ULONGLONG timeoutTicks,
    DWORD* milliseconds)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const ULONGLONG elapsed = (ULONGLONG)(now.QuadPart - start);
    if (elapsed >= timeoutTicks) {
        *milliseconds = 0;
        return FALSE;
    }
    const ULONGLONG remaining = timeoutTicks - elapsed;
    const ULONGLONG frequency = (ULONGLONG)performanceFrequency.QuadPart;
    const ULONGLONG wholeSeconds = remaining / frequency;
    const ULONGLONG remainder = remaining % frequency;
    ULONGLONG rounded = (wholeSeconds * MillisecondsPerSecond)
        + ((remainder * MillisecondsPerSecond) / frequency);
    if ((remainder * MillisecondsPerSecond) % frequency != 0) {
        ++rounded;
    }
    *milliseconds = rounded > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : (DWORD)rounded;
    return TRUE;
}

static BOOL CaptureSnapshot(
    HANDLE process,
    DWORD processId,
    Snapshot* snapshot,
    DWORD* error)
{
    if (!GetProcessHandleCount(process, &snapshot->handles)) {
        *error = GetLastError();
        return FALSE;
    }

    snapshot->threads = 0;
    HANDLE threadSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (threadSnapshot == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return FALSE;
    }
    THREADENTRY32 threadEntry;
    threadEntry.dwSize = sizeof(threadEntry);
    if (Thread32First(threadSnapshot, &threadEntry)) {
        do {
            if (threadEntry.th32OwnerProcessID == processId) {
                ++snapshot->threads;
            }
        } while (Thread32Next(threadSnapshot, &threadEntry));
    }
    if (snapshot->threads == 0) {
        DWORD snapshotError = GetLastError();
        CloseHandle(threadSnapshot);
        *error = snapshotError == ERROR_SUCCESS ? ERROR_NO_DATA : snapshotError;
        return FALSE;
    }
    CloseHandle(threadSnapshot);

    DWORD moduleBytes = 0;
    if (!K32EnumProcessModulesEx(process, NULL, 0, &moduleBytes, LIST_MODULES_ALL)
        && moduleBytes == 0) {
        *error = GetLastError();
        return FALSE;
    }
    snapshot->modules = moduleBytes / (DWORD)sizeof(HMODULE);

    PROCESS_MEMORY_COUNTERS_EX memory;
    memory.cb = sizeof(memory);
    if (!K32GetProcessMemoryInfo(process, (PROCESS_MEMORY_COUNTERS*)&memory, sizeof(memory))) {
        *error = GetLastError();
        return FALSE;
    }
    snapshot->workingSet = memory.WorkingSetSize;
    snapshot->privateBytes = memory.PrivateUsage;

    IO_COUNTERS io;
    if (!GetProcessIoCounters(process, &io)) {
        *error = GetLastError();
        return FALSE;
    }
    snapshot->readBytes = io.ReadTransferCount;
    snapshot->writeBytes = io.WriteTransferCount;
    snapshot->readOperations = io.ReadOperationCount;
    snapshot->writeOperations = io.WriteOperationCount;
    *error = ERROR_SUCCESS;
    return TRUE;
}

static BOOL WaitForReadiness(LARGE_INTEGER launchTime, ULONGLONG timeoutTicks)
{
    PumpMessages();
    EnumWindows(EnumWindowCallback, 0);
    PumpMessages();
    while (!readyState.found) {
        EnumWindows(EnumWindowCallback, 0);
        if (readyState.found) {
            break;
        }
        DWORD waitMilliseconds;
        if (!RemainingWaitMilliseconds(launchTime.QuadPart, timeoutTicks, &waitMilliseconds)) {
            break;
        }
        if (waitMilliseconds > 25) {
            waitMilliseconds = 25;
        }
        DWORD waitResult = MsgWaitForMultipleObjects(
            0,
            NULL,
            FALSE,
            waitMilliseconds,
            QS_ALLINPUT);
        if (waitResult == WAIT_OBJECT_0 || waitResult == WAIT_TIMEOUT) {
            PumpMessages();
        } else if (waitResult == WAIT_FAILED) {
            break;
        }
    }
    return readyState.found;
}

static BOOL WaitForTargetExit(HANDLE process, LARGE_INTEGER launchTime, ULONGLONG timeoutTicks)
{
    DWORD waitMilliseconds;
    if (!RemainingWaitMilliseconds(launchTime.QuadPart, timeoutTicks, &waitMilliseconds)) {
        return FALSE;
    }
    return WaitForSingleObject(process, waitMilliseconds) == WAIT_OBJECT_0;
}

static void RunTarget(RunResult* result)
{
    result->status = RunFailure;
    result->error = ERROR_SUCCESS;
    result->readinessProcessId = 0;
    result->association = AssociationNone;
    result->hasElapsed = FALSE;
    result->hasSnapshot = FALSE;

    WCHAR commandLine[MaximumCommandLength + 1];
    for (DWORD copyIndex = 0; copyIndex <= MaximumCommandLength; ++copyIndex) {
        commandLine[copyIndex] = options.targetCommand[copyIndex];
        if (commandLine[copyIndex] == L'\0') {
            break;
        }
    }

    STARTUPINFOW startupInfo;
    startupInfo.cb = sizeof(startupInfo);
    startupInfo.lpReserved = NULL;
    startupInfo.lpDesktop = NULL;
    startupInfo.lpTitle = NULL;
    startupInfo.dwFlags = 0;
    startupInfo.cbReserved2 = 0;
    startupInfo.lpReserved2 = NULL;
    PROCESS_INFORMATION processInfo;
    processInfo.hProcess = NULL;
    processInfo.hThread = NULL;
    HWINEVENTHOOK foregroundHook = NULL;
    HWINEVENTHOOK showHook = NULL;
    BOOL assignedToJob = FALSE;

    readyState.launchedProcessId = 0;
    readyState.processId = 0;
    readyState.preExistingCount = 0;
    readyState.launchTick = 0;
    readyState.launchTime.dwLowDateTime = 0;
    readyState.launchTime.dwHighDateTime = 0;
    readyState.job = NULL;
    readyState.process = NULL;
    readyState.handoffKillProcess = NULL;
    readyState.handoffKillError = ERROR_SUCCESS;
    readyState.found = FALSE;
    readyState.handoffAllowed = FALSE;
    readyState.handoffKillEligible = FALSE;
    readyState.association = AssociationNone;
    readyState.executablePath[0] = L'\0';
    const ULONGLONG timeoutTicks =
        (ULONGLONG)performanceFrequency.QuadPart * options.timeoutSeconds;

    if (ResolveTargetExecutablePath(
        readyState.executablePath,
        MaximumCommandLength + 1)) {
        readyState.handoffAllowed = TRUE;
    }
    if (!SnapshotPreExistingProcesses(&result->error)) {
        goto cleanup;
    }

    readyState.job = CreateJobObjectW(NULL, NULL);
    if (readyState.job == NULL) {
        result->error = GetLastError();
        goto cleanup;
    }

    foregroundHook = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        NULL,
        WinEventCallback,
        0,
        0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (foregroundHook == NULL) {
        result->error = GetLastError();
        goto cleanup;
    }

    showHook = SetWinEventHook(
        EVENT_OBJECT_SHOW,
        EVENT_OBJECT_SHOW,
        NULL,
        WinEventCallback,
        0,
        0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (showHook == NULL) {
        result->error = GetLastError();
        goto cleanup;
    }

    GetSystemTimeAsFileTime(&readyState.launchTime);
    readyState.launchTick = GetTickCount64();
    LARGE_INTEGER launchTime;
    QueryPerformanceCounter(&launchTime);
    BOOL created = CreateProcessW(
        NULL,
        commandLine,
        NULL,
        NULL,
        FALSE,
        CREATE_SUSPENDED,
        NULL,
        NULL,
        &startupInfo,
        &processInfo);
    if (!created) {
        result->error = GetLastError();
        goto cleanup;
    }

    readyState.launchedProcessId = processInfo.dwProcessId;
    if (!AssignProcessToJobObject(readyState.job, processInfo.hProcess)) {
        result->error = GetLastError();
        goto cleanup;
    }
    assignedToJob = TRUE;
    if (ResumeThread(processInfo.hThread) == (DWORD)-1) {
        result->error = GetLastError();
        goto cleanup;
    }
    CloseHandle(processInfo.hThread);
    processInfo.hThread = NULL;
    if (GetOpenProcessExecutablePath(
        processInfo.hProcess,
        readyState.executablePath,
        MaximumCommandLength + 1)) {
        readyState.handoffAllowed = TRUE;
    }

    if (!WaitForReadiness(launchTime, timeoutTicks)) {
        DWORD waitMilliseconds;
        if (!RemainingWaitMilliseconds(
            launchTime.QuadPart,
            timeoutTicks,
            &waitMilliseconds)) {
            result->status = RunTimeout;
        } else {
            result->error = GetLastError();
        }
        goto cleanup;
    }

    result->hasElapsed = TRUE;
    result->elapsedUs = CounterDeltaToMicroseconds(launchTime.QuadPart, readyState.timestamp.QuadPart);
    result->readinessProcessId = readyState.processId;
    result->association = readyState.association;
    if (!CaptureSnapshot(
        readyState.process,
        readyState.processId,
        &result->snapshot,
        &result->error)) {
        goto cleanup;
    }
    result->hasSnapshot = TRUE;

    if (!options.killAfterSnapshot
        && !WaitForTargetExit(processInfo.hProcess, launchTime, timeoutTicks)) {
        result->status = RunTimeout;
        goto cleanup;
    }
    result->status = RunSuccess;
    result->error = ERROR_SUCCESS;

cleanup:
    if (foregroundHook != NULL) {
        UnhookWinEvent(foregroundHook);
    }
    if (showHook != NULL) {
        UnhookWinEvent(showHook);
    }
    DWORD cleanupError = ERROR_SUCCESS;
    const char* cleanupDetail = NULL;
    if (processInfo.hProcess != NULL && (result->status != RunSuccess || options.killAfterSnapshot)) {
        if (assignedToJob && !TerminateJobAndWait(readyState.job, &cleanupError)) {
            cleanupDetail = "failed to terminate job";
        } else if (!assignedToJob && !TerminateAndReap(processInfo.hProcess, &cleanupError)) {
            cleanupDetail = "failed to terminate suspended target";
        }
    }
    if (options.killAfterSnapshot && readyState.handoffKillEligible) {
        DWORD handoffError = readyState.handoffKillError;
        if (readyState.handoffKillProcess == NULL
            || !TerminateAndReap(readyState.handoffKillProcess, &handoffError)) {
            if (cleanupDetail == NULL) {
                cleanupDetail = "failed to terminate new handoff process";
                cleanupError = handoffError;
            } else {
                ErrorText("wassup: failed to terminate new handoff process\r\n");
            }
        }
    }
    if (cleanupDetail != NULL) {
        if (result->status != RunSuccess) {
            ErrorText("wassup: ");
            ErrorText(cleanupDetail);
            ErrorText("\r\n");
        } else {
            result->status = RunFailure;
            result->error = cleanupError;
        }
    }
    if (readyState.process != NULL) {
        CloseHandle(readyState.process);
    }
    if (readyState.handoffKillProcess != NULL) {
        CloseHandle(readyState.handoffKillProcess);
    }
    if (processInfo.hProcess != NULL) {
        CloseHandle(processInfo.hProcess);
    }
    if (processInfo.hThread != NULL) {
        CloseHandle(processInfo.hThread);
    }
    if (readyState.job != NULL) {
        CloseHandle(readyState.job);
    }
}
static void ResetMetricSummaries(void)
{
    for (DWORD index = 0; index < MetricCount; ++index) {
        metricSummaries[index].minimum = ~0ULL;
        metricSummaries[index].total = 0;
        metricSummaries[index].maximum = 0;
    }
}

static void AccumulateMetric(RunMetric metric, ULONGLONG value)
{
    MetricSummary* summary = &metricSummaries[metric];
    if (value < summary->minimum) {
        summary->minimum = value;
    }
    if (value > summary->maximum) {
        summary->maximum = value;
    }
    summary->total += value;
}

static void AccumulateSuccessfulRun(const RunResult* result)
{
    const Snapshot* snapshot = &result->snapshot;
    AccumulateMetric(MetricReadyUs, result->elapsedUs);
    AccumulateMetric(MetricHandles, snapshot->handles);
    AccumulateMetric(MetricThreads, snapshot->threads);
    AccumulateMetric(MetricModules, snapshot->modules);
    AccumulateMetric(MetricPrivateBytes, snapshot->privateBytes);
    AccumulateMetric(MetricWorkingSetBytes, snapshot->workingSet);
    AccumulateMetric(MetricIoReadBytes, snapshot->readBytes);
    AccumulateMetric(MetricIoWriteBytes, snapshot->writeBytes);
    AccumulateMetric(MetricIoReadOps, snapshot->readOperations);
    AccumulateMetric(MetricIoWriteOps, snapshot->writeOperations);
}

static const char* RunStatusText(RunStatus status)
{
    if (status == RunSuccess) {
        return "Success";
    }
    return status == RunTimeout ? "Timeout" : "Failure";
}

static const char* AssociationText(AssociationKind association)
{
    if (association == AssociationDirect) {
        return "Direct";
    }
    if (association == AssociationDescendant) {
        return "Descendant";
    }
    if (association == AssociationHandoff) {
        return "Handoff";
    }
    return "None";
}

static DWORD TextLength(const char* text)
{
    DWORD length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

static DWORD UnsignedLength(ULONGLONG value)
{
    DWORD length = 1;
    while (value >= 10) {
        value /= 10;
        ++length;
    }
    return length;
}

static void AppendSpaces(char* line, DWORD capacity, DWORD* length, DWORD count)
{
    while (count-- != 0 && *length + 1 < capacity) {
        line[(*length)++] = ' ';
    }
    line[*length] = '\0';
}

static void AppendTableCell(
    char* line,
    DWORD capacity,
    DWORD* length,
    const char* text,
    DWORD width)
{
    DWORD textLength = TextLength(text);
    AppendText(line, capacity, length, " ");
    AppendText(line, capacity, length, text);
    AppendSpaces(line, capacity, length, width > textLength ? width - textLength : 0);
    AppendText(line, capacity, length, " |");
}

static void AppendTableNumber(
    char* line,
    DWORD capacity,
    DWORD* length,
    ULONGLONG value,
    DWORD width)
{
    AppendText(line, capacity, length, " ");
    DWORD digits = UnsignedLength(value);
    AppendSpaces(line, capacity, length, width > digits ? width - digits : 0);
    AppendUnsigned(line, capacity, length, value);
    AppendText(line, capacity, length, " |");
}

static void AppendTableMissing(
    char* line,
    DWORD capacity,
    DWORD* length,
    DWORD width)
{
    AppendText(line, capacity, length, " ");
    AppendSpaces(line, capacity, length, width > 1 ? width - 1 : 0);
    AppendText(line, capacity, length, "- |");
}

static void PrintTableHeader(void)
{
    char line[MaximumTableLineLength];
    DWORD length = 0;
    AppendText(line, sizeof(line), &length, "|");
    for (DWORD column = 0; column < ColumnCount; ++column) {
        AppendTableCell(
            line,
            sizeof(line),
            &length,
            tableColumnNames[column],
            tableColumnWidths[column]);
    }
    AppendText(line, sizeof(line), &length, "\r\n|");
    for (DWORD column = 0; column < ColumnCount; ++column) {
        AppendText(line, sizeof(line), &length, " ");
        if (column == ColumnStatus || column == ColumnAssociation) {
            AppendText(line, sizeof(line), &length, ":");
            for (DWORD dash = 1; dash < tableColumnWidths[column]; ++dash) {
                AppendText(line, sizeof(line), &length, "-");
            }
        } else {
            for (DWORD dash = 1; dash < tableColumnWidths[column]; ++dash) {
                AppendText(line, sizeof(line), &length, "-");
            }
            AppendText(line, sizeof(line), &length, ":");
        }
        AppendText(line, sizeof(line), &length, " |");
    }
    AppendText(line, sizeof(line), &length, "\r\n");
    OutputText(line);
}

static void PrintTargetTitle(void)
{
    const WCHAR* start = SkipCommandSpaces(options.targetCommand);
    BOOL quoted = *start == L'"';
    if (quoted) {
        ++start;
    }
    const WCHAR* end = quoted ? start : EndCommandToken(start);
    if (quoted) {
        while (*end != L'\0' && *end != L'"') {
            ++end;
        }
    }
    OutputText("# ");
    OutputWideText(start, (DWORD)(end - start));
    OutputText("\r\n\r\n");
}

static void PrintRunRow(DWORD runNumber, const RunResult* result)
{
    char line[MaximumTableLineLength];
    DWORD length = 0;
    AppendText(line, sizeof(line), &length, "|");
    AppendTableNumber(line, sizeof(line), &length, runNumber, tableColumnWidths[ColumnRun]);
    AppendTableCell(
        line,
        sizeof(line),
        &length,
        RunStatusText(result->status),
        tableColumnWidths[ColumnStatus]);
    if (result->hasElapsed) {
        AppendTableNumber(
            line,
            sizeof(line),
            &length,
            result->elapsedUs,
            tableColumnWidths[ColumnReadyUs]);
    } else {
        AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnReadyUs]);
    }
    if (result->hasSnapshot) {
        const Snapshot* snapshot = &result->snapshot;
        AppendTableNumber(line, sizeof(line), &length, snapshot->handles, tableColumnWidths[ColumnHandles]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->threads, tableColumnWidths[ColumnThreads]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->modules, tableColumnWidths[ColumnModules]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->privateBytes, tableColumnWidths[ColumnPrivateBytes]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->workingSet, tableColumnWidths[ColumnWorkingSetBytes]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->readBytes, tableColumnWidths[ColumnReadBytes]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->writeBytes, tableColumnWidths[ColumnWriteBytes]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->readOperations, tableColumnWidths[ColumnReadOps]);
        AppendTableNumber(line, sizeof(line), &length, snapshot->writeOperations, tableColumnWidths[ColumnWriteOps]);
    } else {
        for (DWORD index = MetricHandles; index < MetricCount; ++index) {
            AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnHandles + index - MetricHandles]);
        }
    }
    if (result->hasElapsed) {
        AppendTableNumber(
            line,
            sizeof(line),
            &length,
            result->readinessProcessId,
            tableColumnWidths[ColumnPid]);
        AppendTableCell(
            line,
            sizeof(line),
            &length,
            AssociationText(result->association),
            tableColumnWidths[ColumnAssociation]);
    } else {
        AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnPid]);
        AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnAssociation]);
    }
    if (result->error != ERROR_SUCCESS) {
        AppendTableNumber(
            line,
            sizeof(line),
            &length,
            result->error,
            tableColumnWidths[ColumnWin32Error]);
    } else {
        AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnWin32Error]);
    }
    AppendText(line, sizeof(line), &length, "\r\n");
    OutputText(line);
}

static void PrintSummaryRow(
    const char* label,
    DWORD successful,
    SummaryKind kind)
{
    char line[MaximumTableLineLength];
    DWORD length = 0;
    AppendText(line, sizeof(line), &length, "|");
    AppendTableCell(
        line,
        sizeof(line),
        &length,
        label,
        tableColumnWidths[ColumnRun]);
    AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnStatus]);
    for (DWORD metric = 0; metric < MetricCount; ++metric) {
        if (successful == 0) {
            AppendTableMissing(
                line,
                sizeof(line),
                &length,
                tableColumnWidths[metricTableColumns[metric]]);
        } else {
            const MetricSummary* summary = &metricSummaries[metric];
            ULONGLONG value = kind == SummaryMinimum
                ? summary->minimum
                : kind == SummaryMean
                    ? summary->total / successful
                    : summary->maximum;
            AppendTableNumber(
                line,
                sizeof(line),
                &length,
                value,
                tableColumnWidths[metricTableColumns[metric]]);
        }
    }
    AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnPid]);
    AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnAssociation]);
    AppendTableMissing(line, sizeof(line), &length, tableColumnWidths[ColumnWin32Error]);
    AppendText(line, sizeof(line), &length, "\r\n");
    OutputText(line);
}

static void PrintSummary(DWORD successful)
{
    PrintSummaryRow("Min", successful, SummaryMinimum);
    PrintSummaryRow("Mean", successful, SummaryMean);
    PrintSummaryRow("Max", successful, SummaryMaximum);
    OutputText("\r\n");
}

void __stdcall main(void)
{
    DWORD preExistingProcessIds[MaximumProcesses];
    WCHAR targetCommand[MaximumCommandLength + 1];
    WCHAR executablePath[MaximumCommandLength + 1];
    readyState.preExistingProcessIds = preExistingProcessIds;
    readyState.executablePath = executablePath;
    options.targetCommand = targetCommand;

    BOOL helpRequested;
    if (!ParseOptions(&helpRequested)) {
        PrintUsage();
        ExitProcess(2);
    }
    if (helpRequested) {
        PrintUsage();
        ExitProcess(0);
    }
    if (!QueryPerformanceFrequency(&performanceFrequency)) {
        ErrorText("wassup: QueryPerformanceFrequency failed\r\n");
        ExitProcess(1);
    }
    DWORD successful = 0;
    BOOL allSuccessful = TRUE;
    ResetMetricSummaries();
    PrintTargetTitle();
    PrintTableHeader();
    for (DWORD run = 0; run < options.runs; ++run) {
        RunResult result;
        RunTarget(&result);
        PrintRunRow(run + 1, &result);
        if (result.status == RunSuccess) {
            AccumulateSuccessfulRun(&result);
            ++successful;
        } else {
            allSuccessful = FALSE;
        }
    }
    PrintSummary(successful);
    ExitProcess(allSuccessful ? 0 : 1);
}
