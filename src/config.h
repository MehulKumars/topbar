#pragma once
#include "common.h"

struct Theme {
    Color background, pill, pillHover, pillActive, text, subtext, accent;
    Color cpu, gpu, memory, disk, temp, hot, network, volume, bluetooth, battery, warn, power, clock;
};

struct Config {
    // [bar]
    std::wstring monitors = L"all";          // all | primary
    int height = 30;                          // DIPs (pixels at 100% scaling)
    int opacity = 100;                        // 30..100
    std::wstring font = L"Segoe UI Variable Text";
    float fontSize = 13.f;
    std::wstring iconFont;                    // empty = auto (Segoe Fluent Icons / Segoe MDL2 Assets)
    std::vector<std::wstring> modulesLeft{ L"windows" };
    std::vector<std::wstring> modulesCenter{ L"clock" };
    std::vector<std::wstring> modulesRight{ L"netspeed", L"network", L"cpu", L"gpu", L"memory", L"disk",
                                            L"volume", L"bluetooth", L"battery", L"power" };
    bool windowsPerMonitor = true;
    bool showActiveTitle = true;
    int maxTitleWidth = 260;
    int intervalMs = 1000;
    int intervalBatteryMs = 2000;
    bool netBits = false;
    bool cpuCoreBars = true;
    bool cpuTaskManager = false;              // cpu_usage = time (default) | taskmanager
    std::wstring gpuSelect = L"auto";         // auto | all | <index>

    // [behavior]
    bool hideInFullscreen = true;
    bool revealOnHover = true;
    int revealDelayMs = 350;
    std::wstring peekHotkey = L"Ctrl+Alt+B";
    int peekSeconds = 5;
    std::vector<std::wstring> gameApps;       // lowercase exe names that always hide the bar
    bool efficiencyMode = true;
    bool startWithWindows = true;             // on by default; unticking it in the menu saves 0
    bool animations = true;                   // hover / tooltip motion (also off with Windows animations off)

    // [clock]
    std::wstring dateFormat = L"ddd d MMM";
    bool clockSeconds = false;
    std::wstring clock24h = L"auto";          // auto | 1 | 0

    // [pet] a small animated companion walking along the empty part of the bar (off by default)
    bool petEnabled = false;
    std::wstring petFile;                     // resolved absolute path; empty = the built-in blob
    bool petWalk = true;                      // motion = walk | stay
    float petSpeed = 24.f;                    // DIPs per second
    int petSize = 0;                          // DIPs; 0 = fit the bar
    int petFps = 30;                          // movement frame rate
    bool petFacesLeft = false;                // which way the GIF looks
    std::wstring petArea = L"auto";           // auto | left | right
    int petSmooth = -1;                       // scaling: -1 auto, 0 crisp pixels, 1 smooth
    bool petPauseOnBattery = false;

    // [record] the button for Earshot, the call recorder. Hidden when Earshot isn't installed.
    bool recordShow = true;
    std::wstring recordApp;                   // full path; empty = %LOCALAPPDATA%\Earshot\earshot.exe
    std::wstring recordHotkey = L"Ctrl+Alt+R";
    std::wstring markHotkey = L"Ctrl+Alt+M";
    bool recordSuggest = true;                // offer to record when a call app uses the microphone

    // [colors]
    bool fromWallpaper = false;               // derive the palette from the wallpaper (off by default)
    int wallpaperTint = 60;                   // 0..100: how much colour the background and pills take
    Theme theme;

    std::wstring path;                        // where the config was loaded from
    FILETIME writeTime{};

    void LoadDefaultsTheme();
    // Loads from disk (creating the default file if missing). Returns true if parsed.
    bool Load();
    // Has the file changed on disk since Load()?
    bool ChangedOnDisk() const;
    // Persist one key (rewrites the line in place, keeping comments).
    void SetValue(const wchar_t* section, const wchar_t* key, const std::wstring& value);
    // Expands %VARIABLES% and makes a relative path absolute, starting next to the settings file.
    std::wstring ResolveUserPath(const std::wstring& p) const;

    static std::wstring ResolvePath();
};
