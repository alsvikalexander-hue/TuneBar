// TIDAL oppgir låt, cover, av/på, neste, forrige og spoling til Windows (se spotify.h). Shuffle, gjenta og kø finnes bare i
// TIDAL-vinduet, og leses og trykkes med Windows' tilgjengelighetsfunksjon (UI Automation). Klassenavnene er like på alle språk.
#pragma once
#include <uiautomation.h>

struct TidalState { bool ok = false, pressed = false; int shuffle = -1, repeat = -1; vector<QItem> rows, lists; };
enum { T_READ, T_SHUFFLE, T_REPEAT, T_PLAY, T_LISTS, T_LIST }; // T_LISTS leser spillelistene i sidefeltet, T_LIST starter en av dem (name = adressen)
struct TidalCmd { int id = T_READ; wstring name, artist; };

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
static bool pressEl(IUIAutomationElement* e) {
    IUIAutomationTogglePattern* t = nullptr; IUIAutomationInvokePattern* i = nullptr; bool ok = false;
    if (SUCCEEDED(e->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(&t))) && t) ok = SUCCEEDED(t->Toggle());
    else if (SUCCEEDED(e->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&i))) && i) ok = SUCCEEDED(i->Invoke());
    release(t); release(i); return ok;
}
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
            QItem q; q.uri = href(e); if (q.uri.find(L"/playlist/") == wstring::npos && q.uri.find(L"/mix/") == wstring::npos) return;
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
            if (c.find(L"_titleLink") != wstring::npos) { QItem q; q.name = name(e); r.rows.push_back(q); plays.push_back(play); play = nullptr; }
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
