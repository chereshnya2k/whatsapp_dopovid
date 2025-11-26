// autotextwhatsapp_timer_aumid.cpp
// x64, C++17, Win32 API single-file
// Пошук вікна WhatsApp через AUMID (5319275A.WhatsAppDesktop...), агресивне фокусування,
// вставка через Ctrl+V, щогодини :45 ±(1..2) хв, Старт/Стоп, постійний відлік.

#include <windows.h>
#include <ShObjIdl.h>    // SHGetPropertyStoreForWindow
#include <propkey.h>     // PKEY_AppUserModel_ID
#include <propvarutil.h>
#include <string>
#include <thread>
#include <chrono>
#include <cwctype>
#include <atomic>
#include <random>
#include <sstream>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "propsys.lib")

static const wchar_t CLASS_NAME[] = L"AutoWhatsAppTimerAUMID";

static HWND hEditText = nullptr, hBtnSendNow = nullptr, hBtnStart = nullptr, hBtnStop = nullptr;
static HWND hLabelStatus = nullptr, hLabelCountdown = nullptr;

static std::atomic<bool> running(false), terminateWorker(false);
static std::thread workerThread;
static int lastSentHour = -1;

// ---------- utils ----------
static std::wstring Lower(const std::wstring& s) { std::wstring r; r.reserve(s.size()); for (wchar_t c : s) r.push_back(std::towlower(c)); return r; }
static std::wstring GetTextFromEdit(HWND h) { if (!IsWindow(h))return{}; int n = GetWindowTextLengthW(h); if (n <= 0)return{}; std::wstring s(n, L'\0'); GetWindowTextW(h, &s[0], n + 1); return s; }
static void SetStatus(const std::wstring& s) { if (IsWindow(hLabelStatus)) SetWindowTextW(hLabelStatus, s.c_str()); }
static void SetCountdown(const std::wstring& s) { if (IsWindow(hLabelCountdown)) SetWindowTextW(hLabelCountdown, s.c_str()); }

static std::wstring GetClassNameOf(HWND w) {
    wchar_t buf[256]; buf[0] = 0;
    GetClassNameW(w, buf, 256);
    return buf;
}

static bool GetAUMID(HWND hwnd, std::wstring& out) {
    IPropertyStore* store = nullptr;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store)))) return false;
    PROPVARIANT v; PropVariantInit(&v);
    bool ok = false;
    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &v))) {
        if (v.vt == VT_LPWSTR && v.pwszVal) { out = v.pwszVal; ok = true; }
    }
    PropVariantClear(&v);
    store->Release();
    return ok;
}

// score: AUMID match >> class hint >> title hint >> area
static int TitleScore(const std::wstring& t) {
    auto tl = Lower(t);
    if (tl == L"whatsapp") return 3;
    if (tl.rfind(L"whatsapp", 0) == 0) return 2;
    if (tl.find(L"whatsapp") != std::wstring::npos) return 1;
    return 0;
}

static BOOL CALLBACK EnumCandidate(HWND hwnd, LPARAM lp) {
    struct Ctx { HWND best = nullptr; long long score = -1; }*ctx = (Ctx*)lp;

    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != NULL) return TRUE;
    RECT rc; GetWindowRect(hwnd, &rc);
    if ((rc.right - rc.left) == 0 || (rc.bottom - rc.top) == 0) return TRUE;

    long long sc = 0;

    // AUMID
    std::wstring aumid;
    if (GetAUMID(hwnd, aumid)) {
        auto la = Lower(aumid);
        if (la.find(L"whatsapp") != std::wstring::npos || la.find(L"5319275a.whatsappdesktop") != std::wstring::npos) sc += 1'000'000;
    }

    // class hint
    std::wstring cls = GetClassNameOf(hwnd);
    auto lcls = Lower(cls);
    if (lcls == L"chrome_widgetwin_1" || lcls == L"applicationframewindow") sc += 100'000;

    // title hint
    int len = GetWindowTextLengthW(hwnd);
    if (len > 0) {
        std::wstring title(len, L'\0'); GetWindowTextW(hwnd, &title[0], len + 1);
        sc += TitleScore(title) * 10'000;
    }

    long long area = 1LL * (rc.right - rc.left) * (rc.bottom - rc.top);
    sc += area; // дрібний пріоритет

    if (sc > ctx->score) { ctx->score = sc; ctx->best = hwnd; }
    return TRUE;
}

static HWND FindWhatsAppWindow() {
    struct Ctx { HWND best; long long score; } ctx{ nullptr,-1 };
    EnumWindows(EnumCandidate, (LPARAM)&ctx);
    return ctx.best;
}

// aggressive foreground
static bool ForceForegroundAggressive(HWND target, int attempts = 4, bool useBlockInput = true) {
    if (!IsWindow(target)) return false;
    for (int i = 0;i < attempts;++i) {
        bool locked = false;
        if (useBlockInput) locked = !!BlockInput(TRUE);

        if (IsIconic(target)) ShowWindow(target, SW_RESTORE);
        ShowWindow(target, SW_SHOW);
        ShowWindowAsync(target, SW_SHOW);

        SetWindowPos(target, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        AllowSetForegroundWindow(ASFW_ANY);

        DWORD tgt = GetWindowThreadProcessId(target, nullptr);
        DWORD cur = GetCurrentThreadId();
        AttachThreadInput(cur, tgt, TRUE);

        keybd_event(VK_MENU, 0, 0, 0);
        SetForegroundWindow(target);
        BringWindowToTop(target);
        SetActiveWindow(target);
        SetFocus(target);
        keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);

        AttachThreadInput(cur, tgt, FALSE);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));

        HWND fg = GetForegroundWindow();
        bool ok = (fg == target);

        SetWindowPos(target, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (locked) BlockInput(FALSE);
        if (ok) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(180));
    }
    return false;
}

static void ClickBottomInputArea(HWND target) {
    RECT rcClient; GetClientRect(target, &rcClient);
    POINT pt{ (rcClient.right - rcClient.left) / 2, (rcClient.bottom - rcClient.top) - 50 };
    ClientToScreen(target, &pt);
    SetCursorPos(pt.x, pt.y);

    INPUT md = {}; md.type = INPUT_MOUSE; md.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    INPUT mu = {}; mu.type = INPUT_MOUSE; mu.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(1, &md, sizeof(INPUT));
    SendInput(1, &mu, sizeof(INPUT));
}

static void SendCtrlV() {
    INPUT downC = {}; downC.type = INPUT_KEYBOARD; downC.ki.wVk = VK_CONTROL;
    INPUT downV = {}; downV.type = INPUT_KEYBOARD; downV.ki.wVk = 'V';
    INPUT upV = downV; upV.ki.dwFlags = KEYEVENTF_KEYUP;
    INPUT upC = downC; upC.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &downC, sizeof(INPUT));
    SendInput(1, &downV, sizeof(INPUT));
    SendInput(1, &upV, sizeof(INPUT));
    SendInput(1, &upC, sizeof(INPUT));
}

static void PressEnter() {
    INPUT d = {}; d.type = INPUT_KEYBOARD; d.ki.wVk = VK_RETURN;
    INPUT u = d; u.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &d, sizeof(INPUT));
    SendInput(1, &u, sizeof(INPUT));
}

static bool SetClipboardUnicode(const std::wstring& s) {
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    SIZE_T cb = (s.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, cb);
    if (!h) { CloseClipboard(); return false; }
    void* p = GlobalLock(h);
    if (!p) { GlobalFree(h); CloseClipboard(); return false; }
    memcpy(p, s.c_str(), cb);
    GlobalUnlock(h);
    SetClipboardData(CF_UNICODETEXT, h);
    CloseClipboard();
    return true;
}

// more reliable than typing char-by-char
static bool PasteAndSend(const std::wstring& msg, HWND target) {
    if (!SetClipboardUnicode(msg)) return false;
    if (!ForceForegroundAggressive(target, 4, true)) return false;

    std::this_thread::sleep_for(std::chrono::milliseconds(140));
    ClickBottomInputArea(target);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    SendCtrlV();
    std::this_thread::sleep_for(std::chrono::milliseconds(140));
    PressEnter();
    return true;
}

static void SendNow() {
    std::wstring msg = GetTextFromEdit(hEditText);
    if (msg.empty()) { SetStatus(L"Порожнє повідомлення"); return; }

    HWND wa = FindWhatsAppWindow();
    if (!wa) { SetStatus(L"Вікно WhatsApp не знайдено"); return; }

    if (PasteAndSend(msg, wa)) {
        SetStatus(L"Надіслано");
    }
    else {
        SetStatus(L"Не вдалося перемкнути/вставити");
    }
}

// ---------- scheduler ----------
static std::chrono::system_clock::time_point NextBase45() {
    using namespace std::chrono;
    auto now = system_clock::now();
    time_t tt = system_clock::to_time_t(now);
    tm lt{}; localtime_s(&lt, &tt);
    lt.tm_min = 45; lt.tm_sec = 0;
    auto base = system_clock::from_time_t(mktime(&lt));
    if (now >= base) { lt.tm_hour += 1; base = system_clock::from_time_t(mktime(&lt)); }
    return base;
}
static int RandOffsetMin() { static std::mt19937 rng{ std::random_device{}() }; static int opts[4] = { -2,-1,1,2 }; std::uniform_int_distribution<int>d(0, 3); return opts[d(rng)]; }
static std::chrono::system_clock::time_point CalcNextScheduled() {
    using namespace std::chrono;
    auto base = NextBase45();
    auto sch = base + minutes(RandOffsetMin());
    if (system_clock::now() >= sch) sch = base + minutes(1);
    return sch;
}
static void FormatCountdown(std::chrono::system_clock::time_point when, std::wstring& out) {
    using namespace std::chrono;
    auto now = system_clock::now();
    auto rem = duration_cast<seconds>(when - now);
    long long s = rem.count(); if (s < 0) s = 0;
    int h = (int)(s / 3600), m = (int)((s % 3600) / 60), sec = (int)(s % 60);
    std::wstringstream ss; ss << L"До наступної відправки: "; if (h > 0) ss << h << L"г "; ss << m << L"хв " << sec << L"с";
    out = ss.str();
}

static void WorkerLoop() {
    using namespace std::chrono;
    auto scheduled = CalcNextScheduled();
    while (!terminateWorker.load()) {
        std::wstring line; FormatCountdown(scheduled, line); SetCountdown(line);

        auto now = system_clock::now();
        if (now >= scheduled) {
            time_t tt = system_clock::to_time_t(scheduled);
            tm lt{}; localtime_s(&lt, &tt);
            int hourToSend = lt.tm_hour;

            if (running.load()) {
                if (lastSentHour != hourToSend) {
                    SendNow(); // не збиває графік
                    lastSentHour = hourToSend;
                }
                else {
                    SetStatus(L"Пропущено дубль у цю годину");
                }
            }
            else {
                SetStatus(L"Таймер вимкнено. Вікно часу пройдено");
            }
            scheduled = CalcNextScheduled();
        }

        for (int i = 0;i < 10 && !terminateWorker.load();++i)
            std::this_thread::sleep_for(milliseconds(100));
    }
}

// ---------- UI ----------
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        CreateWindowW(L"STATIC", L"Повідомлення:", WS_VISIBLE | WS_CHILD, 10, 10, 760, 20, hwnd, nullptr, nullptr, nullptr);
        hEditText = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_LEFT | ES_MULTILINE | WS_VSCROLL,
            10, 35, 760, 120, hwnd, nullptr, nullptr, nullptr);

        hBtnSendNow = CreateWindowW(L"BUTTON", L"Відправити зараз", WS_TABSTOP | WS_VISIBLE | WS_CHILD | BS_DEFPUSHBUTTON,
            10, 165, 180, 34, hwnd, (HMENU)1, nullptr, nullptr);
        hBtnStart = CreateWindowW(L"BUTTON", L"Старт таймера", WS_TABSTOP | WS_VISIBLE | WS_CHILD,
            200, 165, 160, 34, hwnd, (HMENU)2, nullptr, nullptr);
        hBtnStop = CreateWindowW(L"BUTTON", L"Стоп таймера", WS_TABSTOP | WS_VISIBLE | WS_CHILD,
            370, 165, 160, 34, hwnd, (HMENU)3, nullptr, nullptr);

        hLabelStatus = CreateWindowW(L"STATIC", L"Готово", WS_VISIBLE | WS_CHILD, 10, 210, 760, 20, hwnd, nullptr, nullptr, nullptr);
        hLabelCountdown = CreateWindowW(L"STATIC", L"До наступної відправки: …", WS_VISIBLE | WS_CHILD, 10, 235, 760, 24, hwnd, nullptr, nullptr, nullptr);

        workerThread = std::thread(WorkerLoop);
        break;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == 1) {
            std::thread([]() { SendNow(); }).detach();
        }
        else if (LOWORD(wParam) == 2) {
            running.store(true); SetStatus(L"Таймер запущено");
        }
        else if (LOWORD(wParam) == 3) {
            running.store(false); SetStatus(L"Таймер зупинено");
        }
        break;
    case WM_CLOSE:
        terminateWorker.store(true);
        if (workerThread.joinable()) workerThread.join();
        DestroyWindow(hwnd);
        break;
    case WM_DESTROY: PostQuitMessage(0); break;
    default: return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc = {}; wc.lpfnWndProc = WndProc; wc.hInstance = hInst; wc.lpszClassName = CLASS_NAME; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(0, CLASS_NAME, L"AutoText WhatsApp (AUMID timer)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 820, 320, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) { CoUninitialize(); return 0; }
    ShowWindow(hwnd, nCmdShow);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }

    CoUninitialize();
    return 0;
}
