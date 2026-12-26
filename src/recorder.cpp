// The record button's other half: starting Earshot, reading its status, and noticing calls.
#include "recorder.h"
#include <shlobj.h>

namespace {

uint64_t Ticks(const FILETIME& f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }

bool IsFile(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ReadSmallUtf8(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"";
    char buf[8192];
    DWORD n = 0;
    BOOL ok = ReadFile(h, buf, sizeof(buf), &n, nullptr);
    CloseHandle(h);
    if (!ok || !n) return L"";
    std::wstring out((size_t)MultiByteToWideChar(CP_UTF8, 0, buf, (int)n, nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, buf, (int)n, out.data(), (int)out.size());
    return out;
}

const wchar_t* CallName(const std::wstring& lower) {
    static const struct { const wchar_t* part; const wchar_t* name; } known[] = {
        { L"discord", L"Discord" }, { L"zoom.exe", L"Zoom" }, { L"teams", L"Teams" }, { L"slack", L"Slack" },
        { L"whatsapp", L"WhatsApp" }, { L"chrome.exe", L"Browser" }, { L"msedge.exe", L"Browser" },
        { L"firefox.exe", L"Browser" }, { L"brave.exe", L"Browser" },
    };
    for (auto& k : known) if (lower.find(k.part) != std::wstring::npos) return k.name;
    return nullptr;
}

// Windows keeps a list of apps that used the microphone (it is what the tray's microphone icon
// shows). An app whose last use has no end time is using it now.
std::wstring MicUser(const std::wstring& key) {
    HKEY list;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &list) != ERROR_SUCCESS) return L"";
    std::wstring found;
    wchar_t name[256];
    for (DWORD i = 0; found.empty(); ++i) {
        DWORD len = _countof(name);
        LSTATUS r = RegEnumKeyExW(list, i, name, &len, nullptr, nullptr, nullptr, nullptr);
        if (r == ERROR_MORE_DATA) continue;
        if (r != ERROR_SUCCESS) break;
        const wchar_t* app = CallName(ToLower(name));
        if (!app) continue;
        uint64_t start = 0, stop = 1;
        DWORD size = sizeof(start);
        if (RegGetValueW(list, name, L"LastUsedTimeStart", RRF_RT_REG_QWORD, nullptr, &start, &size) != ERROR_SUCCESS) continue;
        size = sizeof(stop);
        if (RegGetValueW(list, name, L"LastUsedTimeStop", RRF_RT_REG_QWORD, nullptr, &stop, &size) != ERROR_SUCCESS) continue;
        if (start && !stop) found = app;
    }
    RegCloseKey(list);
    return found;
}

}  // namespace

void Recorder::Configure(const std::wstring& app) {
    std::wstring dir;
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) dir = std::wstring(local) + L"\\Earshot";
    CoTaskMemFree(local);
    exe_ = app.empty() ? dir + L"\\earshot.exe" : app;
    status_ = dir + L"\\status.txt";
    seen_ = {};
    Refresh();
}

bool Recorder::Refresh() {
    State before = state;
    int beforeElapsed = elapsed, beforeMarks = marks;
    int beforeProgress = progress;
    std::wstring beforeLive = live, beforeProblem = problem;

    if (!IsFile(exe_)) {
        state = State::Missing;
        return before != state;
    }
    WIN32_FILE_ATTRIBUTE_DATA d{};
    bool have = GetFileAttributesExW(status_.c_str(), GetFileExInfoStandard, &d) != FALSE;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    double age = have ? ((double)Ticks(now) - (double)Ticks(d.ftLastWriteTime)) / 1e7 : 1e9;

    if (have && Ticks(d.ftLastWriteTime) != Ticks(seen_)) {
        std::wstring text = ReadSmallUtf8(status_);
        if (text.empty()) return false;  // being replaced right now; the next look gets it
        seen_ = d.ftLastWriteTime;
        elapsed = words = marks = 0;
        progress = -1;
        hasKey = true;
        later = false;
        title.clear(); live.clear(); problem.clear(); why.clear();
        for (auto& line : Split(text, L'\n')) {
            size_t eq = line.find(L'=');
            if (eq == std::wstring::npos) continue;
            std::wstring k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
            if (k == L"state") {
                state = v == L"recording" ? State::Recording : v == L"paused" ? State::Paused : v == L"saving" ? State::Saving
                      : v == L"saved" ? State::Saved : v == L"error" ? State::Error : State::Idle;
            }
            else if (k == L"elapsed") elapsed = _wtoi(v.c_str());
            else if (k == L"words") words = _wtoi(v.c_str());
            else if (k == L"marks") marks = _wtoi(v.c_str());
            else if (k == L"progress") progress = _wtoi(v.c_str());
            else if (k == L"later") later = v == L"1";
            else if (k == L"key") hasKey = v != L"0";
            else if (k == L"title") title = v;
            else if (k == L"live") live = v;
            else if (k == L"problem") problem = v;
            else if (k == L"why") why = v;
        }
        startingUntil_ = errorUntil_ = 0;
        if (state == State::Recording && before == State::Recording && marks > beforeMarks) markedUntil_ = NowSeconds() + 2;
    }
    if (state == State::Missing) state = State::Idle;
    // Earshot rewrites the file every second. If it stopped, it isn't recording, whatever the file says.
    bool busy = state == State::Recording || state == State::Paused || state == State::Saving;
    if (busy && age > 8) {
        state = State::Error;
        problem = L"The recorder stopped unexpectedly. What it had is saved.";
    }
    if (state == State::Saved && age > 8) state = State::Idle;
    if (state == State::Error && age > 60 && errorUntil_ < NowSeconds()) state = State::Idle;
    if (startingUntil_ > 0) {
        if (NowSeconds() < startingUntil_) state = State::Starting;
        else Fail(L"Earshot didn't start.");
    }
    return state != before || elapsed != beforeElapsed || live != beforeLive || problem != beforeProblem || progress != beforeProgress;
}

void Recorder::DetectCall() {
    if (state == State::Missing) return;
    static const std::wstring base =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone";
    callApp = MicUser(base + L"\\NonPackaged");
    if (callApp.empty()) callApp = MicUser(base);  // Store apps
}

bool Recorder::Run(const wchar_t* args, bool console) {
    if (!IsFile(exe_)) return false;
    std::wstring cmd = L"\"" + exe_ + L"\" " + args;
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    // Normal priority, because TopBar itself runs below it and a recorder must not skip.
    DWORD flags = NORMAL_PRIORITY_CLASS | (console ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW);
    if (!CreateProcessW(exe_.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void Recorder::Fail(const wchar_t* what) {
    state = State::Error;
    problem = what;
    startingUntil_ = 0;
    errorUntil_ = NowSeconds() + 10;
}

void Recorder::Toggle() {
    if (state == State::Missing || state == State::Starting) return;
    bool stopping = state == State::Recording || state == State::Paused;
    if (!Run(L"toggle")) {
        Fail(L"Earshot couldn't be started.");
        return;
    }
    if (!stopping) {
        state = State::Starting;
        startingUntil_ = NowSeconds() + 6;
    }
}
