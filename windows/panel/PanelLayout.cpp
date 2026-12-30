#include "PanelState.h"

namespace panel_ui {

void invalidateControl(int id) {
    if (!window || id < 0 || id >= int(controls.size()))
        return;
    InvalidateRect(window, &controls[id].rect, FALSE);
}

static void showIfChanged(int id, bool show) {
    if (controls[id].visible != show) {
        controls[id].visible = show;
        invalidateControl(id);
    }
}

static void enableIfChanged(int id, bool enable) {
    if (controls[id].enabled != enable) {
        controls[id].enabled = enable;
        invalidateControl(id);
    }
}

RECT controlScreenRect(int id) {
    RECT r = controls[id].rect;
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT *>(&r), 2);
    return r;
}

std::string utf8(const std::wstring &w) { return tv::i18n::toUtf8(w); }
std::wstring T(tv::i18n::Key k) { return tv::i18n::tr(model.language, k); }
void colors() { initThemeColors(); }
void readScale() { readTextScale(); }
RECT box(int x, int y, int w, int h) { return {px(x), px(y), px(x + w), px(y + h)}; }

void put(int id, int x, int y, int w, int h) {
    controls[id].rect = box(x, y, w, h);
}
void putScrollable(int id, int x, int y, int w, int h) {
    put(id, x, y, w, h);
    controls[id].scrollable = true;
    OffsetRect(&controls[id].rect, 0, -scrollY);
}
void set(int id, const std::wstring &s) {
    if (controls[id].text != s) {
        controls[id].text = s;
        invalidateControl(id);
    }
}

std::wstring getText(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0)
        return {};
    std::wstring s(len + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(wcslen(s.c_str()));
    return s;
}

ShareTab loadShareTab() {
    if (panel::isIsolated())
        return ShareTab::Tailscale;
    wchar_t buf[32]{};
    DWORD sz = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\TailRemote", L"ShareTab", RRF_RT_REG_SZ, nullptr, buf, &sz) ==
            ERROR_SUCCESS) {
        if (_wcsicmp(buf, L"direct") == 0) return ShareTab::Direct;
        if (_wcsicmp(buf, L"public") == 0) return ShareTab::Public;
    }
    return ShareTab::Tailscale;
}

void saveShareTab(ShareTab tab) {
    if (panel::isIsolated())
        return;
    const wchar_t *val = tab == ShareTab::Public ? L"public" : tab == ShareTab::Direct ? L"direct" : L"tailscale";
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\TailRemote", L"ShareTab", REG_SZ, val,
                    DWORD((wcslen(val) + 1) * sizeof(wchar_t)));
}


bool isTailscaleHttpsRequired() {
    return model.url.empty() && model.networkError.find(L"login.tailscale.com/admin/dns") != std::wstring::npos;
}

static bool isTailscaleNotInstalled() {
    return model.url.empty() &&
           (model.networkError == L"Tailscale isn't installed." ||
            model.networkError == L"Tailscale isn\u2019t installed." ||
            model.networkError == L"Install Tailscale for Windows");
}

static int visibleClientWidthDip() {
    if (window && dpi > 0 && textScale > 0) {
        RECT r{};
        if (GetClientRect(window, &r) && r.right > 0)
            return MulDiv(r.right, 9600, dpi * textScale);
    }
    return width;
}

static int tsVisibleRightEdgeDip() {
    return std::min(width - 36, visibleClientWidthDip() - 20);
}

struct TsLinkLayout {
    bool wrapped = false;
    int prefixW = 0;
    int linkX = 88;
    int linkYOffset = 36;
    int linkW = 0;
    int linkH = 18;
    int hintW = 0;
    int hintH = 18;
};

static TsLinkLayout computeTsLinkLayout() {
    TsLinkLayout out{};
    float scaleF = float(dpi * textScale) / 9600.0f;
    if (!isTailscaleNotInstalled() || !fmtRegular || scaleF <= 0.0f)
        return out;
    int rightEdge = tsVisibleRightEdgeDip();
    int availDip = std::max(24, rightEdge - 88);
    int prefixDip = int(std::ceil(measureTextWidth(controls[HintLabel].text, fmtRegular.Get()) / scaleF));
    int prefixSpaceDip = int(std::ceil(measureTextWidth(controls[HintLabel].text + L" ", fmtRegular.Get()) / scaleF));
    if (prefixSpaceDip <= prefixDip)
        prefixSpaceDip = prefixDip + 4;
    int linkDip = std::max(24, int(std::ceil(measureTextWidth(controls[TsGetTailscale].text, fmtRegular.Get()) / scaleF))) + 2;
    if (prefixSpaceDip + linkDip <= availDip) {
        out.wrapped = false;
        out.hintW = prefixDip + 2;
        out.hintH = 18;
        out.linkX = 88 + prefixSpaceDip;
        out.linkYOffset = 36;
        out.linkW = linkDip;
        out.linkH = 18;
    } else {
        out.wrapped = true;
        out.hintW = availDip;
        if (prefixDip > availDip) {
            float wrappedHintH = measureWrappedTextHeight(controls[HintLabel].text, fmtRegular.Get(), pxf(float(availDip))) / scaleF;
            out.hintH = std::max(18, int(std::ceil(wrappedHintH)) + 2);
        } else {
            out.hintH = 18;
        }
        out.linkX = (88 + linkDip <= rightEdge) ? 88 : 36;
        out.linkYOffset = 36 + out.hintH + 2;
        int linkMaxW = std::max(24, rightEdge - out.linkX);
        out.linkW = std::min(linkDip, linkMaxW);
        if (linkDip > linkMaxW) {
            float wrappedH = measureWrappedTextHeight(controls[TsGetTailscale].text, fmtRegular.Get(), pxf(float(linkMaxW))) / scaleF;
            out.linkH = std::max(18, int(std::ceil(wrappedH)) + 2);
        } else {
            out.linkH = 18;
        }
    }
    return out;
}

bool isTailscaleUnexpectedError() {
    if (!model.url.empty() || model.networkError.empty() || isTailscaleHttpsRequired())
        return false;
    return !isTailscaleNotInstalled() &&
           model.networkError != L"Connect to Tailscale" &&
           model.networkError != L"Tailscale is reconnecting...";
}

float desiredCardHeight() {
    if (shareTab == ShareTab::Tailscale) {
        if (!model.url.empty())
            return 120.0f;
        if (isTailscaleNotInstalled()) {
            TsLinkLayout l = computeTsLinkLayout();
            return l.wrapped ? std::max(90.0f, float(l.linkYOffset + l.linkH + 16)) : 72.0f;
        }
        return (isTailscaleHttpsRequired() || isTailscaleUnexpectedError()) ? 114.0f : 72.0f;
    }
    if (shareTab == ShareTab::Public) {
        return pubHostError.empty() ? 62.0f : 84.0f;
    }
    if (model.directEnabled)
        return model.directError.empty() ? 182.0f : 224.0f;
    return model.directError.empty() ? 72.0f : 114.0f;
}

void fitWindowHeight() {
    if (!window || IsIconic(window))
        return;
    RECT outer{}, client{};
    GetWindowRect(window, &outer);
    GetClientRect(window, &client);
    int curOuterH = outer.bottom - outer.top;
    int curOuterW = outer.right - outer.left;
    int curClientH = client.bottom - client.top;
    int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);

    MONITORINFO mi{sizeof mi};
    RECT work{0, 0, 1920, 1080};
    if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi))
        work = mi.rcWork;
    int workH = std::max(1, int(work.bottom - work.top));
    int minClientPx = px(kMinH);
    int maxAutoPx = std::min(px(kMaxAutoH), std::max(minClientPx, workH - frameY - px(48)));

    int desiredClientDip = 82 + int(std::round(desiredCardHeight())) + 44 + devicesCardHeight() + 18 + kFooterH;
    int targetClientPx = std::clamp(px(desiredClientDip), minClientPx, maxAutoPx);
    if (userResized && targetClientPx < curClientH)
        return;

    int targetOuterPx = targetClientPx + frameY;
    int newTop = outer.top;
    if (newTop + targetOuterPx > work.bottom)
        newTop = std::max<int>(work.top, work.bottom - targetOuterPx);
    if (std::abs(targetOuterPx - curOuterH) < 2 && newTop == outer.top)
        return;
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | (newTop == outer.top ? SWP_NOMOVE : 0);
    SetWindowPos(window, nullptr, outer.left, newTop, curOuterW, targetOuterPx, flags);
}

void startCardAnimation() {
    if (targetCardH != desiredCardHeight()) {
        targetCardH = desiredCardHeight();
        fitWindowHeight();
        layout();
    }
    float targetT = model.directEnabled ? 1.0f : 0.0f;
    float tabTarget = shareTab == ShareTab::Public ? 2.f : shareTab == ShareTab::Direct ? 1.f : 0.f;
    bool needAnim = std::fabs(tabAnim - tabTarget) >= 0.01f || std::fabs(targetCardH - currentCardH) >= 0.5f || std::fabs(targetT - toggleAnim) >= 0.01f;
    if (window && needAnim) {
        if (animQpcFreq.QuadPart == 0)
            QueryPerformanceFrequency(&animQpcFreq);
        QueryPerformanceCounter(&animLastQpc);
        SetTimer(window, 7, 8, nullptr);
    } else {
        currentCardH = targetCardH;
        toggleAnim = targetT;
        if (window)
            KillTimer(window, 7);
    }
}

static int pubTotalBottomDip = 480;
bool compact() { return width < 448; }
int deviceTop() { return 82 + int(std::round(currentCardH)) + 44; }
int devicesCardHeight() {
    if (peers.empty())
        return 56;
    return int(peers.size()) * kRowH + 2;
}
int totalContentHeight() {
    if (shareTab == ShareTab::Public)
        return std::max(1, pubTotalBottomDip - kHeaderH);
    // Content spans from y = kHeaderH to bottom of My Devices card + 16dip bottom padding.
    return (deviceTop() + devicesCardHeight() + 16) - kHeaderH;
}
int maxContentScroll() {
    int viewH = std::max(1, height - kHeaderH - kFooterH);
    return std::max(0, px(totalContentHeight()) - px(viewH));
}

void layoutDevices() {
    putScrollable(PeersTitle, 22, deviceTop() - 26, width - 44, 20);
    for (size_t i = 0; i < peers.size(); ++i)
        putScrollable(FirstPeer + int(i), 21, deviceTop() + 1 + int(i) * kRowH, width - 42, kRowH);
    putScrollable(EmptyLabel, 36, deviceTop() + 12, width - 72, 32);
}

void syncPublicEdits() {
    const bool showPub = (shareTab == ShareTab::Public);
    auto placeEdit = [&](HWND h, const RECT &rc) {
        if (!h) return;
        if (!showPub || IsRectEmpty(&rc) || rc.top < px(kHeaderH) || rc.bottom > px(height - kFooterH)) {
            ShowWindow(h, SW_HIDE);
            return;
        }
        SetWindowPos(h, nullptr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(h, SW_SHOWNOACTIVATE);
    };
    auto padBox = [&](const RECT &boxRc) -> RECT {
        if (IsRectEmpty(&boxRc)) return RECT{};
        int padX = px(8), padY = px(6);
        return RECT{boxRc.left + padX, boxRc.top + padY, boxRc.right - padX, boxRc.bottom - padY};
    };
    placeEdit(pubHostPwHwnd, padBox(pubHostPwBoxRect));
    placeEdit(pubRemoteIdHwnd, padBox(pubRemoteIdBoxRect));
    placeEdit(pubRemotePwHwnd, padBox(pubRemotePwBoxRect));
    placeEdit(pubServerUrlHwnd, padBox(pubServerUrlBoxRect));
    placeEdit(pubServerKeyHwnd, padBox(pubServerKeyBoxRect));
}

void layout() {
    RECT r{};
    GetClientRect(window, &r);
    width = std::max(360, MulDiv(r.right, 9600, dpi * textScale));
    height = std::max(380, MulDiv(r.bottom, 9600, dpi * textScale));
    scrollY = std::clamp(scrollY, 0, maxContentScroll());

    // Fixed header: Left status | Center segmented Tailscale/LAN/Public tabs | Right minimize & close
    constexpr int kSegW = 248, kSegH = 26;
    constexpr int statusX = 16;
    int segX = (width - kSegW) / 2;
    float stateTw = measureTextWidth(controls[StatusLabel].text, fmtSemiBold.Get()) / (float(dpi * textScale) / 9600.0f);
    int maxStateW = std::max(56, segX - statusX - 10);
    int statePillW = std::clamp(int(std::ceil(stateTw)) + 34, 56, std::min(compact() ? 96 : 114, maxStateW));
    put(StatusLabel, statusX, 12, statePillW, 25);
    put(TabTailscale, segX + 2, 13, 80, kSegH - 4);
    put(TabDirect, segX + 84, 13, 80, kSegH - 4);
    put(TabPublic, segX + 166, 13, 80, kSegH - 4);
    put(WinMinBtn, width - 82, 8, 36, 32);
    put(WinCloseBtn, width - 44, 8, 36, 32);

    // Scrollable middle content (Share This PC + My Devices)
    putScrollable(SectionLabel, 22, 54, width - 44, 20);

    // Tailscale card controls (card x = 20..width-20, h = 120; QR = 88x88 with exact 16dip top/bottom/right)
    int cardTop = 82;
    int textWidth = width - ((!model.url.empty() && !compact()) ? 226 : 124);
    putScrollable(HostLabel, 88, cardTop + 14, textWidth, 21);
    putScrollable(HintLabel, 88, cardTop + 36, textWidth, 18);
    putScrollable(Copy, 36, cardTop + 69, 116, 34);
    putScrollable(QR, width - 36 - 88, cardTop + 16, 88, 88);
    {
        float scaleF = float(dpi * textScale) / 9600.0f;
        for (int id : {TsOpenConsole, TsCopyAiBtn}) {
            int buttonW = std::clamp(
                int(std::ceil(measureTextWidth(controls[id].text, fmtSemiBold.Get()) / scaleF)) + 36, 116,
                std::max(116, width - 72));
            putScrollable(id, 36, cardTop + 68, buttonW, 32);
        }
        if (isTailscaleNotInstalled() && fmtRegular) {
            TsLinkLayout l = computeTsLinkLayout();
            putScrollable(HintLabel, 88, cardTop + 36, l.hintW, l.hintH);
            putScrollable(TsGetTailscale, l.linkX, cardTop + l.linkYOffset, l.linkW, l.linkH);
        } else {
            putScrollable(TsGetTailscale, 0, 0, 0, 0);
        }
    }

    // Direct Network inline card controls (top-right toggle pinned at cardTop + 22)
    float dirTitleW = std::min(float(width - 190), measureTextWidth(controls[DirectTitle].text, fmtHost.Get()) /
                                                       (float(dpi * textScale) / 9600.0f) + 6.0f);
    int dirTitleDip = std::max(40, int(std::ceil(dirTitleW)));
    const int dirErrShift = model.directError.empty() ? 0 : 42;
    putScrollable(DirectTitle, 36, cardTop + 14, dirTitleDip, 21);
    putScrollable(DirPortPill, 36 + dirTitleDip + 6, cardTop + 14, 58, 20);
    putScrollable(DirToggle, width - 36 - 38, cardTop + 22, 38, 22);
    putScrollable(DirectSubtitle, 36, cardTop + 37, width - 122, 18);
    {
        float scaleF = float(dpi * textScale) / 9600.0f;
        int dirAiW = std::clamp(
            int(std::ceil(measureTextWidth(controls[DirCopyAiBtn].text, fmtSemiBold.Get()) / scaleF)) + 36, 116,
            std::max(116, width - 72));
        putScrollable(DirCopyAiBtn, 36, cardTop + 68, dirAiW, 30);
    }
    putScrollable(DirAddrCombo, 36, cardTop + 88 + dirErrShift, std::min(220, width - 170), 28);
    putScrollable(NoInterface, 36, cardTop + 92 + dirErrShift, std::min(260, width - 160), 20);
    putScrollable(DirCopyBtn, 36, cardTop + 127 + dirErrShift, 116, 30);
    putScrollable(DirResetBtn, 160, cardTop + 127 + dirErrShift, 34, 30);
    putScrollable(DirQrBtn, width - 36 - 88, cardTop + 78 + dirErrShift, 88, 88);

    layoutDevices();
    if (shareTab == ShareTab::Public) {
        int innerX = 36;
        int innerW = std::max(200, width - 72);
        int btnW = 76;
        int pwW = std::clamp((innerW - btnW - 16) * 35 / 100, 100, 148);
        int btnX = width - 36 - btnW;
        int pwX = btnX - 8 - pwW;
        int idW = std::max(90, pwX - 8 - innerX);

        int c1Top = 82;
        int c1H = pubHostError.empty() ? 62 : 84;
        pubThisDeviceRect = box(20, c1Top - MulDiv(scrollY, 9600, dpi * textScale), width - 40, c1H);
        pubHostPwBoxRect = box(pwX, c1Top + 14 - MulDiv(scrollY, 9600, dpi * textScale), pwW, 34);
        putScrollable(PubHostActionBtn, btnX, c1Top + 14, btnW, 34);

        int c2TitleY = c1Top + c1H + 16;
        int c2Top = c2TitleY + 24;
        int c2H = pubViewerError.empty() ? 96 : 116;
        pubConnectCardRect = box(20, c2Top - MulDiv(scrollY, 9600, dpi * textScale), width - 40, c2H);
        pubRemoteIdBoxRect = box(innerX, c2Top + 14 - MulDiv(scrollY, 9600, dpi * textScale), idW, 34);
        pubRemotePwBoxRect = box(pwX, c2Top + 14 - MulDiv(scrollY, 9600, dpi * textScale), pwW, 34);
        putScrollable(PubConnectBtn, btnX, c2Top + 14, btnW, 34);
        int pasteY = c2Top + 14 + 34 + 8 + (pubViewerError.empty() ? 0 : 20);
        putScrollable(PubPasteBtn, btnX, pasteY, btnW, 28);

        int c3TitleY = c2Top + c2H + 16;
        putScrollable(PubRefreshBtn, width - 20 - 68, c3TitleY - 2, 68, 22);
        int c3Top = c3TitleY + 24;
        int c3H = !pubRemoveId.empty() ? 56 : pubPeers.empty() ? 52 : int(pubPeers.size()) * 52;
        pubDevicesCardRect = box(20, c3Top - MulDiv(scrollY, 9600, dpi * textScale), width - 40, c3H);
        if (!pubRemoveId.empty()) {
            putScrollable(PubRemoveCancelBtn, width - 36 - 68, c3Top + 14, 68, 28);
            putScrollable(PubRemoveConfirmBtn, width - 36 - 68 - 8 - 68, c3Top + 14, 68, 28);
            pubPeerConnectRects.clear();
            pubPeerRemoveRects.clear();
        } else {
            putScrollable(PubRemoveConfirmBtn, 0, 0, 0, 0);
            putScrollable(PubRemoveCancelBtn, 0, 0, 0, 0);
            pubPeerConnectRects.resize(pubPeers.size());
            pubPeerRemoveRects.resize(pubPeers.size());
            for (size_t i = 0; i < pubPeers.size(); ++i) {
                int ry = c3Top + int(i) * 52 + 12 - MulDiv(scrollY, 9600, dpi * textScale);
                pubPeerConnectRects[i] = box(width - 36 - 72, ry, 72, 28);
                pubPeerRemoveRects[i] = box(width - 36 - 72 - 8 - 64, ry, 64, 28);
            }
        }

        int c4TitleY = c3Top + c3H + 16;
        int c4Top = c4TitleY + 24;
        int c4H = 196;
        pubServerCardRect = box(20, c4Top - MulDiv(scrollY, 9600, dpi * textScale), width - 40, c4H);
        putScrollable(PubToggle, width - 36 - 42, c4Top + 13, 42, 24);
        pubServerUrlBoxRect = box(innerX, c4Top + 50 - MulDiv(scrollY, 9600, dpi * textScale), innerW, 30);
        pubServerKeyBoxRect = box(innerX, c4Top + 88 - MulDiv(scrollY, 9600, dpi * textScale), innerW, 30);
        putScrollable(PubInsecureTls, innerX, c4Top + 126, innerW, 22);
        putScrollable(PubServerCopyBtn, width / 2 - 146, c4Top + 154, 68, 30);
        putScrollable(PubSaveBtn, (width - 140) / 2, c4Top + 154, 140, 30);
        putScrollable(PubServerPasteBtn, width / 2 + 78, c4Top + 154, 68, 30);
        pubTotalBottomDip = c4Top + c4H + 16;
    } else {
        pubThisDeviceRect = pubConnectCardRect = pubDevicesCardRect = pubServerCardRect = RECT{};
        pubHostPwBoxRect = pubRemoteIdBoxRect = pubRemotePwBoxRect = pubServerUrlBoxRect = pubServerKeyBoxRect = RECT{};
        pubPeerConnectRects.clear();
        pubPeerRemoveRects.clear();
    }
    syncPublicEdits();

    // Fixed footer: measure checkbox widths dynamically for right alignment.
    float scaleF = float(dpi * textScale) / 9600.0f;
    int loginW = std::clamp(int(std::ceil(measureTextWidth(controls[Login].text, fmtRegular.Get()) / scaleF)) + 23, 68, 150);
    int unlockW =
        std::clamp(int(std::ceil(measureTextWidth(controls[RemoteUnlock].text, fmtRegular.Get()) / scaleF)) + 23, 68, 150);
    int gap = 16;
    int loginX = width - 20 - loginW;
    int unlockX = loginX - gap - unlockW;
    const bool footerIconMode = dialogs.updateApplyBusy || model.updateState != "idle";
    int verW = footerIconMode
        ? 26
        : std::clamp(int(std::ceil(measureTextWidth(controls[FooterVersion].text, fmtMono ? fmtMono.Get() : fmtSmall.Get()) / scaleF)) + 16,
                     48, std::max(48, unlockX - 32));
    put(FooterVersion, 20, height - 35, verW, 24);
    put(RemoteUnlock, unlockX, height - 35, unlockW, 24);
    put(Login, loginX, height - 35, loginW, 24);

    for (int id : {RemoteUnlock, DirPortPill, DirResetBtn, FooterVersion}) {
        TOOLINFOW tool{sizeof tool};
        tool.hwnd = window;
        tool.uId = id;
        if (controls[id].visible) {
            tool.rect = controls[id].rect;
            if (controls[id].scrollable) {
                RECT middle{0, px(kHeaderH), r.right, px(height - kFooterH)};
                IntersectRect(&tool.rect, &controls[id].rect, &middle);
            }
        }
        SendMessageW(tooltipHwnd, TTM_NEWTOOLRECTW, 0, LPARAM(&tool));
    }
    InvalidateRect(window, nullptr, FALSE);
}

void fonts() {
    initThemeFonts();
    if (pubEditFont) { DeleteObject(pubEditFont); pubEditFont = nullptr; }
    if (pubMonoFont) { DeleteObject(pubMonoFont); pubMonoFont = nullptr; }
    int fh = -MulDiv(13, dpi * textScale, 7200);
    pubEditFont = CreateFontW(fh, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    pubMonoFont = CreateFontW(fh, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              FIXED_PITCH | FF_MODERN, L"Consolas");
    for (HWND h : {pubHostPwHwnd, pubRemoteIdHwnd, pubRemotePwHwnd}) {
        if (h && pubMonoFont) SendMessageW(h, WM_SETFONT, WPARAM(pubMonoFont), TRUE);
    }
    for (HWND h : {pubServerUrlHwnd, pubServerKeyHwnd}) {
        if (h && pubEditFont) SendMessageW(h, WM_SETFONT, WPARAM(pubEditFont), TRUE);
    }
}

namespace {
struct RenderCache {
    bool initialized = false;
    std::string language;
    std::wstring tailscaleQrUrl;
    ShareTab shareTab = ShareTab::Tailscale;
    bool tsActive = false;
    bool dirActive = false;
    bool pubActive = false;
    bool directError = false;
    bool directEnabled = false;
    bool errHint = false;
    bool httpsReq = false;
    bool tsNotInstalled = false;
    bool tsUnexpected = false;
    bool footerIcon = false;
    std::string updateState;
    double updateProgress = 0.0;
    std::wstring footerTooltip;
    bool login = false;
    bool remoteUnlock = false;
    bool fastPoll = false;
    size_t peerCount = 0;
    bool tsAiCopied = false;
    bool dirAiCopied = false;
};
RenderCache renderCache{};
} // namespace

void resetRenderCache() {
    renderCache = {};
}

void updateTooltipText(int target, const std::wstring &tipText) {
    if (!tooltipHwnd || !window || !target)
        return;
    std::wstring copy = tipText;
    TOOLINFOW ti{sizeof ti};
    ti.hwnd = window;
    ti.uId = (UINT_PTR)target;
    ti.lpszText = copy.data();
    SendMessageW(tooltipHwnd, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
}

void render(bool forceLayout) {
    if (!window || !IsWindow(window))
        return;

    auto &c = renderCache;
    bool needLayout = forceLayout || !c.initialized;
    bool needHeaderRedraw = false;

    if (!c.initialized || c.language != model.language) {
        c.language = model.language;
        appliedLanguage = model.language;
        fonts();
        set(SectionLabel, T(tv::i18n::Key::SectionShareThisPc));
        set(TsOpenConsole, T(tv::i18n::Key::TailscaleOpenConsole));
        set(TsGetTailscale, T(tv::i18n::Key::TailscaleGetTailscale));
        set(PeersTitle, T(tv::i18n::Key::SectionMyDevices));
        set(RemoteUnlock, T(tv::i18n::Key::RemoteUnlockLabel));
        set(Login, T(tv::i18n::Key::LaunchAtLoginLabel));
        set(NoInterface, T(tv::i18n::Key::DirectStatusNoInterface));
        updateTooltipText(RemoteUnlock, T(tv::i18n::Key::RemoteUnlockTooltip));
        updateTooltipText(DirPortPill, T(tv::i18n::Key::DirectPortTooltip));
        updateTooltipText(DirResetBtn, T(tv::i18n::Key::DirectRotateTooltip));
        needLayout = true;
    }

    const bool urlChanged = !c.initialized || c.tailscaleQrUrl != model.url;
    if (urlChanged) {
        if (c.initialized && tsCopied) {
            tsCopied = false;
            KillTimer(window, 2);
        }
        c.tailscaleQrUrl = model.url;
        qr.reset();
        if (!model.url.empty())
            qr = QrCode::encodeText(utf8(model.url).c_str());
        invalidateControl(QR);
        needLayout = true;
    }

    set(HostLabel, model.name.empty() ? T(tv::i18n::Key::ThisPc) : model.name);
    std::wstring hintText;
    if (!hasFetched)
        hintText = T(tv::i18n::Key::HintStartingHost);
    else if (!model.reachable)
        hintText = T(tv::i18n::Key::HintWaitingHost);
    else if (!model.url.empty() && !model.displays)
        hintText = T(tv::i18n::Key::HintConnectDisplay);
    else if (!model.url.empty())
        hintText = T(tv::i18n::Key::HintScanOrCopy);
    else if (isTailscaleNotInstalled())
        hintText = T(tv::i18n::Key::TailscaleNotInstalled);
    else if (isTailscaleHttpsRequired())
        hintText = T(tv::i18n::Key::TailscaleHttpsRequired);
    else if (isTailscaleUnexpectedError())
        hintText = T(tv::i18n::Key::AiTailscaleFailed);
    else if (!model.networkError.empty())
        hintText = model.networkError;
    else
        hintText = T(tv::i18n::Key::HintConnectingTailscale);
    set(HintLabel, hintText);

    const bool nextErrHint = model.url.empty() && !model.networkError.empty();
    if (nextErrHint != c.errHint) {
        c.errHint = nextErrHint;
        invalidateControl(HintLabel);
    }

    set(Copy, T(tsCopied ? tv::i18n::Key::BtnCopied : tv::i18n::Key::BtnCopyLink));
    set(TsCopyAiBtn, T(tsAiCopied ? tv::i18n::Key::AiCopiedBtn : tv::i18n::Key::AiCopyBtn));
    if (tsAiCopied != c.tsAiCopied) {
        c.tsAiCopied = tsAiCopied;
        needLayout = true;
    }

    const bool showTs = (shareTab == ShareTab::Tailscale);
    const bool httpsReq = isTailscaleHttpsRequired();
    const bool tsUnexpected = isTailscaleUnexpectedError();
    const bool tsNotInstalled = isTailscaleNotInstalled();
    if (httpsReq != c.httpsReq || tsUnexpected != c.tsUnexpected || tsNotInstalled != c.tsNotInstalled) {
        c.httpsReq = httpsReq;
        c.tsNotInstalled = tsNotInstalled;
        c.tsUnexpected = tsUnexpected;
        needLayout = true;
    }
    showIfChanged(HostLabel, showTs);
    showIfChanged(HintLabel, showTs);
    showIfChanged(Copy, showTs && !model.url.empty());
    showIfChanged(QR, showTs && !model.url.empty() && !compact() && qr.has_value());
    enableIfChanged(Copy, !model.url.empty());
    enableIfChanged(QR, !model.url.empty());
    showIfChanged(TsOpenConsole, showTs && httpsReq);
    enableIfChanged(TsOpenConsole, showTs && httpsReq);
    showIfChanged(TsGetTailscale, showTs && tsNotInstalled);
    enableIfChanged(TsGetTailscale, showTs && tsNotInstalled);
    showIfChanged(TsCopyAiBtn, showTs && tsUnexpected);
    enableIfChanged(TsCopyAiBtn, showTs && tsUnexpected);

    const bool showDirect = (shareTab == ShareTab::Direct);
    const bool showExpanded = showDirect && model.directEnabled;
    const bool hasDirectErr = !model.directError.empty();
    set(DirectTitle, T(tv::i18n::Key::DirectCardTitle));
    set(DirPortPill, L":" + std::to_wstring(model.directPort));
    std::wstring sub = hasDirectErr        ? T(tv::i18n::Key::AiDirectFailed)
                     : model.directEnabled ? T(tv::i18n::Key::DirectSubtitleActive)
                                           : T(tv::i18n::Key::DirectSubtitleInactive);
    set(DirectSubtitle, sub);
    set(DirCopyAiBtn, T(dirAiCopied ? tv::i18n::Key::AiCopiedBtn : tv::i18n::Key::AiCopyBtn));
    set(DirCopyBtn, T(directCopied ? tv::i18n::Key::BtnCopied : tv::i18n::Key::BtnCopyLink));
    if (dirAiCopied != c.dirAiCopied) {
        c.dirAiCopied = dirAiCopied;
        needLayout = true;
    }
    if (hasDirectErr != c.directError) {
        c.directError = hasDirectErr;
        invalidateControl(DirectSubtitle);
        needLayout = true;
    }

    if (!model.directAddresses.empty()) {
        directAddrIndex = std::clamp(directAddrIndex, 0, int(model.directAddresses.size()) - 1);
        set(DirAddrCombo, model.directAddresses[directAddrIndex].label);
    } else {
        set(DirAddrCombo, L"");
    }

    auto share = model.directEnabled ? currentDirectShareUrl() : L"";
    auto qrUrl = model.directEnabled ? currentDirectQrUrl() : L"";
    if (directQrText != qrUrl) {
        directQrText = qrUrl;
        directQr.reset();
        if (!qrUrl.empty())
            directQr = QrCode::encodeText(utf8(qrUrl).c_str());
        invalidateControl(DirQrBtn);
    }

    showIfChanged(DirectTitle, showDirect);
    showIfChanged(DirectSubtitle, showDirect);
    showIfChanged(DirToggle, showDirect);
    showIfChanged(DirCopyAiBtn, showDirect && hasDirectErr);
    showIfChanged(DirPortPill, showDirect);
    showIfChanged(DirAddrCombo, showExpanded && !model.directAddresses.empty());
    showIfChanged(NoInterface, showExpanded && model.directAddresses.empty());
    showIfChanged(DirCopyBtn, showExpanded);
    showIfChanged(DirResetBtn, showExpanded);
    showIfChanged(DirQrBtn, showExpanded && directQr.has_value());

    enableIfChanged(DirToggle, model.reachable);
    enableIfChanged(DirCopyAiBtn, showDirect && hasDirectErr);
    enableIfChanged(DirPortPill, model.reachable);
    enableIfChanged(DirCopyBtn, showExpanded && !share.empty());
    enableIfChanged(DirResetBtn, showExpanded && model.reachable);
    enableIfChanged(DirQrBtn, showExpanded && directQr.has_value());

    if (model.directEnabled != c.directEnabled) {
        c.directEnabled = model.directEnabled;
        invalidateControl(DirToggle);
    }

    if (shareTab == ShareTab::Public) {
        if (!pubHostPwFocused) {
            std::wstring nextPw = tv::i18n::toWide(model.publicEffectivePassword);
            if (nextPw != pubHostPw) {
                pubHostPw = nextPw;
                if (pubHostPwHwnd) SetWindowTextW(pubHostPwHwnd, pubHostPw.c_str());
            }
        }
        pubHostError = model.publicError;
        if (!pubServerDirty) {
            std::wstring nextUrl = tv::i18n::toWide(model.publicServerUrl);
            std::wstring nextKey = tv::i18n::toWide(model.publicServerKey);
            if (nextUrl != pubServerUrl) {
                pubServerUrl = nextUrl;
                if (pubServerUrlHwnd) SetWindowTextW(pubServerUrlHwnd, pubServerUrl.c_str());
            }
            if (nextKey != pubServerKey) {
                pubServerKey = nextKey;
                if (pubServerKeyHwnd) SetWindowTextW(pubServerKeyHwnd, pubServerKey.c_str());
            }
            pubInsecureTls = model.publicInsecureTls;
        }
    }

    const bool showPub = (shareTab == ShareTab::Public);
    showIfChanged(PubHostActionBtn, showPub);
    showIfChanged(PubConnectBtn, showPub);
    showIfChanged(PubPasteBtn, showPub);
    showIfChanged(PubRefreshBtn, showPub);
    showIfChanged(PubToggle, showPub);
    showIfChanged(PubInsecureTls, showPub);
    showIfChanged(PubSaveBtn, showPub);
    showIfChanged(PubServerCopyBtn, showPub);
    showIfChanged(PubServerPasteBtn, showPub);
    showIfChanged(PubRemoveConfirmBtn, showPub && !pubRemoveId.empty());
    showIfChanged(PubRemoveCancelBtn, showPub && !pubRemoveId.empty());

    enableIfChanged(PubHostActionBtn, showPub && !pubBusy);
    enableIfChanged(PubConnectBtn, showPub && !pubBusy);
    enableIfChanged(PubPasteBtn, showPub && !pubBusy);
    enableIfChanged(PubRefreshBtn, showPub && !pubPeersLoading);
    enableIfChanged(PubToggle, showPub && !pubBusy);
    enableIfChanged(PubInsecureTls, showPub && !pubBusy);
    enableIfChanged(PubSaveBtn, showPub && !pubBusy);
    enableIfChanged(PubServerCopyBtn, showPub && !pubBusy);
    enableIfChanged(PubServerPasteBtn, showPub && !pubBusy);
    enableIfChanged(PubRemoveConfirmBtn, showPub && !pubRemoveId.empty());
    enableIfChanged(PubRemoveCancelBtn, showPub && !pubRemoveId.empty());

    const bool tsActive = !model.url.empty() && model.networkError.empty();
    const bool dirActive = model.directEnabled && model.directError.empty();
    const bool pubActive = model.publicEnabled && model.publicStatus == "connected";
    if (!c.initialized || shareTab != c.shareTab || tsActive != c.tsActive)
        invalidateControl(TabTailscale);
    if (!c.initialized || shareTab != c.shareTab || dirActive != c.dirActive)
        invalidateControl(TabDirect);
    if (!c.initialized || shareTab != c.shareTab || pubActive != c.pubActive)
        invalidateControl(TabPublic);
    if (shareTab != c.shareTab)
        needLayout = true;
    c.shareTab = shareTab;
    c.tsActive = tsActive;
    c.dirActive = dirActive;
    c.pubActive = pubActive;

    const bool online = tsActive || dirActive || pubActive;
    const std::wstring nextState = !hasFetched         ? T(tv::i18n::Key::StatusStarting)
                                   : !online           ? T(tv::i18n::Key::StatusOffline)
                                   : !model.displays   ? T(tv::i18n::Key::StatusNoDisplay)
                                   : model.connections ? tv::i18n::format(T(tv::i18n::Key::StatusConnectedFmt), L"{n}",
                                                                          std::to_wstring(model.connections))
                                                       : T(tv::i18n::Key::StatusReady);
    if (controls[StatusLabel].text != nextState) {
        set(StatusLabel, nextState);
        needLayout = true;
        needHeaderRedraw = true;
    }

    if (controls.size() != FirstPeer + peers.size())
        controls.resize(FirstPeer + peers.size());
    showIfChanged(SectionLabel, !showPub);
    showIfChanged(PeersTitle, !showPub);
    for (size_t i = 0; i < peers.size(); ++i)
        showIfChanged(FirstPeer + int(i), !showPub);
    const bool emptyVisible = !showPub && peers.empty();
    const std::wstring emptyText = (!hasFetched && discovering)
        ? T(tv::i18n::Key::DevicesLooking)
        : T(stalePeers ? tv::i18n::Key::DevicesLoadFailed : tv::i18n::Key::DevicesEmpty);
    if (controls[EmptyLabel].visible != emptyVisible) {
        controls[EmptyLabel].visible = emptyVisible;
        needLayout = true;
    }
    set(EmptyLabel, emptyText);
    if (c.peerCount != peers.size()) {
        c.peerCount = peers.size();
        fitWindowHeight();
        needLayout = true;
    }

    set(FooterVersion, L"v" + tv::i18n::toWide(tv::updater::currentVersion()));
    const bool nextFooterIcon = dialogs.updateApplyBusy || model.updateState != "idle";
    if (!c.initialized || nextFooterIcon != c.footerIcon) {
        c.footerIcon = nextFooterIcon;
        c.updateState = model.updateState;
        c.updateProgress = model.updateProgress;
        needLayout = true;
    } else if (model.updateState != c.updateState || std::fabs(model.updateProgress - c.updateProgress) >= 0.005) {
        c.updateState = model.updateState;
        c.updateProgress = model.updateProgress;
        invalidateControl(FooterVersion);
    }

    if (model.updateState == "verifying" || model.updateState == "installing") {
        SetTimer(window, 8, 30, nullptr);
    } else {
        KillTimer(window, 8);
    }

    std::wstring footerTip;
    if (model.updateState == "available" || model.updateState == "error") {
        std::wstring ver = tv::i18n::toWide(model.updateAvailable.empty() && dialogs.activeUpdateInfo
                                                ? dialogs.activeUpdateInfo->version
                                                : model.updateAvailable);
        footerTip = T(tv::i18n::Key::UpdateAvailableTitle);
        if (!ver.empty()) footerTip += L" (v" + ver + L")";
    } else if (model.updateState == "downloading") {
        footerTip = T(tv::i18n::Key::UpdateDownloading);
    } else if (model.updateState == "verifying") {
        footerTip = T(tv::i18n::Key::UpdateVerifying);
    } else if (model.updateState == "installing") {
        footerTip = T(tv::i18n::Key::UpdateInstalling);
    } else {
        footerTip = T(tv::i18n::Key::UpdateCheckMenu);
    }
    if (!c.initialized || footerTip != c.footerTooltip) {
        c.footerTooltip = footerTip;
        updateTooltipText(FooterVersion, footerTip);
    }

    enableIfChanged(Login, model.reachable && !settingsBusy);
    enableIfChanged(RemoteUnlock, !serviceBusy);
    if (!c.initialized || model.login != c.login) {
        c.login = model.login;
        invalidateControl(Login);
    }
    if (!c.initialized || model.remoteUnlock != c.remoteUnlock) {
        c.remoteUnlock = model.remoteUnlock;
        invalidateControl(RemoteUnlock);
    }

    const bool wantFastPoll = model.reachable && model.url.empty() && model.networkError.empty();
    if (wantFastPoll != c.fastPoll) {
        c.fastPoll = wantFastPoll;
        SetTimer(window, 1, c.fastPoll ? 300 : 2000, nullptr);
    }

    c.initialized = true;
    startCardAnimation();
    if (needLayout)
        layout();
    if (needHeaderRedraw) {
        RECT hdr{0, 0, px(width), px(kHeaderH)};
        RedrawWindow(window, &hdr, nullptr, RDW_INVALIDATE);
    }
}

void apply(Snapshot next) {
    if (directToggleInFlight || desiredDirectEnabled.has_value()) {
        next.directEnabled = desiredDirectEnabled.value_or(model.directEnabled);
    }
    const bool tsWentOffline = !model.url.empty() && next.url.empty();
    const bool tsCameOnline = model.url.empty() && !next.url.empty();
    if (next.reachable) {
        if (next.updateState == "idle" && !dialogs.updateApplyBusy) {
            dialogs.activeUpdateInfo.reset();
        }
        if (dialogs.updateApplyBusy && next.updateState == "idle") {
            next.updateState = model.updateState;
            next.updateProgress = model.updateProgress;
            next.updateAvailable = model.updateAvailable;
            next.updateNotes = model.updateNotes;
            next.updateCurrent = model.updateCurrent;
        }
        if (!next.updateAvailable.empty()) {
            dialogs.activeUpdateCurrentVer = next.updateCurrent.empty() ? tv::updater::currentVersion() : next.updateCurrent;
        }
    } else if (dialogs.activeUpdateInfo && next.updateState == "idle" && !dialogs.updateApplyBusy) {
        next.updateState = "available";
        next.updateAvailable = dialogs.activeUpdateInfo->version;
        next.updateNotes = dialogs.activeUpdateInfo->notes;
        next.updateCurrent = dialogs.activeUpdateCurrentVer;
    }
    hasFetched = true;
    model = std::move(next);
    render();
    if (tsWentOffline || tsCameOnline)
        beginDiscovery();
    if (model.writeFailed)
        MessageBoxW(window, T(tv::i18n::Key::ErrUpdateLogin).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                    MB_ICONWARNING);
}

} // namespace panel_ui
