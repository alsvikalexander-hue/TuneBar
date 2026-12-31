// Viser og styrer Spotify gjennom Windows' egne mediekontroller, uten innlogging. Køen leses i ko.h.
// Grensesnittene er skrevet av fra Windows.Media.winmd, siden mingw mangler windows.media.control.h.
#pragma once
#include <inspectable.h>
#include <asyncinfo.h>
#include <roapi.h>
#include <winstring.h>
#include <shcore.h>
#include <wincodec.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>

namespace smtc {
#define M virtual HRESULT STDMETHODCALLTYPE
template <class T> struct Async : IInspectable { M put_Completed(void*) = 0; M get_Completed(void**) = 0; M GetResults(T*) = 0; };
template <class T> struct Ref : IInspectable { M get_Value(T*) = 0; };
template <class T> struct View : IInspectable { M GetAt(UINT32, T*) = 0; M get_Size(UINT32*) = 0; };
struct StreamRef : IInspectable { M OpenReadAsync(Async<IInspectable*>**) = 0; };
struct Timeline : IInspectable { M get_StartTime(INT64*) = 0; M get_EndTime(INT64*) = 0; M get_MinSeekTime(INT64*) = 0; M get_MaxSeekTime(INT64*) = 0; M get_Position(INT64*) = 0; M get_LastUpdatedTime(INT64*) = 0; };
struct Controls : IInspectable {
    M get_Play(boolean*) = 0; M get_Pause(boolean*) = 0; M get_Stop(boolean*) = 0; M get_Record(boolean*) = 0; M get_FastForward(boolean*) = 0; M get_Rewind(boolean*) = 0;
    M get_Next(boolean*) = 0; M get_Previous(boolean*) = 0; M get_ChannelUp(boolean*) = 0; M get_ChannelDown(boolean*) = 0; M get_Toggle(boolean*) = 0;
    M get_Shuffle(boolean*) = 0; M get_Repeat(boolean*) = 0; M get_Rate(boolean*) = 0; M get_Position(boolean*) = 0;
};
struct Info : IInspectable { M get_Controls(Controls**) = 0; M get_Status(int*) = 0; M get_Type(Ref<int>**) = 0; M get_Repeat(Ref<int>**) = 0; M get_Rate(Ref<double>**) = 0; M get_Shuffle(Ref<boolean>**) = 0; };
struct Props : IInspectable {
    M get_Title(HSTRING*) = 0; M get_Subtitle(HSTRING*) = 0; M get_AlbumArtist(HSTRING*) = 0; M get_Artist(HSTRING*) = 0; M get_AlbumTitle(HSTRING*) = 0;
    M get_TrackNumber(int*) = 0; M get_Genres(IInspectable**) = 0; M get_AlbumTrackCount(int*) = 0; M get_Type(Ref<int>**) = 0; M get_Thumbnail(StreamRef**) = 0;
};
using Op = Async<boolean>;
struct Session : IInspectable {
    M get_App(HSTRING*) = 0; M GetProps(Async<Props*>**) = 0; M GetTimeline(Timeline**) = 0; M GetInfo(Info**) = 0;
    M Play(Op**) = 0; M Pause(Op**) = 0; M Stop(Op**) = 0; M Record(Op**) = 0; M FastForward(Op**) = 0; M Rewind(Op**) = 0; M Next(Op**) = 0; M Previous(Op**) = 0;
    M ChannelUp(Op**) = 0; M ChannelDown(Op**) = 0; M Toggle(Op**) = 0; M SetRepeat(int, Op**) = 0; M SetRate(double, Op**) = 0; M SetShuffle(boolean, Op**) = 0; M SetPosition(INT64, Op**) = 0;
};
struct Manager : IInspectable { M GetCurrentSession(Session**) = 0; M GetSessions(View<Session*>**) = 0; };
struct Statics : IInspectable { M RequestAsync(Async<Manager*>**) = 0; };
#undef M
static const GUID kStatics = { 0x2050c4ee, 0x11a0, 0x57de, { 0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45 } };
static const GUID kAsyncInfo = { 0x00000036, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };

template <class T> bool await_(Async<T>* op, T* out) {
    if (!op) return false;
    IAsyncInfo* ai = nullptr; bool ok = false;
    if (SUCCEEDED(op->QueryInterface(kAsyncInfo, (void**)&ai))) {
        AsyncStatus st = (AsyncStatus)0;
        for (int i = 0; i < 400 && SUCCEEDED(ai->get_Status(&st)) && (int)st == 0; i++) Sleep(5);
        ok = (int)st == 1 && SUCCEEDED(op->GetResults(out));
        ai->Release();
    }
    op->Release(); return ok;
}
static wstring str(HSTRING h) { UINT32 n; const wchar_t* p = WindowsGetStringRawBuffer(h, &n); wstring s(p, n); WindowsDeleteString(h); return s; }
}

struct Remote {
    int svc = 0, mask = 0; // 0 Spotify, 1 TIDAL; mask = hvilke som er åpne
    bool present = false, playing = false, shuffle = false, canShuffle = false, canRepeat = false, canSeek = false;
    int repeat = 0; // som cfg.repeat: 0 av, 1 alle, 2 en
    wstring title, artist; double pos = 0, len = 0, at = 0; // posisjon målt ved tidspunktet "at"
    bool newCover = false; Image cover;
};
enum { R_TOGGLE, R_PAUSE, R_NEXT, R_PREV, R_SHUFFLE, R_REPEAT, R_SEEK, R_VOLUME, R_PLAY, R_SETVOL, R_GETVOL, R_SOURCE, R_MIXFULL };
struct RemoteCmd { int id; double v; };
static std::mutex rmx; static std::condition_variable rcv; static std::deque<RemoteCmd> rcmds; static bool rquit = false, renabled = true;
static void sendRemote(int id, double v = 0) { { std::lock_guard<std::mutex> l(rmx); rcmds.push_back({ id, v }); } rcv.notify_one(); }

#if defined(TUNEBAR_TEST) && !defined(TUNEBAR_EKTE_SPOTIFY)
#ifdef TUNEBAR_EKTE_TIDAL
static const wchar_t *kApps[2] = { L"spotifytest", L"tidal" }, *kExes[2][2] = { { L"spotlyd.exe", L"-" }, { L"TIDALPlayer.exe", L"TIDAL.exe" } };
#else
static const wchar_t *kApps[2] = { L"spotifytest", L"tidtest" }, *kExes[2][2] = { { L"spotlyd.exe", L"-" }, { L"-", L"-" } };
#endif // tester skal aldri styre ekte Spotify
#else
static const wchar_t *kApps[2] = { L"spotify", L"tidal" }, *kExes[2][2] = { { L"Spotify.exe", L"-" }, { L"TIDALPlayer.exe", L"TIDAL.exe" } };
#endif
static double now();
static Image remoteCover(smtc::Props* p) {
    Image im; smtc::StreamRef* sr = nullptr; if (FAILED(p->get_Thumbnail(&sr)) || !sr) return im;
    smtc::Async<IInspectable*>* op = nullptr; IInspectable* ras = nullptr; IStream* st = nullptr;
    if (SUCCEEDED(sr->OpenReadAsync(&op)) && smtc::await_(op, &ras) && ras && SUCCEEDED(CreateStreamOverRandomAccessStream(ras, IID_PPV_ARGS(&st)))) im = decodeImage(st);
    if (!im.px.empty()) shrink(im, 640);
    release(st); release(ras); release(sr);
    return im;
}
// Volumet til Spotify eller TIDAL i Windows' lydmikser.
static void remoteVolume(int svc, int id, double val, bool silent = false) { // R_VOLUME endrer, R_SETVOL setter, R_GETVOL leser
    IMMDeviceEnumerator* en = nullptr; IMMDevice* dev = nullptr; IAudioSessionManager2* mg = nullptr; IAudioSessionEnumerator* list = nullptr; int shown = -1, n = 0;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) && SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev))
        && SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&mg)) && SUCCEEDED(mg->GetSessionEnumerator(&list)) && SUCCEEDED(list->GetCount(&n)))
        for (int i = 0; i < n; i++) {
            IAudioSessionControl* c = nullptr; IAudioSessionControl2* c2 = nullptr; ISimpleAudioVolume* v = nullptr; DWORD pid = 0;
            if (SUCCEEDED(list->GetSession(i, &c)) && SUCCEEDED(c->QueryInterface(IID_PPV_ARGS(&c2))) && SUCCEEDED(c2->GetProcessId(&pid)) && pid) {
                wchar_t b[1024]; DWORD k = 1024; HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                if (h && QueryFullProcessImageNameW(h, 0, b, &k) && (!_wcsicmp(PathFindFileNameW(b), kExes[svc][0]) || !_wcsicmp(PathFindFileNameW(b), kExes[svc][1])) && SUCCEEDED(c2->QueryInterface(IID_PPV_ARGS(&v)))) {
                    float x = 0; v->GetMasterVolume(&x); if (id != R_GETVOL) { x = std::clamp((id == R_VOLUME ? x : 0) + (float)val / 100, 0.f, 1.f); v->SetMasterVolume(x, nullptr); } shown = (int)std::lround(x * 100);
                }
                if (h) CloseHandle(h);
            }
            release(v); release(c2); release(c);
        }
    release(list); release(mg); release(dev); release(en);
    if (!silent) PostMessage(hwnd, WM_REMVOL, (WPARAM)shown, id != R_VOLUME);
}

static void remoteWorker() {
    using namespace smtc;
    RoInitialize(RO_INIT_MULTITHREADED); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    Manager* mg = nullptr; wstring lastTitle, lastArtist; double coverAgain = 0; int quick = 0, pick = 0, lastSvc = -1; bool was = false, pl[2] = {}, first = true;
    for (;;) {
        std::deque<RemoteCmd> cmds; bool on;
        {
            std::unique_lock<std::mutex> l(rmx);
            int ms = quick > 0 ? 200 : was ? 1000 : 2000; if (quick) quick--;
            rcv.wait_for(l, std::chrono::milliseconds(ms), [] { return rquit || !rcmds.empty(); });
            if (rquit) break;
            cmds.swap(rcmds); on = renabled;
        }
        if (!on) { if (was) { was = false; PostMessage(hwnd, WM_REMOTE, 0, (LPARAM) new Remote); } continue; }
        if (!mg) {
            HSTRING_HEADER hh; HSTRING cls; Statics* s = nullptr; static const wchar_t kName[] = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
            WindowsCreateStringReference(kName, ARRAYSIZE(kName) - 1, &hh, &cls);
            Async<Manager*>* op = nullptr;
            if (SUCCEEDED(RoGetActivationFactory(cls, kStatics, (void**)&s))) { if (SUCCEEDED(s->RequestAsync(&op))) await_(op, &mg); s->Release(); }
            if (!mg) continue;
        }
        Session *ss = nullptr, *two[2] = {}; View<Session*>* list = nullptr; UINT32 n = 0;
        if (FAILED(mg->GetSessions(&list)) || !list) { release(mg); continue; }
        list->get_Size(&n);
        for (UINT32 i = 0; i < n; i++) {
            Session* x = nullptr; HSTRING h = nullptr;
            if (SUCCEEDED(list->GetAt(i, &x)) && x) { wstring a = SUCCEEDED(x->get_App(&h)) ? lower(str(h)) : L""; int k = a.find(kApps[0]) != wstring::npos ? 0 : a.find(kApps[1]) != wstring::npos ? 1 : -1; if (k >= 0 && !two[k]) two[k] = x; else x->Release(); }
        }
        list->Release();
        bool np[2]; for (int k = 0; k < 2; k++) { Info* in = nullptr; int st = 0; if (two[k] && SUCCEEDED(two[k]->GetInfo(&in)) && in) { in->get_Status(&st); in->Release(); } np[k] = st == 4; }
        for (int k = 1; k >= 0; k--) if (np[k] && !pl[k]) { // den som starter, vises, og den andre settes på pause
            pick = k; Op* op = nullptr; boolean ok; if (!first && np[1 - k] && pl[1 - k] && SUCCEEDED(two[1 - k]->Pause(&op))) await_(op, &ok);
        }
        pl[0] = np[0]; pl[1] = np[1]; first = false;
        for (auto& c : cmds) if (c.id == R_SOURCE) pick = c.v != 0;
        if (!two[pick]) pick = two[1 - pick] ? 1 - pick : pick;
        ss = two[pick];
        for (size_t i = 0; i < cmds.size(); i++) {
            auto& c = cmds[i];
            if (c.id == R_SETVOL && i + 1 < cmds.size() && cmds[i + 1].id == R_SETVOL) continue; // bare siste stilling teller når slideren dras
            if (c.id == R_MIXFULL) { remoteVolume(0, R_SETVOL, 100, true); continue; }
            if (c.id == R_VOLUME || c.id == R_SETVOL || c.id == R_GETVOL) { remoteVolume(pick, c.id, c.v); continue; }
            if (!ss) continue;
            Op* op = nullptr; boolean ok; HRESULT hr = E_FAIL;
            if (c.id == R_SOURCE) { // brukeren byttet kilde: stopp den andre og spill den valgte
                if (pick != (c.v != 0)) continue; // appen ble lukket, eller et nyere bytte gjelder
                if (np[1 - pick] && two[1 - pick] && SUCCEEDED(two[1 - pick]->Pause(&op))) await_(op, &ok);
                op = nullptr; if (!np[pick] && SUCCEEDED(ss->Play(&op))) await_(op, &ok);
                quick = 4; continue;
            }
            switch (c.id) {
            case R_TOGGLE: hr = ss->Toggle(&op); break;
            case R_PLAY: hr = ss->Play(&op); break;
            case R_PAUSE: hr = ss->Pause(&op); break;
            case R_NEXT: hr = ss->Next(&op); break;
            case R_PREV: hr = ss->Previous(&op); break;
            case R_SHUFFLE: hr = ss->SetShuffle(c.v != 0, &op); break;
            case R_REPEAT: hr = ss->SetRepeat(c.v == 1 ? 2 : c.v == 2 ? 1 : 0, &op); break;
            case R_SEEK: hr = ss->SetPosition((INT64)(c.v * 1e7), &op); break;
            }
            if (SUCCEEDED(hr)) await_(op, &ok);
            quick = 4; // hent ny status raskt etter en kommando
        }
        if (two[1 - pick]) two[1 - pick]->Release();
        auto* r = new Remote; r->svc = pick; r->mask = (two[0] ? 1 : 0) | (two[1] ? 2 : 0);
        if (ss) {
            Info* in = nullptr; Timeline* tl = nullptr; Async<Props*>* pop = nullptr; Props* pr = nullptr;
            r->present = true;
            if (SUCCEEDED(ss->GetInfo(&in)) && in) {
                int st = 0; in->get_Status(&st); r->playing = st == 4;
                Ref<boolean>* sh = nullptr; if (SUCCEEDED(in->get_Shuffle(&sh)) && sh) { boolean b = 0; sh->get_Value(&b); r->shuffle = b; sh->Release(); }
                Ref<int>* rp = nullptr; if (SUCCEEDED(in->get_Repeat(&rp)) && rp) { int v = 0; rp->get_Value(&v); r->repeat = v == 2 ? 1 : v == 1 ? 2 : 0; rp->Release(); }
                Controls* co = nullptr; if (SUCCEEDED(in->get_Controls(&co)) && co) {
                    boolean b = 0; co->get_Shuffle(&b); r->canShuffle = b; b = 0; co->get_Repeat(&b); r->canRepeat = b; b = 0; co->get_Position(&b); r->canSeek = b; co->Release();
                }
                in->Release();
            }
            if (SUCCEEDED(ss->GetTimeline(&tl)) && tl) {
                INT64 a = 0, e = 0, p = 0, u = 0; tl->get_StartTime(&a); tl->get_EndTime(&e); tl->get_Position(&p); tl->get_LastUpdatedTime(&u); tl->Release();
                FILETIME ft; GetSystemTimePreciseAsFileTime(&ft); double age = ((double)(INT64)fileTime(ft) - (double)u) / 1e7;
                r->len = (e - a) / 1e7; r->pos = (p - a) / 1e7; if (r->playing && u > 0 && age > 0 && age < 36000) r->pos += age;
                r->pos = std::clamp(r->pos, 0., std::max(0., r->len));
            }
            r->at = now();
            if (SUCCEEDED(ss->GetProps(&pop)) && await_(pop, &pr) && pr) {
                HSTRING h = nullptr; if (SUCCEEDED(pr->get_Title(&h))) r->title = str(h); h = nullptr; if (SUCCEEDED(pr->get_Artist(&h))) r->artist = str(h);
                bool changed = r->title != lastTitle || r->artist != lastArtist || !was || pick != lastSvc; lastSvc = pick;
                // Coveret kommer av og til litt etter tittelen, så det hentes én gang til.
                if (changed || (coverAgain && now() > coverAgain)) { r->newCover = true; r->cover = remoteCover(pr); coverAgain = changed ? now() + 1.5 : 0; }
                lastTitle = r->title; lastArtist = r->artist; pr->Release();
            } else { r->title = lastTitle; r->artist = lastArtist; }
            ss->Release();
        }
        bool send = r->present || was; was = r->present;
        if (!send || !PostMessage(hwnd, WM_REMOTE, 0, (LPARAM)r)) delete r;
    }
    release(mg); RoUninitialize();
}
