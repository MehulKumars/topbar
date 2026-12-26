// A bar on one monitor: appbar registration, layout, drawing and input, hover fades, and the pet
// drawn over the bar's empty space. The tooltip cards live in tooltip.cpp.
#include "app.h"

namespace {

enum : UINT_PTR { T_TIP = 10, T_TIPHIDE, T_ANIM };

constexpr wchar_t G_CPU = glyph::Cpu, G_GPU = glyph::Gpu, G_MEM = glyph::Mem, G_DISK = glyph::Disk, G_TEMP = glyph::Temp;
constexpr wchar_t G_DOWN = glyph::Down, G_UP = glyph::Up, G_ETH = glyph::Eth, G_OFFLINE = glyph::Offline, G_BT = glyph::Bt;
constexpr wchar_t G_MUTE = glyph::Mute, G_POWER = glyph::Power, G_VPN = glyph::Vpn;
const wchar_t* const G_WIFI = glyph::Wifi;

constexpr float kHoverSeconds = 0.14f;  // hover highlight fade

// Premultiplied source-over (the destination's alpha is ignored: the bar is opaque).
inline uint32_t Over(uint32_t s, uint32_t d) {
    uint32_t ia = 255 - (s >> 24);
    auto ch = [&](int sh) { return (((s >> sh) & 255) + (((d >> sh) & 255) * ia + 127) / 255) & 255; };
    return 0xFF000000u | (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

struct Span {
    enum Kind { Icon, Text, Bold, Sub, Bars } kind = Text;
    std::wstring text;
    Color color;
    float minW = 0;
    std::vector<float> bars;
    TextRun run;     // shaped once per frame
};
using Spans = std::vector<Span>;

constexpr float kPad = 10.f;     // inner horizontal padding of a module
constexpr float kGap = 6.f;      // gap between modules
constexpr float kMargin = 6.f;   // bar edge margin
constexpr float kVPad = 3.f;     // vertical inset of pills
constexpr float kBarW = 2.f, kBarGap = 1.f, kBarH = 13.f;

Font SpanFont(Span::Kind k) {
    switch (k) {
    case Span::Icon: return Font::Icon;
    case Span::Bold: return Font::Bold;
    case Span::Sub: return Font::Sub;
    default: return Font::Text;
    }
}

float SpanWidth(const Span& s) {
    if (s.kind == Span::Bars) return s.bars.empty() ? 0 : s.bars.size() * (kBarW + kBarGap) - kBarGap;
    return std::max(s.minW, s.run.width);
}

// Shape every text span once; widths and drawing reuse the layouts.
void PrepareSpans(Renderer& r, Spans& spans, float height) {
    for (auto& s : spans)
        if (s.kind != Span::Bars) s.run = r.MakeRun(s.text, SpanFont(s.kind), height);
}

float GapBefore(const Span* prev, const Span& s) {
    if (!prev) return 0;
    if (prev->kind == Span::Icon) return 5.f;
    if (s.kind == Span::Icon) return 9.f;
    if (s.kind == Span::Bars || prev->kind == Span::Bars) return 6.f;
    return 4.f;
}

float SpansWidth(const Spans& spans) {
    float w = 0;
    for (size_t i = 0; i < spans.size(); ++i) w += GapBefore(i ? &spans[i - 1] : nullptr, spans[i]) + SpanWidth(spans[i]);
    return w;
}

void DrawSpans(Renderer& r, const Theme& t, const Spans& spans, float x, float top, float bottom) {
    for (size_t i = 0; i < spans.size(); ++i) {
        const Span& s = spans[i];
        x += GapBefore(i ? &spans[i - 1] : nullptr, s);
        float w = SpanWidth(s);
        if (s.kind == Span::Bars) {
            float cy = (top + bottom) / 2, h = kBarH;
            float bx = x;
            for (float v : s.bars) {
                D2D1_RECT_F bg{ bx, cy - h / 2, bx + kBarW, cy + h / 2 };
                r.FillRect(bg, t.pillHover);
                float fh = std::max(1.f, h * Clamp01(v));
                Color c = v < 0.6f ? s.color : (v < 0.85f ? t.warn : t.hot);
                r.FillRect({ bx, bg.bottom - fh, bx + kBarW, bg.bottom }, c);
                bx += kBarW + kBarGap;
            }
        } else {
            // Numbers are right-aligned inside their fixed width so the bar doesn't jitter.
            float off = (s.minW > 0 && s.kind != Span::Icon) ? w - s.run.width : 0.f;
            // Icons sit 0.5 DIP lower to line up optically with text.
            float dy = s.kind == Span::Icon ? 0.5f : 0.f;
            r.DrawRun(s.run, x + off, top + dy, s.color);
        }
        x += w;
    }
}

std::wstring ClockTime(const Config& cfg, const SYSTEMTIME& st) {
    wchar_t buf[64];
    const wchar_t* fmt = nullptr;
    if (cfg.clock24h == L"1") fmt = cfg.clockSeconds ? L"HH':'mm':'ss" : L"HH':'mm";
    else if (cfg.clock24h == L"0") fmt = cfg.clockSeconds ? L"h':'mm':'ss tt" : L"h':'mm tt";
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, (fmt || cfg.clockSeconds) ? 0 : TIME_NOSECONDS, &st, fmt, buf, _countof(buf));
    return buf;
}

Spans BuildSpans(App& a, Mod mod) {
    const Theme& t = a.cfg.theme;
    const Stats& s = a.stats;
    Spans out;
    auto icon = [&](wchar_t g, const Color& c) { Span sp; sp.kind = Span::Icon; sp.text = std::wstring(1, g); sp.color = c; out.push_back(sp); };
    auto text = [&](const std::wstring& v, const Color& c, float minW = 0) { Span sp; sp.kind = Span::Text; sp.text = v; sp.color = c; sp.minW = minW; out.push_back(sp); };
    auto sub = [&](const std::wstring& v) { Span sp; sp.kind = Span::Sub; sp.text = v; sp.color = t.subtext; out.push_back(sp); };
    auto pct = [](float v) { return Fmt(L"%.0f%%", v * 100.f); };

    switch (mod) {
    case Mod::Clock: {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t date[64] = L"";
        if (!a.cfg.dateFormat.empty())
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, a.cfg.dateFormat.c_str(), date, _countof(date), nullptr);
        if (date[0]) { Span d; d.kind = Span::Sub; d.text = date; d.color = t.subtext; out.push_back(d); }
        Span tm; tm.kind = Span::Bold; tm.text = ClockTime(a.cfg, st); tm.color = t.clock; out.push_back(tm);
        break;
    }
    case Mod::NetSpeed:
        icon(G_DOWN, t.network);
        text(FormatRate(s.rxRate, a.cfg.netBits), t.text, a.wRate);
        icon(G_UP, t.network);
        text(FormatRate(s.txRate, a.cfg.netBits), t.text, a.wRate);
        break;
    case Mod::Network: {
        const NetInfo& n = s.net;
        if (n.kind == NetInfo::None) {
            icon(G_OFFLINE, t.hot);
            text(L"Offline", t.hot);
            break;
        }
        if (n.kind == NetInfo::Wifi) {
            int lvl = n.signal < 0 ? 3 : std::clamp(n.signal / 25, 0, 3);
            icon(G_WIFI[lvl], t.network);
            text(n.ssid.empty() ? L"Wi-Fi" : (n.ssid.size() > 18 ? n.ssid.substr(0, 17) + L"…" : n.ssid), t.text);
        } else if (n.kind == NetInfo::Ethernet) {
            icon(G_ETH, t.network);
            text(L"Ethernet", t.text);
        } else {
            icon(G_VPN, t.network);
            text(n.adapterName.size() > 14 ? n.adapterName.substr(0, 13) + L"…" : n.adapterName, t.text);
        }
        if (!n.internet) sub(L"no internet");
        break;
    }
    case Mod::Cpu:
        icon(G_CPU, t.cpu);
        text(pct(s.cpu), s.cpu > 0.9f ? t.hot : t.text, a.wPct);
        if (a.cfg.cpuCoreBars && s.cores.size() > 1 && s.cores.size() <= 64) {
            Span b; b.kind = Span::Bars; b.bars = s.cores; b.color = t.cpu; out.push_back(b);
        }
        if (!std::isnan(s.cpuTemp)) {
            icon(G_TEMP, TempColor(t, s.cpuTemp));
            text(Fmt(L"%.0f°", s.cpuTemp), s.cpuTemp >= 85 ? t.hot : t.text, a.wTemp);
        }
        break;
    case Mod::Gpu: {
        if (s.gpus.empty()) break;
        std::vector<int> which;
        if (a.cfg.gpuSelect == L"all") for (int i = 0; i < (int)s.gpus.size(); ++i) which.push_back(i);
        else if (!a.cfg.gpuSelect.empty() && iswdigit(a.cfg.gpuSelect[0])) {
            int i = _wtoi(a.cfg.gpuSelect.c_str());
            which.push_back(i >= 0 && i < (int)s.gpus.size() ? i : std::max(s.mainGpu, 0));
        } else which.push_back(std::max(s.mainGpu, 0));
        for (int i : which) {
            const GpuStat& g = s.gpus[i];
            icon(G_GPU, t.gpu);
            text(pct(g.usage), g.usage > 0.95f ? t.hot : t.text, a.wPct);
            if (!std::isnan(g.temp)) {
                icon(G_TEMP, TempColor(t, g.temp));
                text(Fmt(L"%.0f°", g.temp), g.temp >= 85 ? t.hot : t.text, a.wTemp);
            }
        }
        break;
    }
    case Mod::Memory:
        icon(G_MEM, t.memory);
        text(pct(s.memLoad), s.memLoad > 0.9f ? t.hot : t.text, a.wPct);
        sub(Fmt(L"%.1fG", s.memUsed / 1073741824.0));
        break;
    case Mod::Disk: {
        for (auto& d : s.drives) {
            if (d.letter != s.systemDrive || !d.total) continue;
            float used = 1.f - (float)((double)d.free / (double)d.total);
            icon(G_DISK, t.disk);
            text(pct(used), used > 0.92f ? t.hot : t.text, a.wPct);
            sub(Fmt(L"%c:", d.letter));
        }
        break;
    }
    case Mod::Volume: {
        if (!a.audio.present) break;
        if (a.audio.muted) { icon(G_MUTE, t.subtext); text(L"Muted", t.subtext); break; }
        float l = a.audio.level;
        icon(glyph::Volume(l), t.volume);
        text(pct(l), t.text, a.wPct);
        break;
    }
    case Mod::Bluetooth: {
        const BtInfo& b = s.bt;
        if (!b.present) break;
        if (!b.on) { icon(G_BT, t.subtext); break; }
        icon(G_BT, t.bluetooth);
        if (!b.connected.empty()) {
            std::wstring n = b.connected[0];
            if (n.size() > 16) n = n.substr(0, 15) + L"…";
            text(n, t.text);
            if (b.connected.size() > 1) sub(Fmt(L"+%zu", b.connected.size() - 1));
        }
        break;
    }
    case Mod::Battery: {
        const BatteryInfo& b = s.battery;
        if (!b.present || b.percent < 0) break;
        Color c = b.charging || b.onAC ? t.battery : (b.percent <= 15 ? t.hot : (b.percent <= 30 ? t.warn : t.battery));
        icon(glyph::Battery(b.percent, b.charging), c);
        text(Fmt(L"%d%%", b.percent), b.percent <= 15 && !b.onAC ? t.hot : t.text, a.wPct);
        break;
    }
    case Mod::Power:
        icon(G_POWER, t.power);
        break;
    case Mod::Record: {
        const Recorder& rec = a.recorder;
        std::wstring time = rec.elapsed >= 3600 ? Fmt(L"%d:%02d:%02d", rec.elapsed / 3600, rec.elapsed / 60 % 60, rec.elapsed % 60)
                                                : Fmt(L"%d:%02d", rec.elapsed / 60, rec.elapsed % 60);
        switch (rec.state) {
        case Recorder::State::Missing: break;
        case Recorder::State::Idle:
            icon(glyph::Mic, a.SuggestRecording() ? t.hot : t.subtext);
            if (a.SuggestRecording()) text(L"Record?", t.text);
            break;
        case Recorder::State::Starting: icon(glyph::Mic, t.hot); text(L"Starting", t.text); break;
        case Recorder::State::Recording:
            icon(rec.problem.empty() ? glyph::Record : glyph::Warning, rec.problem.empty() ? t.hot : t.warn);
            text(rec.JustMarked() ? L"Marked" : time, t.text);
            break;
        case Recorder::State::Paused: icon(glyph::Pause, t.warn); text(time, t.text); break;
        case Recorder::State::Saving: icon(glyph::Mic, t.accent); text(rec.progress >= 0 ? Fmt(L"Writing %d%%", rec.progress) : std::wstring(L"Saving"), t.text); break;
        case Recorder::State::Saved:
            icon(rec.problem.empty() ? glyph::Check : glyph::Warning, rec.problem.empty() ? t.battery : t.warn);
            text(L"Saved", t.text);
            break;
        case Recorder::State::Error: icon(glyph::Warning, t.warn); text(L"Not recording", t.text); break;
        }
        break;
    }
    default:
        break;
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------------------------

Bar::Bar(App& app, const MonitorDesc& m) : mon(m), app_(app) {}

Bar::~Bar() {
    if (hwnd) {
        KillTimer(hwnd, T_TIP);
        KillTimer(hwnd, T_TIPHIDE);
        KillTimer(hwnd, T_ANIM);
        UnregisterAppBar();
        DestroyWindow(hwnd);
        hwnd = nullptr;
    }
    FreeSurface();
}

bool Bar::Create() {
    pxHeight = (int)std::lround(app_.cfg.height * Scale());
    pxWidth = mon.rect.right - mon.rect.left;
    barRect = { mon.rect.left, mon.rect.top, mon.rect.right, mon.rect.top + pxHeight };
    hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"TopBarWnd", TOPBAR_NAME, WS_POPUP,
                           barRect.left, barRect.top, pxWidth, pxHeight, nullptr, nullptr, app_.inst, this);
    if (!hwnd) return false;
    BOOL yes = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof(yes));
    DwmSetWindowAttribute(hwnd, DWMWA_EXCLUDED_FROM_PEEK, &yes, sizeof(yes));
    DWM_WINDOW_CORNER_PREFERENCE pref = DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
    return true;
}

void Bar::SetMonitor(const MonitorDesc& m) {
    mon = m;
    Reposition();
}

void Bar::RegisterAppBar() {
    if (appbarRegistered || !hwnd) return;
    APPBARDATA abd{ sizeof(abd) };
    abd.hWnd = hwnd;
    abd.uCallbackMessage = WM_APP_APPBAR;
    appbarRegistered = SHAppBarMessage(ABM_NEW, &abd) != FALSE;
}

void Bar::UnregisterAppBar() {
    if (!appbarRegistered || !hwnd) return;
    APPBARDATA abd{ sizeof(abd) };
    abd.hWnd = hwnd;
    SHAppBarMessage(ABM_REMOVE, &abd);
    appbarRegistered = false;
}

void Bar::Reposition() {
    if (!hwnd) return;
    pxHeight = (int)std::lround(app_.cfg.height * Scale());
    RECT r = mon.rect;
    r.bottom = r.top + pxHeight;
    if (appbarRegistered) {
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = hwnd;
        abd.uEdge = ABE_TOP;
        abd.rc = r;
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.bottom = abd.rc.top + pxHeight;
        SHAppBarMessage(ABM_SETPOS, &abd);
        r = abd.rc;
    }
    barRect = r;
    pxWidth = r.right - r.left;

    LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
    if (app_.cfg.opacity < 100) {
        if (!(ex & WS_EX_LAYERED)) SetWindowLongW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, (BYTE)(app_.cfg.opacity * 255 / 100), LWA_ALPHA);
    } else if (ex & WS_EX_LAYERED) {
        SetWindowLongW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
    }
    SetWindowPos(hwnd, HWND_TOPMOST, r.left, r.top, pxWidth, pxHeight, SWP_NOACTIVATE);
    if (visible) Render();
}

void Bar::SetVisible(bool show) {
    if (show == visible || !hwnd) return;
    visible = show;
    if (show) {
        Render();
        SetWindowPos(hwnd, HWND_TOPMOST, barRect.left, barRect.top, pxWidth, pxHeight, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        HideTip(__LINE__);
        ShowWindow(hwnd, SW_HIDE);
    }
}

void Bar::HideTip(int line) {
    if (app_.tip.Owner() == this) app_.tip.Hide(line);
}

void Bar::EnsureSurface() {
    if (memDC_ && surfW_ == pxWidth && surfH_ == pxHeight) return;
    FreeSurface();
    HDC screen = GetDC(nullptr);
    memDC_ = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), std::max(pxWidth, 1), -std::max(pxHeight, 1), 1, 32, BI_RGB };
    void* bits = nullptr;
    dib_ = CreateDIBSection(memDC_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bits_ = (uint32_t*)bits;
    oldBmp_ = SelectObject(memDC_, dib_);
    surfW_ = std::max(pxWidth, 1);
    surfH_ = std::max(pxHeight, 1);
    petDrawn_ = false;
}

void Bar::FreeSurface() {
    if (memDC_) {
        SelectObject(memDC_, oldBmp_);
        DeleteDC(memDC_);
        memDC_ = nullptr;
    }
    if (dib_) { DeleteObject(dib_); dib_ = nullptr; }
    bits_ = nullptr;
    petDrawn_ = false;
    surfW_ = surfH_ = 0;
}

// --- Hover fades ------------------------------------------------------------------------------

float Bar::HoverLevel(Mod m, HWND h, double now) const {
    for (const Fade& f : fades_)
        if (f.mod == m && f.hwnd == h) return f.from + (f.to - f.from) * EaseOut((float)((now - f.start) / kHoverSeconds));
    return 0.f;
}

bool Bar::FadesBusy(double now) const {
    for (const Fade& f : fades_)
        if (now - f.start < kHoverSeconds) return true;
    return false;
}

void Bar::SetHover(int idx) {
    double now = NowSeconds();
    bool anim = app_.Animations();
    auto aim = [&](Mod m, HWND h, float to) {
        float cur = HoverLevel(m, h, now);
        for (Fade& f : fades_)
            if (f.mod == m && f.hwnd == h) { f = { m, h, anim ? cur : to, to, now }; return; }
        fades_.push_back({ m, h, anim ? 0.f : to, to, now });
    };
    if (hover >= 0 && hover < (int)hits.size()) aim(hits[hover].mod, hits[hover].hwnd, 0.f);
    hover = idx;
    if (idx >= 0 && idx < (int)hits.size()) aim(hits[idx].mod, hits[idx].hwnd, 1.f);
    if (!anim) {
        fades_.erase(std::remove_if(fades_.begin(), fades_.end(), [](const Fade& f) { return f.to == 0.f; }), fades_.end());
        return;
    }
    if (!animating_) {
        animating_ = true;
        SetTimer(hwnd, T_ANIM, 10, nullptr);
    }
}

// --- Pet ----------------------------------------------------------------------------------------

bool Bar::PetSpan(const std::wstring& area, float petCenter, float petWidth, float& left, float& right) const {
    const float m = 8.f;  // keep clear of the modules on either side
    float l0 = gapL_[0] + m, r0 = gapR_[0] - m, l1 = gapL_[1] + m, r1 = gapR_[1] - m;
    bool fit0 = r0 - l0 >= petWidth + 2.f, fit1 = r1 - l1 >= petWidth + 2.f;
    int pick;
    if (area == L"left") pick = 0;
    else if (area == L"right") pick = 1;
    else if (petCenter >= l0 && petCenter <= r0 && fit0) pick = 0;  // stay where it is while it fits
    else if (petCenter >= l1 && petCenter <= r1 && fit1) pick = 1;
    else pick = (r0 - l0) >= (r1 - l1) ? 0 : 1;
    left = pick ? l1 : l0;
    right = pick ? r1 : r0;
    return pick ? fit1 : fit0;
}

void Bar::PetErase() {
    if (!petDrawn_ || !bits_) { petDrawn_ = false; return; }
    int w = petRect_.right - petRect_.left;
    for (int y = petRect_.top; y < petRect_.bottom; ++y)
        memcpy(bits_ + (size_t)y * surfW_ + petRect_.left, petBackup_.data() + (size_t)(y - petRect_.top) * w, (size_t)w * 4);
    petDrawn_ = false;
}

void Bar::PetDraw() {
    const Pet& p = app_.pet;
    if (!bits_ || !p.shown || !p.sprite || p.frame >= p.sprite->frames.size()) return;
    const PetSprite& sp = *p.sprite;
    RECT want{ p.x, p.y, p.x + sp.w, p.y + sp.h }, surf{ 0, 0, surfW_, surfH_ };
    if (!IntersectRect(&petRect_, &want, &surf)) return;
    int w = petRect_.right - petRect_.left;
    petBackup_.resize((size_t)w * (petRect_.bottom - petRect_.top));
    const std::vector<uint32_t>& px = sp.frames[p.frame].px;
    for (int y = petRect_.top; y < petRect_.bottom; ++y) {
        uint32_t* row = bits_ + (size_t)y * surfW_;
        memcpy(petBackup_.data() + (size_t)(y - petRect_.top) * w, row + petRect_.left, (size_t)w * 4);
        const uint32_t* src = px.data() + (size_t)(y - p.y) * sp.w;
        for (int x = petRect_.left; x < petRect_.right; ++x) {
            int sx = x - p.x;
            uint32_t s = src[p.mirrored ? sp.w - 1 - sx : sx], a = s >> 24;
            if (a == 255) row[x] = s;
            else if (a) row[x] = Over(s, row[x]);
        }
    }
    petDrawn_ = true;
}

void Bar::Blit(const RECT& r) {
    if (!visible || !memDC_ || IsRectEmpty(&r)) return;
    HDC dc = GetDC(hwnd);
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, memDC_, r.left, r.top, SRCCOPY);
    ReleaseDC(hwnd, dc);
}

// One pet frame: put back the pixels it covered, draw it at its new place, and copy just the
// rectangle around both to the screen. A few thousand pixels, no layout, no text.
void Bar::PetUpdate() {
    if (!memDC_) return;
    GdiFlush();
    RECT before = petDrawn_ ? petRect_ : RECT{};
    PetErase();
    PetDraw();
    RECT after = petDrawn_ ? petRect_ : RECT{}, dirty{};
    UnionRect(&dirty, &before, &after);
    Blit(dirty);
}

void Bar::PetClear() {
    if (!petDrawn_) return;
    GdiFlush();
    RECT before = petRect_;
    PetErase();
    Blit(before);
}

bool Bar::PetHitTest(int px, int py) const {
    POINT pt{ px, py };
    return petDrawn_ && PtInRect(&petRect_, pt);
}

int Bar::HitTest(int px, int py) const {
    float x = px / Scale(), y = py / Scale();
    for (size_t i = 0; i < hits.size(); ++i) {
        const auto& r = hits[i].rect;
        if (x >= r.left && x < r.right && y >= 0 && y < pxHeight / Scale()) return (int)i;
    }
    return -1;
}

void Bar::Render() {
    if (!hwnd || pxWidth <= 0 || pxHeight <= 0) return;
    EnsureSurface();
    Renderer& r = app_.renderer;
    const Config& cfg = app_.cfg;
    const Theme& t = cfg.theme;
    float s = Scale();
    float W = pxWidth / s, H = pxHeight / s;
    float top = kVPad, bottom = H - kVPad;
    float radius = std::min(8.f, (bottom - top) / 2);

    // Remember what is hovered so the highlight survives re-layout.
    Mod hoverMod = Mod::None;
    HWND hoverHwnd = nullptr;
    if (hover >= 0 && hover < (int)hits.size()) { hoverMod = hits[hover].mod; hoverHwnd = hits[hover].hwnd; }
    std::vector<Hit> newHits;
    double now = NowSeconds();
    // Hovered pills brighten and pick up a hint of the module's own colour.
    auto pillColor = [&](Mod m, HWND h, const Color& base, const Color& hovered) {
        return Color::Lerp(base, hovered, HoverLevel(m, h, now));
    };
    auto hoverTint = [&](Mod m) { return Color::Lerp(t.pillHover, ModAccent(t, m), 0.12f); };

    if (!r.Begin(memDC_, pxWidth, pxHeight, (float)mon.dpi)) return;
    r.Clear(t.background);
    r.FillRect({ 0, H - 1.f / s, W, H }, t.pill);

    struct Item { Mod mod; Spans spans; float w = 0; };
    auto build = [&](const std::vector<std::wstring>& names) {
        std::vector<Item> v;
        for (auto& n : names) {
            Mod m = ModFromName(n);
            if (m == Mod::None) continue;
            Item it{ m };
            if (m != Mod::Windows) {
                it.spans = BuildSpans(app_, m);
                if (it.spans.empty()) continue;
                PrepareSpans(r, it.spans, bottom - top);
                it.w = SpansWidth(it.spans) + 2 * kPad;
            }
            v.push_back(std::move(it));
        }
        return v;
    };
    auto drawModule = [&](const Item& it, float x) {
        D2D1_RECT_F rc{ x, top, x + it.w, bottom };
        // The whole pill turns red while a call is being recorded, so it can't be missed.
        bool live = it.mod == Mod::Record && app_.recorder.Active();
        const Color& mark = app_.recorder.state == Recorder::State::Paused ? t.warn : t.hot;
        Color base = live ? Color::Lerp(t.pill, mark, 0.28f) : t.pill;
        r.FillRound(rc, radius, pillColor(it.mod, nullptr, base, live ? Color::Lerp(t.pill, mark, 0.42f) : hoverTint(it.mod)));
        DrawSpans(r, t, it.spans, x + kPad, top, bottom);
        newHits.push_back({ rc, it.mod, nullptr });
    };

    // Right group, laid out from the right edge.
    std::vector<Item> right = build(cfg.modulesRight);
    float x = W - kMargin;
    for (auto it = right.rbegin(); it != right.rend(); ++it) {
        if (it->mod == Mod::Windows) continue;
        x -= it->w;
        drawModule(*it, x);
        x -= kGap;
    }
    float rightEdge = x;

    // Centre group, centred on the monitor but never overlapping the right group.
    std::vector<Item> center = build(cfg.modulesCenter);
    float cw = 0;
    for (auto& it : center) if (it.mod != Mod::Windows) cw += it.w + kGap;
    if (cw > 0) cw -= kGap;
    float cx = std::min(W / 2 - cw / 2, rightEdge - cw);
    float centerLeft = cw > 0 ? cx : rightEdge;
    for (auto& it : center) {
        if (it.mod == Mod::Windows) continue;
        drawModule(it, cx);
        cx += it.w + kGap;
    }
    float centerRight = cw > 0 ? cx : rightEdge;

    // Left group; the window list takes whatever room is left.
    std::vector<Item> left = build(cfg.modulesLeft);
    float fixed = 0;
    for (auto& it : left) if (it.mod != Mod::Windows) fixed += it.w + kGap;
    float lx = kMargin;
    float leftLimit = centerLeft - kGap * 2;
    for (auto& it : left) {
        if (it.mod != Mod::Windows) {
            drawModule(it, lx);
            lx += it.w + kGap;
            continue;
        }
        float avail = leftLimit - lx - (fixed - (lx - kMargin));
        // Collect this monitor's windows.
        std::vector<WinItem*> wins;
        bool perMon = cfg.windowsPerMonitor && app_.bars.size() > 1;
        for (auto& w : app_.windows.items)
            if (!perMon || w.monitor == mon.handle) wins.push_back(&w);
        if (wins.empty()) continue;

        const float iconSz = 18.f, ipad = 7.f, igap = 2.f;
        HWND active = app_.windows.Active();
        float itemW = ipad * 2 + iconSz;
        WinItem* act = nullptr;
        for (auto* w : wins) if (w->hwnd == active) act = w;
        float titleW = 0;
        if (act && cfg.showActiveTitle && cfg.maxTitleWidth > 0)
            titleW = std::min((float)cfg.maxTitleWidth, r.Measure(act->title, Font::Text));
        auto total = [&](size_t n, float tw) { return n * itemW + (n ? (n - 1) * igap : 0) + (tw > 0 ? tw + 6.f : 0); };
        if (total(wins.size(), titleW) > avail) titleW = std::max(0.f, avail - total(wins.size(), 0) - 6.f);
        if (titleW < 40.f) titleW = 0;
        size_t shown = wins.size();
        float overflowW = itemW;
        if (total(shown, titleW) > avail) {
            while (shown > 0 && total(shown, titleW) + igap + overflowW > avail) --shown;
            // Keep the active window visible.
            if (act) {
                auto pos = std::find(wins.begin(), wins.end(), act) - wins.begin();
                if ((size_t)pos >= shown && shown > 0) std::swap(wins[shown - 1], wins[pos]);
            }
        }
        for (size_t i = 0; i < shown; ++i) {
            WinItem* w = wins[i];
            bool isAct = w->hwnd == active;
            float wdt = itemW + (isAct && titleW > 0 ? titleW + 6.f : 0);
            D2D1_RECT_F rc{ lx, top, lx + wdt, bottom };
            float lv = HoverLevel(Mod::Windows, w->hwnd, now);
            if (isAct) r.FillRound(rc, radius, Color::Lerp(t.pillActive, Color::Lerp(t.pillActive, t.text, 0.10f), lv));
            else if (w->flashing) r.FillRound(rc, radius, Color::Lerp(Color::Lerp(t.background, t.warn, 0.35f), t.pillHover, lv));
            else if (lv > 0.001f) r.FillRound(rc, radius, Color::Lerp(t.background, t.pillHover, lv));
            float cy = (top + bottom) / 2;
            D2D1_RECT_F ir{ lx + ipad, cy - iconSz / 2, lx + ipad + iconSz, cy + iconSz / 2 };
            if (w->icon) {
                r.Bitmap(w->icon.Get(), ir, w->minimized ? 0.45f : 1.f);
            } else {
                r.FillRound(ir, 4.f, t.accent.WithAlpha(w->minimized ? 0.4f : 0.85f));
                std::wstring letter = w->exe.empty() ? L"?" : std::wstring(1, (wchar_t)towupper(w->exe[0]));
                r.Text(letter, Font::Bold, ir, t.background, Align::Center);
            }
            if (isAct) {
                float mid = lx + ipad + iconSz / 2;
                r.FillRound({ mid - 6.f, bottom - 2.5f, mid + 6.f, bottom - 0.5f }, 1.f, t.accent);
                if (titleW > 0)
                    r.Text(w->title, Font::Text, { ir.right + 6.f, top, ir.right + 6.f + titleW, bottom }, t.text, Align::Left, true);
            } else if (!w->minimized) {
                float mid = lx + ipad + iconSz / 2;
                r.FillRound({ mid - 1.5f, bottom - 2.5f, mid + 1.5f, bottom - 0.5f }, 1.f, t.subtext);
            }
            newHits.push_back({ rc, Mod::Windows, w->hwnd });
            lx += wdt + igap;
        }
        if (shown < wins.size()) {
            D2D1_RECT_F rc{ lx, top, lx + overflowW, bottom };
            r.FillRound(rc, radius, pillColor(Mod::WindowOverflow, nullptr, t.pill, t.pillHover));
            r.Text(Fmt(L"+%zu", wins.size() - shown), Font::Text, rc, t.subtext, Align::Center);
            newHits.push_back({ rc, Mod::WindowOverflow, nullptr });
            lx += overflowW + igap;
        }
        lx += kGap - igap;
    }

    r.End();
    hits = std::move(newHits);
    hover = -1;
    for (size_t i = 0; i < hits.size(); ++i)
        if (hits[i].mod == hoverMod && hits[i].hwnd == hoverHwnd && hoverMod != Mod::None) hover = (int)i;

    // The empty stretches the pet may walk along: apps .. clock, and clock .. stats.
    if (cw > 0) {
        gapL_[0] = lx; gapR_[0] = centerLeft - kGap;
        gapL_[1] = centerRight; gapR_[1] = rightEdge;
    } else {
        gapL_[0] = lx; gapR_[0] = rightEdge;
        gapL_[1] = gapR_[1] = 0;
    }

    // The whole surface was just redrawn: put the pet back on top before it reaches the screen.
    GdiFlush();
    petDrawn_ = false;
    if (app_.PetBar() == this && app_.pet.shown) PetDraw();

    if (visible) {
        HDC dc = GetDC(hwnd);
        BitBlt(dc, 0, 0, pxWidth, pxHeight, memDC_, 0, 0, SRCCOPY);
        ReleaseDC(hwnd, dc);
    }
}

void Bar::OnClick(int idx, int button, POINT pt) {
    HideTip(__LINE__);
    if (idx < 0 || idx >= (int)hits.size()) {
        if (button == 1) app_.ShowContextMenu(pt);
        return;
    }
    Hit hit = hits[idx];
    app_.OnModuleClick(*this, hit, button, pt);
}

LRESULT CALLBACK Bar::StaticProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Bar* self = nullptr;
    if (m == WM_NCCREATE) {
        self = (Bar*)((CREATESTRUCTW*)l)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd = h;
    } else {
        self = (Bar*)GetWindowLongPtrW(h, GWLP_USERDATA);
    }
    if (self) return self->Proc(m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LRESULT Bar::Proc(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (memDC_) BitBlt(dc, 0, 0, pxWidth, pxHeight, memDC_, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            tracking_ = TrackMouseEvent(&tme) != FALSE;
        }
        int idx = HitTest(GET_X_LPARAM(l), GET_Y_LPARAM(l));
        if (idx != hover) {
            SetHover(idx);
            app_.UpdateCpuCounterDemand();
            Render();
            bool tipHere = app_.tip.Visible() && app_.tip.Owner() == this;
            if (tipHere) {
                // Crossing the small gap between two pills shouldn't close the card: wait a moment
                // and let it glide to the next module instead.
                if (idx >= 0) { KillTimer(hwnd, T_TIPHIDE); app_.tip.Show(this, hits[idx]); }
                else SetTimer(hwnd, T_TIPHIDE, 160, nullptr);
            } else {
                KillTimer(hwnd, T_TIP);
                if (idx >= 0) SetTimer(hwnd, T_TIP, 400, nullptr);
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        KillTimer(hwnd, T_TIP);
        KillTimer(hwnd, T_TIPHIDE);
        if (app_.tip.Owner() == this) app_.tip.FadeOut();
        if (hover != -1) { SetHover(-1); Render(); }
        app_.UpdateCpuCounterDemand();
        return 0;
    case WM_TIMER:
        if (w == T_TIP) {
            KillTimer(hwnd, T_TIP);
            if (hover >= 0 && hover < (int)hits.size()) app_.tip.Show(this, hits[hover]);
        } else if (w == T_TIPHIDE) {
            KillTimer(hwnd, T_TIPHIDE);
            if (hover < 0 && app_.tip.Owner() == this) app_.tip.FadeOut();
        } else if (w == T_ANIM) {
            Render();
            double now = NowSeconds();
            if (!FadesBusy(now)) {
                KillTimer(hwnd, T_ANIM);
                animating_ = false;
                fades_.erase(std::remove_if(fades_.begin(), fades_.end(), [](const Fade& f) { return f.to == 0.f; }), fades_.end());
            }
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP: {
        POINT pt{ GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        int idx = HitTest(pt.x, pt.y);
        if (idx < 0 && m == WM_LBUTTONUP && PetHitTest(pt.x, pt.y)) {
            app_.PetHop();  // poke the pet
            return 0;
        }
        ClientToScreen(hwnd, &pt);
        // Menus open just below the bar.
        pt.y = barRect.bottom;
        OnClick(idx, m == WM_LBUTTONUP ? 0 : (m == WM_RBUTTONUP ? 1 : 2), pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{ GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        ScreenToClient(hwnd, &pt);
        int idx = HitTest(pt.x, pt.y);
        if (idx >= 0) app_.OnModuleWheel(hits[idx], GET_WHEEL_DELTA_WPARAM(w));
        return 0;
    }
    case WM_APP_APPBAR:
        if (w == ABN_POSCHANGED) Reposition();
        else if (w == ABN_FULLSCREENAPP) app_.RequestWatch();
        return 0;
    case WM_ACTIVATE: {
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = hwnd;
        if (appbarRegistered) SHAppBarMessage(ABM_ACTIVATE, &abd);
        break;
    }
    case WM_WINDOWPOSCHANGED: {
        APPBARDATA abd{ sizeof(abd) };
        abd.hWnd = hwnd;
        if (appbarRegistered) SHAppBarMessage(ABM_WINDOWPOSCHANGED, &abd);
        break;
    }
    case WM_DPICHANGED: {
        UINT dpi = HIWORD(w);
        if (dpi != mon.dpi) { mon.dpi = dpi; Reposition(); }
        return 0;
    }
    case WM_DISPLAYCHANGE:
        return 0;
    }
    return DefWindowProcW(hwnd, m, w, l);
}
