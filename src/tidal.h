// TIDAL oppgir låt, cover, av/på, neste, forrige og spoling til Windows (se spotify.h). Shuffle, gjenta og kø finnes bare i
// TIDAL-vinduet, og leses og trykkes med Windows' tilgjengelighetsfunksjon (UI Automation). Klassenavnene er like på alle språk.
#pragma once
#include <uiautomation.h>
#include <atomic>
static bool qquit = false; // programmet avsluttes

struct TidalState { bool ok = false, pressed = false; int shuffle = -1, repeat = -1; vector<QItem> rows, lists; };
enum { T_READ, T_SHUFFLE, T_REPEAT, T_PLAY, T_LISTS, T_LIST, T_SONG, T_MORE, T_OPEN }; // T_LISTS leser spillelistene i sidefeltet, T_LIST starter en av dem (name = adressen)
// T_SONG spiller sang nr. n i spillelisten (artist = tittelen), T_MORE leser sangene etter nr. n, T_OPEN gjør siden klar
static std::atomic<bool> hurry{ false }; // en sang venter på å bli startet: avbryt lesing
struct TidalCmd { int id = T_READ; wstring name, artist; int n = 0; };

static HWND tidalWindow() {
    HWND found = nullptr;
    EnumWindows([](HWND h, LPARAM p) -> BOOL {
        wchar_t c[64], b[1024]; DWORD pid = 0, k = 1024; if (!IsWindowVisible(h) || !GetWindowTextLengthW(h) || !GetClassNameW(h, c, 64) || wcsncmp(c, L"Chrome_WidgetWin", 16)) return TRUE;
        GetWindowThreadProcessId(h, &pid); HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid); bool me = ph && QueryFullProcessImageNameW(ph, 0, b, &k) && !_wcsicmp(PathFindFileNameW(b), L"TIDAL.exe"); if (ph) CloseHandle(ph);
        if (me) *(HWND*)p = h; return !me;
    }, (LPARAM)&found);
    return found;
}
static wstring bstr(BSTR b) { wstring s = b ? wstring(b, SysStringLen(b)) : L""; SysFreeString(b); return s; }
#ifdef TUNEBAR_TEST
static void VLOG(const std::string& s) { FILE* f = _wfopen((dir + L"vakt.txt").c_str(), L"a"); if (f) { fprintf(f, "%u %s\n", (unsigned)GetTickCount(), s.c_str()); fclose(f); } }
#else
#define VLOG(x) ((void)0)
#endif
static std::atomic<int> quiet{ 0 }; static std::atomic<bool> ghost{ false }; // et trykk i TIDAL er i gang: listen i TuneBar skal ikke lukkes av at fokus flyttes
static bool pressNow(IUIAutomationElement* e) {
    IUIAutomationTogglePattern* t = nullptr; IUIAutomationInvokePattern* i = nullptr; bool ok = false;
    if (SUCCEEDED(e->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(&t))) && t) ok = SUCCEEDED(t->Toggle());
    else if (SUCCEEDED(e->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&i))) && i) ok = SUCCEEDED(i->Invoke());
    release(t); release(i); return ok;
}
// Windows henter TIDAL fram når noe trykkes eller rulles der. Vinduet legges derfor tilbake der det lå, og fokus går tilbake dit det var.
static void keepBack() {
    HWND h = tidalWindow(), was = GetForegroundWindow(), over = h; if (!h) return;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid); auto tidal = [&](HWND f) { DWORD q = 0; return f && GetWindowThreadProcessId(f, &q) && q == pid; }; // fokus kan havne på et indre vindu
    if (tidal(was)) return;
    while ((over = GetWindow(over, GW_HWNDPREV)) && (!IsWindowVisible(over) || GetWindowLongPtrW(over, GWL_EXSTYLE) & WS_EX_TOPMOST)) {}
    struct Guard { HWND h, was, over; DWORD pid; bool mini; }; auto* g = new Guard{ h, was, over, pid, (bool)IsIconic(h) }; quiet++; LockSetForegroundWindow(LSFW_LOCK);
    auto watch = [](void* p) -> DWORD { // passer på en liten stund, uten å holde igjen neste steg
        auto* g = (Guard*)p;
        for (int k = 0, left = 150; k < left; k++, Sleep(10)) { // TIDAL kan bruke tid på å komme fram når PC-en er treg
            DWORD q = 0; HWND f = GetForegroundWindow(); if (!f || !GetWindowThreadProcessId(f, &q) || q != g->pid) continue;
            LockSetForegroundWindow(LSFW_UNLOCK); left = std::max(left, k + 40);
            VLOG("TIDAL fram, mini " + std::to_string(g->mini) + " k " + std::to_string(k));
            if (!ghost && !g->mini && g->over) SetWindowPos(g->h, g->over, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
            bool ok = g->was && SetForegroundWindow(g->was); VLOG("tilbake " + std::to_string(ok) + " naa rett " + std::to_string(GetForegroundWindow() == g->was)); (void)ok;
            if (!ghost && g->mini) { Sleep(30); ShowWindowAsync(g->h, SW_SHOWMINNOACTIVE); } // først når fokus er gitt tilbake, ellers henter Windows fram et annet vindu
        }
        if (quiet == 1) LockSetForegroundWindow(LSFW_UNLOCK);
        quiet--; delete g; return 0;
    };
    HANDLE t = CreateThread(nullptr, 0, watch, g, 0, nullptr); if (t) CloseHandle(t); else watch(g);
}
static bool pressEl(IUIAutomationElement* e) { keepBack(); VLOG("trykk"); bool ok = pressNow(e); VLOG("trykket " + std::to_string(ok)); return ok; }
static TidalState tidalPass(IUIAutomation* ui, HWND h, const TidalCmd& cmd) {
    TidalState r; IUIAutomationElement* root = nullptr; IUIAutomationCacheRequest* cr = nullptr; IUIAutomationCondition* any = nullptr; IUIAutomationElementArray *all = nullptr, *sub = nullptr;
    if (SUCCEEDED(ui->ElementFromHandle(h, &root)) && root && SUCCEEDED(ui->CreateCacheRequest(&cr)) && SUCCEEDED(ui->CreateTrueCondition(&any))) {
        for (int p : { UIA_ClassNamePropertyId, UIA_NamePropertyId, UIA_ControlTypePropertyId, UIA_ToggleToggleStatePropertyId, UIA_ValueValuePropertyId }) cr->AddProperty(p);
        auto cls = [](IUIAutomationElement* e) { BSTR b = nullptr; e->get_CachedClassName(&b); return bstr(b); };
        auto name = [](IUIAutomationElement* e) { BSTR b = nullptr; e->get_CachedName(&b); return bstr(b); };
        IUIAutomationCacheRequest* raw = nullptr; IUIAutomationCondition* rawAll = nullptr; bool lists = cmd.id == T_LISTS || cmd.id == T_LIST; // navn og antall ligger som ren tekst, som bare finnes i råvisningen
        if (lists && SUCCEEDED(cr->Clone(&raw)) && SUCCEEDED(ui->get_RawViewCondition(&rawAll))) raw->put_TreeFilter(rawAll);
        auto href = [](IUIAutomationElement* e) { VARIANT v; VariantInit(&v); wstring s; if (SUCCEEDED(e->GetCachedPropertyValue(UIA_ValueValuePropertyId, &v)) && v.vt == VT_BSTR && v.bstrVal) s = v.bstrVal; VariantClear(&v); return s; };
        auto readList = [&](IUIAutomationElement* e) {
            QItem q; q.uri = href(e); if (q.uri.find(L"/playlist/") == wstring::npos && q.uri.find(L"/mix/") == wstring::npos) return; if (cmd.id == T_LIST && q.uri != cmd.name) return; // bare den som skal startes
            IUIAutomationElementArray* in = nullptr; int m = 0; if (SUCCEEDED(e->FindAllBuildCache(TreeScope_Descendants, any, raw ? raw : cr, &in)) && in) in->get_Length(&m);
            for (int j = 0; j < m; j++) {
                IUIAutomationElement* x = nullptr; if (FAILED(in->GetElement(j, &x)) || !x) continue; CONTROLTYPEID ct = 0; x->get_CachedControlType(&ct);
                if (ct == UIA_TextControlTypeId) { if (q.name.empty()) q.name = name(x); else if (q.artist.empty()) q.artist = name(x); }
                else if (ct == UIA_ButtonControlTypeId && cmd.id == T_LIST && !r.pressed && q.uri == cmd.name && cls(x).find(L"_playButton") != wstring::npos) r.pressed = pressEl(x);
                x->Release();
            }
            release(in); if (!q.name.empty()) r.lists.push_back(q);
        };
        auto on = [](IUIAutomationElement* e) { VARIANT v; VariantInit(&v); bool x = SUCCEEDED(e->GetCachedPropertyValue(UIA_ToggleToggleStatePropertyId, &v)) && v.vt == VT_I4 && v.lVal != ToggleState_Off; VariantClear(&v); return x; };
        int n = 0; if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, any, cr, &all)) && all) all->get_Length(&n);
        for (int i = 0; i < n; i++) {
            IUIAutomationElement* e = nullptr; if (FAILED(all->GetElement(i, &e)) || !e) continue; wstring c = cls(e);
            if (c.find(L"_shuffleButton") != wstring::npos) { r.ok = true; r.shuffle = on(e); if (cmd.id == T_SHUFFLE) r.pressed = pressEl(e); }
            else if (c.find(L"_repeatButton") != wstring::npos) { r.repeat = !on(e) ? 0 : lower(name(e)).find(L"one") != wstring::npos ? 2 : 1; if (cmd.id == T_REPEAT) r.pressed = pressEl(e); }
            else if (lists && c.find(L"_contentItem_") != wstring::npos) readList(e);
            else if (!sub && c.find(L"_playQueueItems") != wstring::npos) e->FindAllBuildCache(TreeScope_Descendants, any, cr, &sub);
            e->Release();
        }
        n = 0; if (sub) sub->get_Length(&n);
        IUIAutomationElement* play = nullptr; vector<IUIAutomationElement*> plays;
        for (int i = 0; i < n; i++) { // hver rad: [spill-knapp], tittel-lenke, én eller flere artist-lenker
            IUIAutomationElement* e = nullptr; if (FAILED(sub->GetElement(i, &e)) || !e) continue; wstring c = cls(e); CONTROLTYPEID ct = 0; e->get_CachedControlType(&ct);
            if (ct == UIA_ButtonControlTypeId && c.find(L"_iconButton") != wstring::npos) { release(play); play = e; continue; }
            if (c.find(L"_titleLink") != wstring::npos) { QItem q; q.name = name(e); q.img = href(e); r.rows.push_back(q); plays.push_back(play); play = nullptr; }
            else if (ct == UIA_HyperlinkControlTypeId && c.find(L"_item_") != wstring::npos && !r.rows.empty()) r.rows.back().artist += (r.rows.back().artist.empty() ? L"" : L", ") + name(e);
            e->Release();
        }
        if (cmd.id == T_PLAY) for (size_t i = 0; i < r.rows.size() && !r.pressed; i++) if (plays[i] && r.rows[i].name == cmd.name && r.rows[i].artist == cmd.artist) r.pressed = pressEl(plays[i]);
        for (auto* p : plays) if (p) p->Release();
        release(play); release(rawAll); release(raw);
    }
    release(sub); release(all); release(any); release(cr); release(root); return r;
}
static TidalState tidalRun(const TidalCmd& cmd) {
    static IUIAutomation* ui = nullptr; static int shuffle = -1, repeat = -1; TidalState r;
    if (!ui && FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ui)))) return r;
    HWND h = tidalWindow(); if (!h) return r;
    for (int k = 0; k < 4; k++) { r = tidalPass(ui, h, cmd); if (r.ok) break; Sleep(600); } // TIDAL gjør innholdet lesbart først når noen spør
    if (!r.ok) return r;
    bool pressed = r.pressed, mini = IsIconic(h);
    if (!mini || shuffle < 0) { shuffle = r.shuffle; repeat = r.repeat; } // minimert vindu tar imot trykk, men viser gammel stilling
    if (pressed && cmd.id == T_SHUFFLE) shuffle = !shuffle;
    if (pressed && cmd.id == T_REPEAT) repeat = (repeat + 1) % 3;
    r.shuffle = shuffle; r.repeat = repeat; if (mini) r.rows.clear();
    return r;
}

// ---- Sangene på spillelistesiden i TIDAL-vinduet. Siden tegner bare radene rundt det som vises, så den må rulles.
struct TidalRow { int n = 0; wstring title, artist, img; IUIAutomationElement *row = nullptr, *play = nullptr; };
struct TidalPage { wstring url; IUIAutomationElement *main = nullptr, *link = nullptr, *doc = nullptr; vector<TidalRow> rows; void clear() { release(main); release(doc); release(link); for (auto& r : rows) { release(r.row); release(r.play); } rows.clear(); url.clear(); } };
static void readPage(IUIAutomation* ui, HWND h, const wstring& want, TidalPage& p, bool part = false) { // part = bare sanglisten, som går raskere
    IUIAutomationElement* root = nullptr; wstring url; IUIAutomationElement* doc = nullptr; if (part && p.main) { root = p.main; root->AddRef(); url = p.url; std::swap(doc, p.doc); }
    p.clear(); if (root) { p.main = root; root->AddRef(); p.url = url; p.doc = doc; } IUIAutomationCacheRequest* cr = nullptr; IUIAutomationCondition* any = nullptr; IUIAutomationElementArray* all = nullptr; int n = 0;
    if ((root || SUCCEEDED(ui->ElementFromHandle(h, &root))) && root && SUCCEEDED(ui->CreateCacheRequest(&cr)) && SUCCEEDED(ui->CreateTrueCondition(&any))) {
        for (int k : { UIA_ClassNamePropertyId, UIA_NamePropertyId, UIA_ControlTypePropertyId, UIA_ValueValuePropertyId }) cr->AddProperty(k);
        if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, any, cr, &all)) && all) all->get_Length(&n);
        bool in = false; auto trim = [](wstring s) { while (!s.empty() && iswspace(s.back())) s.pop_back(); return s; };
        for (int i = 0; i < n; i++) {
            IUIAutomationElement* e = nullptr; if (FAILED(all->GetElement(i, &e)) || !e) continue;
            BSTR b = nullptr; e->get_CachedClassName(&b); wstring c = bstr(b); b = nullptr; e->get_CachedName(&b); wstring nm = bstr(b); CONTROLTYPEID ct = 0; e->get_CachedControlType(&ct);
            auto val = [&] { VARIANT v; VariantInit(&v); wstring s; if (SUCCEEDED(e->GetCachedPropertyValue(UIA_ValueValuePropertyId, &v)) && v.vt == VT_BSTR && v.bstrVal) s = v.bstrVal; VariantClear(&v); return s; };
            auto keep = [&](IUIAutomationElement*& to) { if (!to) { to = e; e->AddRef(); } };
            if (ct == UIA_DocumentControlTypeId) { wstring u = val(); if (u.find(L"tidal.com/") != wstring::npos) { p.url = u; keep(p.doc); } }
            else if (c.compare(0, 6, L"_main_") == 0) keep(p.main);
            else if (c.find(L"_contentItem_") != wstring::npos) { if (val() == want) keep(p.link); }
            else if (c.find(L"_tableRow_") != wstring::npos) { p.rows.push_back({}); in = true; keep(p.rows.back().row); }
            else if (ct == UIA_TableControlTypeId || c.find(L"_playQueue") != wstring::npos) in = false;
            else if (in) {
                auto& r = p.rows.back();
                if (c.find(L"_indexColumn") != wstring::npos) r.n = _wtoi(nm.c_str());
                else if (c.find(L"_titleColumn") != wstring::npos) r.title = trim(nm);
                else if (c.find(L"_playButton") != wstring::npos) keep(r.play);
                else if (ct == UIA_HyperlinkControlTypeId) { wstring u = val(); if (u.find(L"/artist/") != wstring::npos) r.artist += (r.artist.empty() ? L"" : L", ") + trim(nm); else if (u.find(L"/track/") != wstring::npos) r.img = u; }
            }
            e->Release();
        }
        std::erase_if(p.rows, [](TidalRow& r) { if (r.n > 0 && !r.title.empty()) return false; release(r.row); release(r.play); return true; });
    }
    release(all); release(any); release(cr); release(root);
}
static bool sameTitle(const wstring& a, const wstring& b) { wstring x = lower(a), y = lower(b); return !x.empty() && !y.empty() && (!x.compare(0, y.size(), y) || !y.compare(0, x.size(), x)); }
// TIDAL tegner ikke nye sanger når vinduet er minimert eller helt dekket. Mens TuneBar blar, ligger det derfor øverst, men gjennomsiktig og
// uten å ta imot museklikk. Etterpå settes alt tilbake.
struct Ghost {
    HWND h, over = nullptr; bool on = false, mini = false; LONG_PTR ex = 0;
    Ghost(HWND w) : h(w) {}
    ~Ghost() { end(); }
    static bool front(HWND h) { DWORD a = 0, b = 0; GetWindowThreadProcessId(GetForegroundWindow(), &a); GetWindowThreadProcessId(h, &b); return a == b; }
    void start() {
        ex = GetWindowLongPtrW(h, GWL_EXSTYLE); if (on || ex & WS_EX_LAYERED || front(h)) return; // brukeren ser på TIDAL: da tegner den
        mini = IsIconic(h); over = h; while ((over = GetWindow(over, GW_HWNDPREV)) && (!IsWindowVisible(over) || GetWindowLongPtrW(over, GWL_EXSTYLE) & WS_EX_TOPMOST)) {}
        on = ghost = true; quiet++; SetWindowLongPtrW(h, GWL_EXSTYLE, ex | WS_EX_LAYERED | WS_EX_TRANSPARENT); SetLayeredWindowAttributes(h, 0, 1, LWA_ALPHA);
        if (mini) ShowWindow(h, SW_SHOWNOACTIVATE);
        SetWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); VLOG("usynlig");
    }
    void end() {
        if (!on) return;
        for (int k = 0; k < 30 && front(h); k++) Sleep(10); // vakten gir fokus tilbake først
        if (mini) ShowWindow(h, SW_SHOWMINNOACTIVE); else if (over) SetWindowPos(h, over, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        on = ghost = false; restore(h, ex); quiet--; VLOG("satt tilbake");
    }
    static void restore(HWND h, LONG_PTR ex) { SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA); SetWindowLongPtrW(h, GWL_EXSTYLE, ex & ~(LONG_PTR)(WS_EX_LAYERED | WS_EX_TRANSPARENT)); }
    static void repair() { // hvis TuneBar ble avbrutt midt i
        HWND h = tidalWindow(); BYTE a = 255; DWORD f = 0; COLORREF c = 0; LONG_PTR ex = h ? GetWindowLongPtrW(h, GWL_EXSTYLE) : 0;
        if (ex & WS_EX_LAYERED && GetLayeredWindowAttributes(h, &c, &a, &f) && f & LWA_ALPHA && a == 1) restore(h, ex);
    }
};
static bool tidalSongs(const TidalCmd& cmd, vector<QItem>& out) {
    static IUIAutomation* ui = nullptr; if (!ui && FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ui)))) return false;
    HWND h = tidalWindow(); if (!h) return false;
    size_t cut = cmd.name.rfind(L'/'); wstring id = cut == wstring::npos ? cmd.name : cmd.name.substr(cut + 1); if (id.empty()) return false;
    Ghost gh(h);
    TidalPage p; bool pressed = false, ok = false, ready = false; double end = now() + 9, again = 0, limit = now() + 25; static IUIAutomationElement *kMain = nullptr, *kDoc = nullptr; static HWND kWin = nullptr; // siden fra forrige gang
    if (kMain && kDoc && kWin == h) {
        VARIANT v; VariantInit(&v); if (SUCCEEDED(kDoc->GetCurrentPropertyValue(UIA_ValueValuePropertyId, &v)) && v.vt == VT_BSTR && v.bstrVal) p.url = v.bstrVal; VariantClear(&v);
        if (p.url.find(id) != wstring::npos) { if (cmd.id == T_OPEN) return true; p.main = kMain; p.doc = kDoc; kMain = kDoc = nullptr; readPage(ui, h, cmd.name, p, true); ready = !p.rows.empty(); }
    }
    auto store = [&] { release(kMain); release(kDoc); if (p.main && p.doc && p.url.find(id) != wstring::npos) { kMain = p.main; kDoc = p.doc; kWin = h; p.main = p.doc = nullptr; } p.clear(); };
    if (!ready) gh.start();
    while (!ready) { // åpne spillelisten i TIDAL hvis den ikke er åpen
        if (qquit || now() > end) { p.clear(); return false; }
        readPage(ui, h, cmd.name, p); bool here = p.url.find(id) != wstring::npos;
        if (here && cmd.id == T_OPEN && !p.rows.empty() && p.main) { store(); return true; }
        if (hurry && cmd.id != T_SONG) { store(); return false; }
        if (here && !p.rows.empty() && p.main) { if (!pressed) break; if (cmd.id == T_SONG && std::any_of(p.rows.begin(), p.rows.end(), [&](TidalRow& r) { return r.n == cmd.n && sameTitle(r.title, cmd.artist); })) break; Sleep(300); readPage(ui, h, cmd.name, p); if (!p.rows.empty() && p.main) break; }
        if (!here && p.link && now() > again) { pressed = pressEl(p.link); again = now() + 1.8; } // et trykk kan gå tapt mens siden lastes
        Sleep(pressed ? 60 : 250);
    }
    auto roll = [&](int n, bool nudge) { // rull så rad n kommer øverst; false = kommer ikke lenger
        IUIAutomationScrollPattern* s = nullptr; if (FAILED(p.main->GetCurrentPatternAs(UIA_ScrollPatternId, IID_PPV_ARGS(&s))) || !s) return false;
        double pos = 0, view = 100; s->get_CurrentVerticalScrollPercent(&pos); s->get_CurrentVerticalViewSize(&view); RECT m{}, a{}, b{}; p.main->get_CurrentBoundingRectangle(&m); p.rows.front().row->get_CurrentBoundingRectangle(&a); p.rows.back().row->get_CurrentBoundingRectangle(&b);
        int span = p.rows.back().n - p.rows.front().n; double rowH = span > 0 ? double(b.top - a.top) / span : 0, all = view > 0 ? (m.bottom - m.top) / (view / 100) : 0, room = all - (m.bottom - m.top); bool can = rowH > 1 && room > 1 && view < 100;
        if (can) { double to = std::clamp(pos + (a.top + (n - p.rows.front().n) * rowH - m.top - rowH) / room * 100, 0., 100.); if (nudge) to = std::max(0., to - 3); keepBack(); VLOG("rull"); can = SUCCEEDED(s->SetScrollPercent(-1, to)); double at = pos; for (int k = 0; can && k < 25 && std::fabs(at - pos) < 0.01 && std::fabs(to - pos) > 0.05; k++) { Sleep(40); s->get_CurrentVerticalScrollPercent(&at); } } // et nytt rull før siden har flyttet seg, avbryter det forrige
        s->Release(); return can;
    };
    auto reach = [&](int n) { // rull til rad n er tegnet
        int stuck = 0, last = -1;
        for (;;) {
            if (qquit || now() > limit || (hurry && cmd.id != T_SONG)) return false;
            if (p.rows.empty() || !p.main) { Sleep(300); readPage(ui, h, cmd.name, p); continue; } // tegnes på nytt
            if (n >= p.rows.front().n && n <= p.rows.back().n) return true;
            if (p.rows.back().n == last) { if (++stuck > 6) return false; } else { stuck = 0; last = p.rows.back().n; }
            int a = p.rows.front().n, b = p.rows.back().n; gh.start(); roll(n, stuck % 2);
            for (int k = 0; k < 9 && !qquit && !(hurry && cmd.id != T_SONG); k++) { Sleep(160); readPage(ui, h, cmd.name, p, true); if (!p.rows.empty() && (p.rows.front().n != a || p.rows.back().n != b)) break; } // TIDAL tegner radene først når rullingen har stått stille litt
        }
    };
    if (cmd.id == T_MORE) {
        int n = cmd.n;
        while ((int)out.size() < 60 && reach(n + 1)) for (auto& r : p.rows) if (r.n == n + 1) { QItem q; q.name = r.title; q.artist = r.artist; q.img = r.img; q.raw = ++n; out.push_back(q); }
        ok = true;
    } else {
        auto press = [&] { int best = -1; for (int i = 0; i < (int)p.rows.size(); i++) if (p.rows[i].play && sameTitle(p.rows[i].title, cmd.artist) && (best < 0 || std::abs(p.rows[i].n - cmd.n) < std::abs(p.rows[best].n - cmd.n))) best = i; return best >= 0 && pressEl(p.rows[best].play); };
        ok = reach(cmd.n) && press();
        if (!ok) { for (int n = 1; reach(n) && !(ok = press()); n = p.rows.back().n + 1) {} } // annen sortering i TIDAL: let fra toppen
    }
    store(); return ok;
}
