// Leser køen fra Spotifys eget kommandolinjeprogram (følger med Spotify for Windows). Leser med
// "queue", "now-playing" og "lookup"; et klikk på en låt bruker "queue add" og "queue move". Små cover hentes fra Spotifys bildeserver når listen er åpen.
#pragma once
#include <urlmon.h>
#include <atomic>

struct QItem { wstring uri, uid, name, artist, provider; bool played = false; int raw = -1; wstring img; }; // img = hvor TIDAL-coveret finnes
struct QueueMsg { bool ok = false, missing = false; QItem cur; vector<QItem> next; wstring context; int svc = 0, shuffle = -1, repeat = -1; };
struct ListMsg { int svc = 0; bool ok = false; vector<QItem> rows; wstring of; int from = 0; }; // spillelistene til Spotify eller TIDAL, eller sangene i en av dem (of = adressen, from = antall sanger før disse)
#include "tidal.h"
static std::atomic<int> qsvc{ 0 }; static std::deque<TidalCmd> tcmds;
static std::mutex qmx; static std::condition_variable qcv; static bool plask = false; static int qask = 0; static vector<wstring> qneed;
static void askQueue(bool twice) { { std::lock_guard<std::mutex> l(qmx); qask = std::max(qask, twice ? 2 : 1); } qcv.notify_one(); }

static void tidalCmd(TidalCmd c) { { std::lock_guard<std::mutex> l(qmx); if (c.id == T_SONG || c.id == T_LIST) { hurry = true; std::erase_if(tcmds, [](const TidalCmd& x) { return x.id == T_OPEN; }); tcmds.push_front(std::move(c)); } else tcmds.push_back(std::move(c)); } qcv.notify_one(); }

static void askSpotifyLists() { { std::lock_guard<std::mutex> l(qmx); plask = true; } qcv.notify_one(); }

static wstring cliPath() {
#if defined(TUNEBAR_TEST) && !defined(TUNEBAR_EKTE_SPOTIFY)
    return dir + L"spotify_cli.exe"; // tester bruker en stand-in
#else
    wchar_t b[MAX_PATH]; return SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, b)) ? wstring(b) + L"\\Spotify\\spotify_cli.exe" : L"";
#endif
}
static bool runCli(const wstring& args, std::string& out) {
    SECURITY_ATTRIBUTES sa{ sizeof sa, nullptr, TRUE }; HANDLE rd, wr; if (!CreatePipe(&rd, &wr, &sa, 1 << 16)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = wr; PROCESS_INFORMATION pi{};
    wstring exe = cliPath(), cmd = L"\"" + exe + L"\" " + args + L" --format json";
    bool ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi); CloseHandle(wr);
    if (ok) {
        char b[8192]; DWORD n = 0, code = 1; double end = now() + 6; bool done = false;
        for (;;) {
            done = WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0; // sjekkes før lesing, så siste rest kommer med
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &n, nullptr) && n && ReadFile(rd, b, sizeof b, &n, nullptr) && n) out.append(b, n);
            if (done || now() > end || out.size() > 4u << 20) break;
            WaitForSingleObject(pi.hProcess, 10);
        }
        if (!done) TerminateProcess(pi.hProcess, 1);
        ok = done && GetExitCodeProcess(pi.hProcess, &code) && !code;
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    CloseHandle(rd); return ok;
}
// Går gjennom JSON og melder hver tekstverdi som (navn på objektet eller listen den ligger i, nøkkel, verdi). Nøkkel "}" = objektet er slutt.
template <class F> void walkJson(const std::string& s, F f) {
    struct Frame { std::string name; bool arr; }; vector<Frame> st; std::string k;
    auto hex = [&](size_t i) { return i + 4 <= s.size() ? (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16) : 0u; };
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '{' || c == '[') st.push_back({ !st.empty() && st.back().arr ? st.back().name : k, c == '[' });
        else if (c == '}' || c == ']') { if (st.empty()) return; if (c == '}') { const std::string e = "}"; const wstring none; f(st.back().name, e, none); } st.pop_back(); }
        else if (c == '"') {
            wstring v; std::string raw; auto flush = [&] { if (!raw.empty()) v += wide(raw.data(), (int)raw.size()); raw.clear(); };
            for (i++; i < s.size() && s[i] != '"'; i++) {
                if (s[i] != '\\') { raw += s[i]; continue; }
                if (++i >= s.size()) break;
                if (s[i] == 'u') { flush(); v += (wchar_t)hex(i + 1); i += 4; }
                else raw += s[i] == 'n' || s[i] == 't' || s[i] == 'r' || s[i] == 'b' || s[i] == 'f' ? ' ' : s[i];
            }
            flush(); size_t j = i + 1; while (j < s.size() && isspace((unsigned char)s[j])) j++;
            if (st.empty()) continue;
            if (!st.back().arr && j < s.size() && s[j] == ':') k = utf8(v); else f(st.back().name, k, v);
        }
    }
}
static bool isSong(const wstring& u) { return !u.compare(0, 14, L"spotify:track:") || !u.compare(0, 16, L"spotify:episode:") || !u.compare(0, 14, L"spotify:local:") || !u.compare(0, 6, L"tidal:"); }
static u64 songKey(const QItem& q) { return hashKey(q.uri, 1); }

static bool safeUri(const wstring& u) { return !u.empty() && std::all_of(u.begin(), u.end(), [](wchar_t c) { return c < 128 && (iswalnum(c) || wcschr(L":%+-_.", c)); }); }
static bool readQueue(QItem& cur, vector<QItem>& next) {
    std::string b; if (!runCli(L"queue", b)) return false;
    QItem q; walkJson(b, [&](auto& in, auto& k, auto& v) {
        if (in != "currently_playing" && in != "next_tracks") return;
        if (k == "uri") q.uri = v; else if (k == "uid") q.uid = v; else if (k == "name") q.name = v; else if (k == "artist") q.artist = v; else if (k == "provider") q.provider = v;
        else if (k == "}") { if (in == "next_tracks") { q.raw = (int)next.size(); next.push_back(q); } else cur = q; q = {}; }
    });
    return true;
}
// Hopper til en låt uten å miste resten av køen: flytt den først og trykk "neste". Hvert kall til Spotify tar ca. 0,2 s,
// så når listen er helt fersk (raw = plassen i køen) flyttes den direkte. Ellers leses køen, og plassen sjekkes før hoppet.
static bool jumpTo(const QItem& t) { // uten uid = tidligere spilt, må legges i køen først
    std::string out; if (!safeUri(t.uri)) return false;
    auto go = [] { sendRemote(R_NEXT); sendRemote(R_PLAY); };
    if (t.raw >= 0 && !t.uid.empty()) {
        if (t.raw > 0 && !runCli(L"queue move " + std::to_wstring(t.raw) + L" 0", out)) return false;
        go(); PostMessage(hwnd, WM_JUMPED, 1, 0);
        // Rakk ikke Spotify å flytte låten før "neste" kom, ligger den fortsatt først i køen. Da trengs ett trykk til.
        for (int k = 0; k < 3; k++) {
            Sleep(400); QItem c; vector<QItem> q; if (!readQueue(c, q) || c.uri == t.uri) return true;
            if (k == 2 && !q.empty() && q[0].uri == t.uri) go();
        }
        return true;
    }
    if (t.uid.empty() && !runCli(L"queue add " + t.uri, out)) return false;
    bool moved = false;
    for (int tries = 0; tries < 10; tries++) {
        QItem c; vector<QItem> q; if (!readQueue(c, q)) return false;
        if (!q.empty() && q[0].uri == t.uri && (moved || t.uid.empty() || q[0].uid == t.uid)) { go(); return true; }
        if (!moved) {
            int at = -1; for (int i = 0; i < (int)q.size() && at < 0; i++) if (q[i].uri == t.uri && (t.uid.empty() ? q[i].provider == L"queue" : q[i].uid == t.uid)) at = i;
            if (at > 0) { if (!runCli(L"queue move " + std::to_wstring(at) + L" 0", out)) return false; moved = true; continue; }
            if (!t.uid.empty()) return false; // køen er endret siden listen ble tegnet
        }
        Sleep(150);
    }
    return false;
}
static DWORD WINAPI jumpThread(void* p) { auto* q = (QItem*)p; bool ok = jumpTo(*q); if (!ok || q->raw < 0) PostMessage(hwnd, WM_JUMPED, ok, 0); delete q; return 0; } // egen tråd, så coverhenting ikke forsinker

static DWORD WINAPI listThread(void* p) { auto* q = (QItem*)p; std::string s; bool ok = safeUri(q->uri) && runCli(L"play " + q->uri, s); PostMessage(hwnd, WM_JUMPED, ok, 1); delete q; return 0; }

// ---- Sangene i en spilleliste
struct SongJob { QItem list, song; bool first = false; };
static void postSongs(int svc, const wstring& of, vector<QItem> rows, bool ok, int from = 0) { auto* p = new ListMsg; p->svc = svc; p->of = of; p->ok = ok; p->from = from; p->rows = std::move(rows); if (!PostMessage(hwnd, WM_LISTS, 0, (LPARAM)p)) delete p; }
static bool fetch(const wstring& url, std::string& out) {
    IStream* st = nullptr; if (FAILED(URLOpenBlockingStreamW(nullptr, url.c_str(), &st, 0, nullptr)) || !st) return false;
    char b[8192]; ULONG n = 0; while (SUCCEEDED(st->Read(b, sizeof b, &n)) && n && out.size() < 4u << 20) out.append(b, n);
    st->Release(); return !out.empty();
}
static const wchar_t* const kEmbed = L"https://embed.tidal.com/"; static const wchar_t* const kTidalImg = L"https://resources.tidal.com/images/";
static wstring embedPath(const wstring& href) { // adressen til en spilleliste, miks eller låt i TIDAL -> samme på TIDALs åpne innbyggingsside
    for (auto& [a, b] : { std::pair<const wchar_t*, const wchar_t*>{ L"/playlist/", L"playlists/" }, { L"/mix/", L"mix/" }, { L"/track/", L"tracks/" } }) {
        size_t i = href.find(a); if (i == wstring::npos) continue; wstring id;
        for (i += wcslen(a); i < href.size() && href[i] < 128 && (iswalnum(href[i]) || href[i] == L'-'); i++) id += href[i];
        return id.empty() ? L"" : b + id;
    }
    return L"";
}
static wstring plain(const std::string& h) { // tekst fra HTML
    std::string o; bool tag = false;
    for (size_t i = 0; i < h.size(); i++) {
        if (h[i] == '<') tag = true; else if (h[i] == '>' && tag) tag = false; else if (tag) continue;
        else if (h[i] == '&') {
            size_t e = h.find(';', i); if (e == std::string::npos || e - i > 8) { o += '&'; continue; } std::string n = h.substr(i + 1, e - i - 1); i = e;
            if (n == "amp") o += '&'; else if (n == "lt") o += '<'; else if (n == "gt") o += '>'; else if (n == "quot") o += '"'; else if (n == "apos") o += '\'';
            else if (n[0] == '#') { unsigned c = n[1] == 'x' ? strtoul(n.c_str() + 2, nullptr, 16) : strtoul(n.c_str() + 1, nullptr, 10); wchar_t w[3] = {}; if (c > 0xFFFF) { w[0] = (wchar_t)(0xD7C0 + (c >> 10)); w[1] = (wchar_t)(0xDC00 + (c & 1023)); } else w[0] = (wchar_t)c; o += utf8(w); }
        } else o += h[i] == '\n' || h[i] == '\r' || h[i] == '\t' ? ' ' : h[i];
    }
    size_t a = o.find_first_not_of(' '), b = o.find_last_not_of(' '); return a == std::string::npos ? L"" : wide(o.data() + a, (int)(b - a + 1));
}
static vector<QItem> embedSongs(const std::string& h) { // de første 50 sangene, med artist og cover
    std::unordered_map<std::string, std::pair<wstring, wstring>> info; vector<QItem> v;
    size_t a = h.find("tidalMediaSessionMetadata={"); if (a != std::string::npos) {
        wstring art, img; walkJson(h.substr(a + 26, h.find('\n', a) - a - 26), [&](auto& in, auto& k, auto& s) {
            if (in == "artwork") { if (k == "src" && (img.empty() || s.find(L"/160x160.") != wstring::npos)) img = s; }
            else if (k == "artist") art = s; else if (k == "}" && !in.empty() && isdigit((unsigned char)in[0])) { info[in] = { art, img }; art.clear(); img.clear(); }
        });
    }
    auto slot = [](const std::string& x, const char* n) { size_t i = x.find(std::string("slot=\"") + n + "\""); if (i == std::string::npos) return wstring(); i = x.find('>', i) + 1; return plain(x.substr(i, x.find("</span>", i) - i)); };
    for (size_t i = h.find("<list-item "); i != std::string::npos;) {
        size_t e = h.find("<list-item ", i + 5); std::string x = h.substr(i, (e == std::string::npos ? h.find("</list-item>", i) : e) - i); i = e;
        size_t p = x.find("product-id=\""); if (p == std::string::npos) continue; std::string id = x.substr(p + 12, x.find('"', p + 12) - p - 12);
        QItem q; q.name = slot(x, "title"); q.artist = slot(x, "artist"); if (auto it = info.find(id); it != info.end()) { if (!it->second.first.empty()) q.artist = it->second.first; q.img = it->second.second; }
        q.raw = (int)v.size() + 1; v.push_back(q);
    }
    return v;
}
static DWORD WINAPI songsThread(void* p) { // leser sangene i en spilleliste, uten å røre det som spilles
    auto* q = (QItem*)p; CoInitializeEx(nullptr, COINIT_MULTITHREADED); std::string s; vector<QItem> v; bool ok = false; wstring e = embedPath(q->uri);
    if (!e.empty()) { ok = fetch(kEmbed + e, s); if (ok) v = embedSongs(s); ok = !v.empty(); }
    else if (safeUri(q->uri) && runCli(L"playlist get " + q->uri, s)) {
        ok = true; QItem t; walkJson(s, [&](auto& in, auto& k, auto& x) {
            if (in == "artists") { t.artist += (t.artist.empty() ? L"" : L", ") + x; return; }
            if (in != "tracks") return;
            if (k == "uri") t.uri = x; else if (k == "name") t.name = x; else if (k == "}") { if (isSong(t.uri) && !t.name.empty()) { t.raw = (int)v.size() + 1; v.push_back(t); } t = {}; }
        });
    }
    postSongs(e.empty() ? 0 : 1, q->uri, std::move(v), ok); CoUninitialize(); delete q; return 0;
}
// Spotify kan ikke bli bedt om "denne sangen i denne listen". Derfor startes listen først, og så hoppes det til sangen.
static DWORD WINAPI songThread(void* p) {
    auto* j = (SongJob*)p; std::string s; wstring ctx; bool ok = safeUri(j->list.uri) && safeUri(j->song.uri);
    if (ok && !j->first && runCli(L"now-playing", s)) walkJson(s, [&](auto&, auto& k, auto& v) { if (k == "context_description") ctx = v; });
    if (ok && (j->first || ctx != j->list.name)) { s.clear(); ok = runCli(L"play " + j->list.uri, s); if (ok && !j->first) Sleep(300); }
    if (ok && !j->first) { QItem q; q.uri = j->song.uri; ok = jumpTo(q); }
    PostMessage(hwnd, WM_JUMPED, ok, 1); delete j; return 0;
}

// ---- Cover fra TIDALs åpne innbyggingsside: (nøkkel, adressen til bildet eller til siden det står på)
static std::mutex imx; static std::condition_variable icv; static vector<std::pair<wstring, wstring>> ineed;
static DWORD WINAPI imageWorker(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); std::unordered_map<wstring, Image> done;
    for (;;) {
        vector<std::pair<wstring, wstring>> need; { std::unique_lock<std::mutex> l(imx); icv.wait(l, [] { return !ineed.empty(); }); need.swap(ineed); }
        for (auto& [k, src] : need) {
            { std::lock_guard<std::mutex> l(imx); if (!ineed.empty()) break; } // brukeren har bladd videre
            auto it = done.find(src);
            if (it == done.end()) {
                wstring url = src; std::string h; const std::string mark = "<img class=\"cover-art\" src=\""; Image im; IStream* st = nullptr;
                if (url.compare(0, 8, L"https://")) { size_t a = fetch(kEmbed + url, h) ? h.find(mark) : std::string::npos; url.clear(); if (a != std::string::npos) { a += mark.size(); std::string u = h.substr(a, h.find('"', a) - a); url = wide(u.data(), (int)u.size()); size_t z = url.rfind(L"/80x80."); if (z != wstring::npos) url.replace(z, 7, L"/160x160."); } }
                if (!url.compare(0, wcslen(kTidalImg), kTidalImg) && SUCCEEDED(URLOpenBlockingStreamW(nullptr, url.c_str(), &st, 0, nullptr)) && st) im = square(decodeImage(st), TH);
                release(st); if (done.size() > 400) done.clear(); it = done.insert_or_assign(src, std::move(im)).first;
            }
            auto* t = new ThumbMsg{ hashKey(k, 1), it->second }; if (!PostMessage(hwnd, WM_THUMB, 0, (LPARAM)t)) delete t;
        }
    }
}

// Spotifys eget volum (samme som slideren inne i Spotify). Hvert kall tar ca. 0,2 s, så bare den siste stillingen sendes.
// Spotify har en egen kurve: 50 % på slideren der gir ca. 25 % lyd (målt). TuneBar regner om, så 50 % her gir 50 % lyd, likt for alle kildene.
static std::mutex vmx; static std::condition_variable vcv; static int vWant = -1; static bool vRead = false;
static void spotifyVolume(int v) { { std::lock_guard<std::mutex> l(vmx); if (v >= 0) vWant = v; else vRead = true; } vcv.notify_one(); } // -1 = les
static DWORD WINAPI volumeWorker(void*) {
    bool mixer = false; int sentV = -1, sentS = 0; // siste stilling vi satte: i TuneBar og i Spotify
    for (;;) {
        int v; { std::unique_lock<std::mutex> l(vmx); vcv.wait(l, [] { return vWant >= 0 || vRead; }); v = vWant; vWant = -1; vRead = false; }
        std::string s; wchar_t b[32];
        if (v >= 0) {
            if (!mixer) { mixer = true; sendRemote(R_MIXFULL); } // eldre utgaver senket Spotify i Windows-mikseren
            int k = (int)std::lround(std::sqrt(v / 100.) * 1000); sentV = v; sentS = (int)std::lround(k / 10.); swprintf(b, 32, L"volume %d.%03d", k / 1000, k % 1000); if (!runCli(b, s)) PostMessage(hwnd, WM_REMVOL, (WPARAM)-1, 1);
        } else if (runCli(L"devices list", s)) {
            size_t a = s.find("\"is_active\":true"), n = a == std::string::npos ? a : s.rfind("\"volume\":", a);
            { std::lock_guard<std::mutex> l(vmx); if (vWant >= 0) continue; } // brukeren drar allerede videre
            if (n != std::string::npos) {
                int x = std::clamp(atoi(s.c_str() + n + 9), 0, 100), y = (int)std::lround(x * x / 100.); if (x && !y) y = 1;
                if (sentV >= 0 && std::abs(x - sentS) <= 1) y = sentV; else sentV = -1; // Spotify runder av, så vår egen stilling beholdes til noen endrer den der
                PostMessage(hwnd, WM_REMVOL, (WPARAM)y, 1);
            }
        } else PostMessage(hwnd, WM_REMVOL, (WPARAM)-1, 1);
    }
}

static DWORD WINAPI queueWorker(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::unordered_map<wstring, wstring> urls; wstring context; double again = 0; Ghost::repair();
    for (;;) {
        int ask; bool pl; vector<wstring> need; std::deque<TidalCmd> tc;
        {
            std::unique_lock<std::mutex> l(qmx); auto ready = [] { return qquit || qask || plask || !tcmds.empty() || !qneed.empty(); };
            if (again > 0) qcv.wait_for(l, std::chrono::milliseconds((int)std::max(0., (again - now()) * 1000)), ready); else qcv.wait(l, ready);
            if (qquit) break;
            tc.swap(tcmds); ask = qask; qask = 0; pl = plask; plask = false; if (!ask) need.swap(qneed);
        }
        bool due = again > 0 && now() >= again;
        if (qsvc == 1) {
            again = ask == 2 ? now() + 1.5 : due ? 0 : again; if (tc.empty() && (ask || due)) tc.push_back({});
            for (auto& c : tc) {
                if (hurry && (c.id == T_READ || c.id == T_LISTS || c.id == T_OPEN)) continue; // en sang venter
                if (c.id == T_SONG || c.id == T_LIST) hurry = false;
                if (c.id == T_SONG || c.id == T_MORE || c.id == T_OPEN) {
                    vector<QItem> more; bool did = tidalSongs(c, more); if (c.id == T_OPEN) continue;
                    if (c.id == T_MORE) { postSongs(1, c.name, std::move(more), !hurry, c.n); continue; }
                    PostMessage(hwnd, WM_JUMPED, did, 0); c = {}; if (did) Sleep(300);
                }
                TidalState s = tidalRun(c); if (c.id == T_PLAY || c.id == T_LIST || (c.id != T_READ && c.id != T_LISTS && !s.pressed)) PostMessage(hwnd, WM_JUMPED, s.pressed, c.id == T_LIST);
                if (c.id == T_LISTS) { auto* p = new ListMsg; p->svc = 1; p->ok = !s.lists.empty(); p->rows = std::move(s.lists); if (!PostMessage(hwnd, WM_LISTS, 0, (LPARAM)p)) delete p; }
                auto* m = new QueueMsg; m->svc = 1; m->ok = true; m->shuffle = s.shuffle; m->repeat = s.repeat; m->next = std::move(s.rows); if (!PostMessage(hwnd, WM_QUEUE, 0, (LPARAM)m)) delete m;
            }
            continue;
        }
        if (ask || due) {
            // Rett etter et låtbytte kan Spotify svare med gammel kø, så da spørres det én gang til.
            again = ask == 2 ? now() + 1.5 : due ? 0 : again;
            auto* m = new QueueMsg; std::string a;
            m->missing = GetFileAttributesW(cliPath().c_str()) == INVALID_FILE_ATTRIBUTES;
            if (!m->missing && (ask == 2 || due || context.empty()) && runCli(L"now-playing", a)) { context.clear(); walkJson(a, [&](auto&, auto& k, auto& v) { if (k == "context_description") context = v; }); }
            if (!m->missing && readQueue(m->cur, m->next)) { m->ok = true; m->context = context; std::erase_if(m->next, [](const QItem& q) { return !isSong(q.uri); }); }
            if (!PostMessage(hwnd, WM_QUEUE, 0, (LPARAM)m)) delete m;
        }
        if (pl) {
            auto* p = new ListMsg; std::string s; QItem q; wstring type; p->ok = runCli(L"folder list", s);
            if (p->ok) walkJson(s, [&](auto& in, auto& k, auto& v) {
                if (in != "items") return;
                if (k == "uri") q.uri = v; else if (k == "name") q.name = v; else if (k == "type") type = v;
                else if (k == "}") { if (type == L"playlist" && !q.name.empty() && safeUri(q.uri)) p->rows.push_back(q); q = {}; type.clear(); }
            });
            if (!PostMessage(hwnd, WM_LISTS, 0, (LPARAM)p)) delete p;
        }
        wstring args; for (auto& u : need) if (!urls.count(u)) {
            urls[u] = L""; if (safeUri(u)) args += L" " + u;
        }
        if (!args.empty()) {
            std::string s; wstring uri, img;
            if (runCli(L"lookup" + args, s)) walkJson(s, [&](auto& in, auto& k, auto& v) {
                if (in != "entities") return;
                if (k == "uri") uri = v; else if (k == "image_url") img = v; else if (k == "}") { urls[uri] = img; uri.clear(); img.clear(); }
            });
            else for (auto& u : need) if (urls[u].empty()) urls.erase(u); // prøv igjen senere
        }
        for (auto& u : need) {
            { std::lock_guard<std::mutex> l(qmx); if (qquit || qask) break; } // køen er viktigere enn bildene
            auto* t = new ThumbMsg{ hashKey(u, 1), {} }; auto it = urls.find(u); IStream* st = nullptr;
            if (it != urls.end() && (!it->second.compare(0, 19, L"https://i.scdn.co/i") || !it->second.compare(0, 24, L"https://mosaic.scdn.co/3")) && SUCCEEDED(URLOpenBlockingStreamW(nullptr, it->second.c_str(), &st, 0, nullptr)) && st) t->img = square(decodeImage(st), TH);
            release(st); if (!PostMessage(hwnd, WM_THUMB, 0, (LPARAM)t)) delete t;
        }
    }
    CoUninitialize(); return 0;
}
