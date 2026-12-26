#pragma once
#include "common.h"

// The record button. Recording itself is done by Earshot, a separate program that runs only while a
// call is being recorded. TopBar starts it, tells it to stop, and shows the small status file it
// writes. TopBar never touches the microphone or the network.
class Recorder {
public:
    enum class State { Missing, Idle, Starting, Recording, Paused, Saving, Saved, Error };

    // `app` is a full path from topbar.ini, or empty for %LOCALAPPDATA%\Earshot\earshot.exe.
    void Configure(const std::wstring& app);
    bool Refresh();                 // read the status file; true when something visible changed
    void DetectCall();              // is a call app using the microphone right now?
    bool Run(const wchar_t* args, bool console = false);
    void Toggle();
    bool JustMarked() const { return markedUntil_ > NowSeconds(); }

    bool Present() const { return state != State::Missing; }
    // A call is being captured at this moment (paused still counts: it is one click from recording).
    bool Active() const { return state == State::Starting || state == State::Recording || state == State::Paused; }

    State state = State::Missing;
    int elapsed = 0, words = 0, marks = 0;
    int progress = -1;              // percent, while the transcript is being written after a call
    bool hasKey = true;
    bool later = false;             // the transcript is written once the call is over
    std::wstring title, live, problem, why;
    std::wstring callApp;           // "Discord" while Discord uses the microphone

private:
    std::wstring exe_, status_;
    FILETIME seen_{};
    double startingUntil_ = 0, errorUntil_ = 0, markedUntil_ = 0;
    void Fail(const wchar_t* what);
};
