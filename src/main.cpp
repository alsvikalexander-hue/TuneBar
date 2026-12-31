// TuneBar - en minimal musikkspiller som bor i en tynn strek over oppgavelinjen.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#undef _WIN32_WINNT
#undef NTDDI_VERSION
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000006
#include <initguid.h>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <shlwapi.h>
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "bass.h"

using std::wstring;
using std::vector;
using u64 = uint64_t;

// ---------------------------------------------------------------- hjelpere
template <class T> void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

static wstring wide(const char* s, int n = -1) {
    int k = MultiByteToWideChar(CP_UTF8, 0, s, n, nullptr, 0);
    wstring w(k, 0);
    MultiByteToWideChar(CP_UTF8, 0, s, n, w.data(), k);
    if (n < 0 && !w.empty()) w.pop_back();
    return w;
}
static std::string utf8(const wstring& w) {
    int k = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(k, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), k, nullptr, nullptr);
    return s;
}
static wstring lower(wstring s) { CharLowerBuffW(s.data(), (DWORD)s.size()); return s; }
static wstring exeDir() {
    wchar_t b[MAX_PATH * 4]; DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH * 4);
    wstring s(b, n); return s.substr(0, s.find_last_of(L'\\') + 1);
}
static u64 fileTime(const FILETIME& f) { return ((u64)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static u64 hashKey(const wstring& p, u64 mt) {
    u64 h = 1469598103934665603ull;
    for (wchar_t c : p) { h ^= c; h *= 1099511628211ull; }
    h ^= mt; h *= 1099511628211ull;
    return h;
}
static bool readFile(const wstring& path, std::string& out) {
    FILE* f = _wfopen(path.c_str(), L"rb"); if (!f) return false;
    char b[65536]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
    fclose(f); return true;
}
// Skriver til en midlertidig fil først, slik at en avbrutt lagring ikke ødelegger den gamle.
static void writeFile(const wstring& path, const std::string& data) {
    wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb"); if (!f) return;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (ok) MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// ---------------------------------------------------------------- data
struct Track { wstring path, title, artist, date; u64 mt = 0; std::string key; bool ext = false; }; // ext = åpnet utenfra
struct Image { int w = 0, h = 0; vector<uint32_t> px; };
struct CoverMsg { int gen; Image img; };
struct ThumbMsg { u64 key; Image img; };
struct Meta { wstring path, title, artist, date; std::string key; };

struct Config {
    wstring folder, last;
    double pos = 0;
    int volume = 50;
    bool shuffle = false; int repeat = 1; // 0 av, 1 alle, 2 en
    bool coverBg = true, drift = true, always = false, keys = true;
    int align = 0; // 0 midt, 1 venstre, 2 høyre
    int sort = 0; bool desc = false; // 0 navn, 1 lagt til, 2 utgivelse
    bool spotify = true;
} cfg;

#include "lang.h"
enum { WM_SCAN = WM_APP + 1, WM_COVER, WM_THUMB, WM_META, WM_ENDED, WM_WAKE, WM_REMOTE, WM_REMVOL, WM_QUEUE, WM_JUMPED, WM_LISTS };
#ifdef TUNEBAR_TEST
#define NAVN L"TuneBarTest"
#define GAMMEL L"StrekTest"
#define REG L"Software\\TuneBarTest\\" // tester skal ikke røre ekte autostart og filvalg
#else
#define NAVN L"TuneBarPlayer"
#define GAMMEL L"StrekPlayer"
#define REG L"Software\\"
#endif
static const wchar_t* kClass = NAVN L"Window";
static const float W = 320, PH = 76, LH = 326, REST = 6, LINE = 3, ROW = 36, HEAD = 34, SEARCH = 32, SORT = 26, TOP = HEAD + SEARCH + SORT;
static const int TH = 48;

static HWND hwnd;
static wstring dir;

// ---------------------------------------------------------------- arbeidstråd: skann, metadata, cover
struct Job { int type; int gen; wstring path; u64 mt; }; // 0 skann, 1 cover, 2 miniatyr, 3 metadata for én fil
static std::mutex mx; static std::condition_variable cv;
static std::deque<Job> jobs; static bool quitting = false;
static u64 inflight = 0;

static bool isWebm(const wstring& p) {
    const wchar_t* e = PathFindExtensionW(p.c_str());
    return !_wcsicmp(e, L".webm") || !_wcsicmp(e, L".mka");
}
static bool isAudio(const wchar_t* name) {
    static const wchar_t* ex[] = { L".webm", L".mka", L".mp3", L".mp2", L".flac", L".ogg", L".oga", L".opus", L".m4a", L".m4b", L".aac", L".wav", L".wma", L".aif", L".aiff" };
    const wchar_t* e = PathFindExtensionW(name);
    for (auto x : ex) if (!_wcsicmp(e, x)) return true;
    return false;
}

static void shrink(Image& im, int maxSide) {
    int f = (std::max(im.w, im.h) + maxSide - 1) / maxSide;
    if (f <= 1) return;
    int nw = std::max(1, im.w / f), nh = std::max(1, im.h / f);
    vector<uint32_t> o(nw * nh);
    for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) {
        int r = 0, g = 0, b = 0, n = 0;
        for (int j = y * f; j < std::min(im.h, y * f + f); j++) for (int i = x * f; i < std::min(im.w, x * f + f); i++) {
            uint32_t c = im.px[j * im.w + i]; r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; n++;
        }
        o[y * nw + x] = 0xff000000u | (r / n) << 16 | (g / n) << 8 | (b / n);
    }
    im.w = nw; im.h = nh; im.px.swap(o);
}
// Kvadratisk utsnitt i nøyaktig størrelse (områdesnitt).
static Image square(const Image& s, int n) {
    Image o; if (s.px.empty()) return o;
    o.w = o.h = n; o.px.resize(n * n);
    int side = std::min(s.w, s.h), ox = (s.w - side) / 2, oy = (s.h - side) / 2;
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        int x0 = ox + x * side / n, x1 = std::max(x0 + 1, ox + (x + 1) * side / n);
        int y0 = oy + y * side / n, y1 = std::max(y0 + 1, oy + (y + 1) * side / n);
        int r = 0, g = 0, b = 0, k = 0;
        for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
            uint32_t c = s.px[j * s.w + i]; r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; k++;
        }
        o.px[y * n + x] = 0xff000000u | (r / k) << 16 | (g / k) << 8 | (b / k);
    }
    return o;
}

// Leser det første bildet i videosporet med Windows' egen dekoder.
static Image videoCover(const wstring& path) {
    Image im;
    IMFAttributes* at = nullptr; IMFSourceReader* rd = nullptr; IMFMediaType* mt = nullptr;
    MFCreateAttributes(&at, 1);
    if (at) at->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), at, &rd))) {
        const DWORD V = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
        rd->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        rd->SetStreamSelection(V, TRUE);
        MFCreateMediaType(&mt);
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        HRESULT hr = rd->SetCurrentMediaType(V, nullptr, mt);
        for (int k = 0; k < 20 && SUCCEEDED(hr) && im.px.empty(); k++) {
            DWORD fl = 0; IMFSample* sm = nullptr;
            hr = rd->ReadSample(V, 0, nullptr, &fl, nullptr, &sm);
            if (sm) {
                IMFMediaType* ot = nullptr; IMFMediaBuffer* b = nullptr;
                UINT32 w = 0, h = 0, st = 0;
                if (SUCCEEDED(rd->GetCurrentMediaType(V, &ot))) {
                    MFGetAttributeSize(ot, MF_MT_FRAME_SIZE, &w, &h);
                    if (FAILED(ot->GetUINT32(MF_MT_DEFAULT_STRIDE, &st))) st = w * 4;
                }
                int stride = (int)st; BYTE* d; DWORD n;
                if (w && h && w <= 8192 && h <= 8192 && SUCCEEDED(sm->ConvertToContiguousBuffer(&b)) && SUCCEEDED(b->Lock(&d, nullptr, &n))) {
                    if ((u64)std::abs(stride) * h <= n && (UINT32)std::abs(stride) >= w * 4) {
                        im.w = w; im.h = h; im.px.resize((size_t)w * h);
                        for (UINT32 y = 0; y < h; y++) {
                            const BYTE* src = stride > 0 ? d + (size_t)y * stride : d + (size_t)(h - 1 - y) * -stride;
                            memcpy(&im.px[(size_t)y * w], src, w * 4);
                        }
                        for (auto& c : im.px) c |= 0xff000000u;
                    }
                    b->Unlock();
                }
                release(b); release(ot); release(sm);
            }
            if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) break;
        }
    }
    release(mt); release(rd); release(at);
    return im;
}
// Innebygd cover i MP3, FLAC, M4A osv. via Windows.
static Image shellCover(const wstring& path) {
    Image im; IShellItemImageFactory* f = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f)))) {
        HBITMAP bm = nullptr; SIZE sz{ 400, 400 };
        if (SUCCEEDED(f->GetImage(sz, SIIGBF_THUMBNAILONLY, &bm)) && bm) {
            BITMAP b{}; GetObject(bm, sizeof b, &b);
            BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), b.bmWidth, -std::abs(b.bmHeight), 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
            im.w = b.bmWidth; im.h = std::abs(b.bmHeight); im.px.resize((size_t)im.w * im.h);
            HDC dc = GetDC(nullptr);
            if (!GetDIBits(dc, bm, 0, im.h, im.px.data(), &bi, DIB_RGB_COLORS)) im = Image{};
            ReleaseDC(nullptr, dc); DeleteObject(bm);
            for (auto& c : im.px) c |= 0xff000000u;
        }
        f->Release();
    }
    return im;
}
static Image decodeImage(IStream* st) {
    Image im; IWICImagingFactory* wf = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICBitmapSource* conv = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wf)))
        && SUCCEEDED(wf->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec))
        && SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGR, fr, &conv))) {
        UINT w = 0, h = 0; conv->GetSize(&w, &h);
        if (w && h && w <= 4096 && h <= 4096) {
            im.w = w; im.h = h; im.px.resize((size_t)w * h);
            if (FAILED(conv->CopyPixels(nullptr, w * 4, w * h * 4, (BYTE*)im.px.data()))) im = Image{};
            for (auto& c : im.px) c |= 0xff000000u;
        }
    }
    release(conv); release(fr); release(dec); release(wf); return im;
}
// Windows finner ikke alltid coveret i MP3-filer med ID3v2.4, så da leses APIC-feltet direkte.
static Image id3Cover(const wstring& path) {
    Image im; FILE* f = _wfopen(path.c_str(), L"rb"); if (!f) return im;
    BYTE h[10]; vector<BYTE> b;
    auto sync = [](const BYTE* p) { return (size_t)(p[0] & 127) << 21 | (p[1] & 127) << 14 | (p[2] & 127) << 7 | (p[3] & 127); };
    if (fread(h, 1, 10, f) == 10 && !memcmp(h, "ID3", 3) && (h[3] == 3 || h[3] == 4) && !(h[5] & 0xC0)) { b.resize(std::min(sync(h + 6), (size_t)32 << 20)); b.resize(fread(b.data(), 1, b.size(), f)); }
    fclose(f);
    for (size_t i = 0; i + 10 < b.size() && b[i];) {
        const BYTE* p = &b[i]; size_t n = h[3] == 4 ? sync(p + 4) : (size_t)p[4] << 24 | p[5] << 16 | p[6] << 8 | p[7], a = i + 10;
        if (!n || n > b.size() - a) break;
        if (!memcmp(p, "APIC", 4) && !p[9]) {
            size_t e = a + n, q = a + 1; int enc = b[a];
            while (q < e && b[q]) q++; q += 2; // MIME-type og bildetype
            if (enc == 1 || enc == 2) { while (q + 1 < e && (b[q] || b[q + 1])) q += 2; q += 2; } else { while (q < e && b[q]) q++; q++; }
            if (q < e) if (IStream* st = SHCreateMemStream(&b[q], (UINT)(e - q))) { im = decodeImage(st); st->Release(); }
            if (!im.px.empty()) break;
        }
        i = a + n;
    }
    return im;
}
static Image loadCover(const wstring& path) {
    Image im = isWebm(path) ? videoCover(path) : shellCover(path);
    if (im.px.empty() && !_wcsicmp(PathFindExtensionW(path.c_str()), L".mp3")) im = id3Cover(path);
    if (!im.px.empty()) shrink(im, 640);
    return im;
}

// Tittelen i WebM ligger i Segment-info (EBML-id 7BA9), som BASS ikke gir oss.
static wstring webmTitle(const wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb"); if (!f) return L"";
    unsigned char b[4096]; size_t n = fread(b, 1, sizeof b, f); fclose(f);
    for (size_t i = 0; i + 4 < n; i++) if (b[i] == 0x7b && b[i + 1] == 0xa9) {
        size_t len, at;
        if (b[i + 2] & 0x80) { len = b[i + 2] & 0x7f; at = i + 3; }
        else if (b[i + 2] & 0x40) { len = (b[i + 2] & 0x3f) << 8 | b[i + 3]; at = i + 4; }
        else continue;
        if (!len || at + len > n) continue;
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char*)b + at, (int)len, nullptr, 0)) continue;
        return wide((char*)b + at, (int)len);
    }
    return L"";
}
// Sorterer A-Å med tall i tallrekkefølge. Norsk språkvalg i Windows ville lagt "Aa" etter Z,
// så æøå flyttes bak z for hånd i stedet (ezh sorteres rett etter z).
static std::string sortKey(const wstring& title) {
    wstring s; for (wchar_t c : lower(title)) { if (c == L'\u00e6') s += L"\u0292a"; else if (c == L'\u00f8') s += L"\u0292b"; else if (c == L'\u00e5') s += L"\u0292c"; else s += c; }
    if (s.empty()) return "";
    DWORD f = LCMAP_SORTKEY | NORM_IGNORECASE | SORT_DIGITSASNUMBERS;
    int n = LCMapStringEx(L"en-US", f, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr, 0); if (n <= 0) return utf8(s);
    std::string k(n, 0); LCMapStringEx(L"en-US", f, s.c_str(), (int)s.size(), (LPWSTR)k.data(), n, nullptr, nullptr, 0); return k;
}
static wstring cleanDate(const wstring& d) { // ÅÅÅÅ, ÅÅÅÅ-MM eller ÅÅÅÅ-MM-DD
    size_t n = 0; while (n < d.size() && n < 10 && (n == 4 || n == 7 ? d[n] == L'-' : iswdigit(d[n]) != 0)) n++;
    n = n >= 10 ? 10 : n >= 7 ? 7 : n >= 4 ? 4 : 0; return d.substr(0, n) == L"0000" ? L"" : d.substr(0, n);
}
static void readTags(Meta& m) {
    const wchar_t* e = PathFindExtensionW(m.path.c_str());
    bool webm = isWebm(m.path), ogg = !_wcsicmp(e, L".ogg") || !_wcsicmp(e, L".oga") || !_wcsicmp(e, L".opus") || !_wcsicmp(e, L".flac");
    if (webm) m.title = webmTitle(m.path);
    if (webm || ogg) {
        HSTREAM s = BASS_StreamCreateFile(FALSE, m.path.c_str(), 0, 0, BASS_STREAM_DECODE | BASS_UNICODE);
        for (DWORD t : { (DWORD)(webm ? 0x15000 : BASS_TAG_OGG), (DWORD)0x15001 }) {
            if (!webm && t == 0x15001) break;
            const char* p = s ? BASS_ChannelGetTags(s, t) : nullptr;
            for (; p && *p; p += strlen(p) + 1) {
                if (!_strnicmp(p, "ARTIST=", 7) && m.artist.empty()) m.artist = wide(p + 7);
                if (!_strnicmp(p, "TITLE=", 6) && m.title.empty()) m.title = wide(p + 6);
                if (!_strnicmp(p, "DATE_RELEASED=", 14)) m.date = wide(p + 14);
                if ((!_strnicmp(p, "DATE=", 5) || !_strnicmp(p, "YEAR=", 5)) && m.date.empty()) m.date = wide(p + 5);
            }
        }
        if (s) BASS_StreamFree(s);
    } else {
        IPropertyStore* ps = nullptr;
        if (SUCCEEDED(SHGetPropertyStoreFromParsingName(m.path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&ps)))) {
            auto get = [&](const PROPERTYKEY& k, wstring& out) {
                PROPVARIANT v; PropVariantInit(&v); PWSTR s = nullptr;
                if (SUCCEEDED(ps->GetValue(k, &v)) && v.vt != VT_EMPTY && SUCCEEDED(PropVariantToStringAlloc(v, &s))) { out = s; CoTaskMemFree(s); }
                PropVariantClear(&v);
            };
            get(PKEY_Title, m.title); get(PKEY_Music_Artist, m.artist); get(PKEY_Media_Year, m.date);
            ps->Release();
        }
    }
    for (wstring* s : { &m.title, &m.artist }) for (auto& c : *s) if (c < 32) c = L' ';
    m.date = cleanDate(m.date);
    wstring name = PathFindFileNameW(m.path.c_str()); m.key = sortKey(m.title.empty() ? name.substr(0, name.find_last_of(L'.')) : m.title);
}

static void scanDir(const wstring& d, vector<Track>& out, int depth) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((d + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.cFileName[0] == L'.') continue;
        wstring p = d + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 8 && !(fd.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_SYSTEM))) scanDir(p, out, depth + 1);
        } else if (isAudio(fd.cFileName)) {
            Track t; t.path = p; t.mt = fileTime(fd.ftLastWriteTime);
            t.title = fd.cFileName; t.title.erase(t.title.find_last_of(L'.'));
            out.push_back(std::move(t));
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

struct Cached { u64 mt; wstring date, title, artist; };

static void worker() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    std::unordered_map<wstring, Cached> index;
    {
        std::string s; readFile(dir + L"bibliotek.tsv", s);
        size_t a = 0;
        while (a < s.size()) {
            size_t b = s.find('\n', a); if (b == std::string::npos) b = s.size();
            wstring l = wide(s.data() + a, (int)(b - a)); a = b + 1;
            size_t t1 = l.find(L'\t'), t2 = l.find(L'\t', t1 + 1), t3 = l.find(L'\t', t2 + 1);
            size_t t4 = t3 == wstring::npos ? t3 : l.find(L'\t', t3 + 1);
            if (t1 == wstring::npos || t2 == wstring::npos || t4 == wstring::npos) continue; // eldre format leses på nytt
            index[l.substr(0, t1)] = { _wcstoui64(l.c_str() + t1 + 1, nullptr, 10), l.substr(t2 + 1, t3 - t2 - 1), l.substr(t3 + 1, t4 - t3 - 1), l.substr(t4 + 1) };
        }
    }
    // Miniatyrer ligger etter hverandre i én fil med faste plasser: 8 byte nøkkel + 48x48 BGR.
    const long REC = 8 + TH * TH * 3;
    std::unordered_map<u64, long> slots; long count = 0;
    FILE* tf = _wfopen((dir + L"cover.cache").c_str(), L"r+b");
    if (!tf) tf = _wfopen((dir + L"cover.cache").c_str(), L"w+b");
    if (tf) {
        fseek(tf, 0, SEEK_END); count = ftell(tf) / REC;
        for (long i = 0; i < count; i++) { u64 k; fseek(tf, i * REC, SEEK_SET); if (fread(&k, 8, 1, tf) == 1) slots[k] = i; }
    }

    vector<std::pair<wstring, u64>> todo; size_t todoAt = 0; bool indexDirty = false;
    auto* batch = new vector<Meta>;
    auto saveIndex = [&] {
        std::string s;
        for (auto& [p, c] : index) s += utf8(p + L"\t" + std::to_wstring(c.mt) + L"\t" + c.date + L"\t" + c.title + L"\t" + c.artist) + "\n";
        writeFile(dir + L"bibliotek.tsv", s); indexDirty = false;
    };

    for (;;) {
        Job j{ -1, 0, L"", 0 };
        {
            std::unique_lock<std::mutex> l(mx);
            cv.wait(l, [&] { return quitting || !jobs.empty() || todoAt < todo.size(); });
            if (quitting) break;
            if (!jobs.empty()) { j = std::move(jobs.front()); jobs.pop_front(); if (j.type == 2) inflight = hashKey(j.path, j.mt); }
        }
        if (j.type == 0) {
            auto* v = new vector<Track>; scanDir(j.path, *v, 0);
            todo.clear(); todoAt = 0; batch->clear();
            for (auto& t : *v) {
                auto it = index.find(t.path);
                if (it != index.end() && it->second.mt == t.mt) { if (!it->second.title.empty()) t.title = it->second.title; t.artist = it->second.artist; t.date = it->second.date; }
                else todo.push_back({ t.path, t.mt });
                t.key = sortKey(t.title);
            }
            if (!PostMessage(hwnd, WM_SCAN, 0, (LPARAM)v)) delete v;
        } else if (j.type == 3) {
            auto* v = new vector<Meta>(1); (*v)[0].path = j.path; readTags((*v)[0]);
            if (!PostMessage(hwnd, WM_META, 0, (LPARAM)v)) delete v;
        } else if (j.type == 1) {
            auto* m = new CoverMsg{ j.gen, loadCover(j.path) };
            if (!PostMessage(hwnd, WM_COVER, 0, (LPARAM)m)) delete m;
        } else if (j.type == 2) {
            u64 key = hashKey(j.path, j.mt); auto* m = new ThumbMsg{ key, {} };
            vector<BYTE> rec(REC); auto it = slots.find(key);
            if (it != slots.end() && !fseek(tf, it->second * REC, SEEK_SET) && fread(rec.data(), REC, 1, tf) == 1) {
                m->img.w = m->img.h = TH; m->img.px.resize(TH * TH);
                for (int i = 0; i < TH * TH; i++) { BYTE* c = &rec[8 + i * 3]; m->img.px[i] = 0xff000000u | c[2] << 16 | c[1] << 8 | c[0]; }
            } else {
                m->img = square(loadCover(j.path), TH);
                if (tf && !m->img.px.empty()) {
                    memcpy(rec.data(), &key, 8);
                    for (int i = 0; i < TH * TH; i++) { uint32_t c = m->img.px[i]; rec[8 + i * 3] = c; rec[9 + i * 3] = c >> 8; rec[10 + i * 3] = c >> 16; }
                    if (!fseek(tf, count * REC, SEEK_SET) && fwrite(rec.data(), REC, 1, tf) == 1) slots[key] = count++;
                    fflush(tf);
                }
            }
            if (!PostMessage(hwnd, WM_THUMB, 0, (LPARAM)m)) delete m;
        } else if (todoAt < todo.size()) {
            Meta m; m.path = todo[todoAt].first; readTags(m);
            index[m.path] = { todo[todoAt].second, m.date, m.title, m.artist }; indexDirty = true; todoAt++;
            batch->push_back(std::move(m));
            if (batch->size() >= 60 || todoAt == todo.size()) {
                if (!PostMessage(hwnd, WM_META, 0, (LPARAM)batch)) delete batch;
                batch = new vector<Meta>;
            }
            if (todoAt == todo.size()) saveIndex();
        }
    }
    if (indexDirty) saveIndex();
    if (tf) fclose(tf);
    delete batch;
    MFShutdown(); CoUninitialize();
}
static void post(Job j) {
    { std::lock_guard<std::mutex> l(mx); if (j.type == 1) std::erase_if(jobs, [](const Job& x) { return x.type == 1; }); if (j.type == 2) jobs.push_back(std::move(j)); else jobs.push_front(std::move(j)); }
    cv.notify_one();
}

#include "spotify.h"
#include "ko.h"

// ---------------------------------------------------------------- tilstand
static vector<Track> tracks; static vector<int> view; // view = treff i søk
static vector<int> order; static int opos = -1;       // avspillingsrekkefølge
static std::unordered_map<wstring, int> pathIx; static std::deque<wstring> oQueue; static vector<wstring> oPlayed; // egen musikk: låter lagt i kø, og spilt i denne økten
static bool fromQ = false, heard = false; static int anchorT = -1; // fromQ = låten kom fra køen, så plassen i rekkefølgen (opos) står stille
static int cur = -1; static HSTREAM stream; static double length_ = 0; static bool playing = false;
static Remote rem; static bool rs = false; static Image coverLocal, coverRemote; // rs = spilleren viser og styrer Spotify
static vector<QItem> sPlayed, sNext; static QItem sCur; static vector<QItem> sOther[2], tRows; static int tShuf = -1, tRep = -1; static std::unordered_map<wstring, Image> tImg; // TIDAL: kø lest fra vinduet, og cover for spilte låter
static const wchar_t* svcName() { return rem.svc ? L"TIDAL" : L"Spotify"; }
static void noRemote() { int k = rem.svc; rem = {}; rem.svc = k; }
static QItem tidalItem(const wstring& t, const wstring& a) { QItem q; q.uri = L"tidal:" + t + L"\t" + a; q.name = t; q.artist = a; return q; }
static wstring sContext; static int sState = 0; static double askedAt = 0; // Spotify: økt og kø (sState 1 = lest, 2 = feilet, 3 = mangler)
struct SRow { int type; float y, h; const QItem* q; wstring head; int t = -1, n = 0; }; static vector<SRow> srows; static double jumpAt = -9, queueAt = -9, songAt = -9, shufAt = 0; static bool shufWant = false;
static int remVol = -1; static float volY0 = 0, volY1 = 1; static double volAsked = -9, volSet = -9; // egen musikk bruker cfg.volume
static float sNowY = 0; // type 0 overskrift, 1 spilt, 2 nå, 3 kommer, 4 egen kø, 5 spilleliste, 6 egen rekkefølge, 7 sang i åpnet spilleliste. t = egen låt, n = plass
static vector<QItem> sLists[2]; static int lState[2] = {}; static double listAt = -99; // spillelister: 0 leser, 1 lest, 2 feilet
static QItem plOpen; static vector<QItem> plRows; static int plState = 0; static bool plBusy = false, plEnd = false; static float plScroll = 0; // åpnet spilleliste: sangene i den, og om TIDAL kan ha flere
static wstring pending; // fil som skal åpnes når mappen er lest
static bool scanned = false; static u64 folderTime = 0;
static int coverGen = 0; static Image cover; static D2D1_COLOR_F accent{ 1, 1, 1, 1 };
static std::mt19937 rng{ std::random_device{}() };

static float scale_ = 1; static RECT work;
static float pv = 0, dv = 0; static bool panelOpen = false, dopen = false; static int tabs[2] = { 1, 0 }; static bool setOpen = false; // sist brukte fane for egen musikk og for Spotify/TIDAL
enum { TAB_QUEUE, TAB_LIST, TAB_SET }; static int curTab() { return setOpen ? TAB_SET : tabs[rs]; }
static bool ownList() { return !rs && tabs[0] == TAB_LIST; }
static bool inList() { return rs && curTab() == TAB_LIST && !plOpen.uri.empty(); }
static float scroll = 0, scrollTo = 0; static int sel = -1; static wstring query;
static bool dirty = true, panelDirty = false, hiddenFs = false, dialog = false;
static double leftAt = 0, holdUntil = 0, flashUntil = 0; static wstring flash;
static float mxp = -1, myp = -1; static bool mouseIn = false; static int drag = 0; static double seekTo = 0;
static double driftT = 0, lastT = 0; static float marquee = 0; static int lastPx = -1; static HWND prevFg; static bool lostFocus = false; // fokus forsvant mens TuneBar trykket i TIDAL
static UINT tickMs = 0;

enum { H_NONE, H_SHUF, H_PREV, H_PLAY, H_NEXT, H_REP, H_GEAR, H_SEEK, H_TITLE, H_TAB, H_ADD, H_DEL, H_SEARCH, H_SORT, H_SOURCE, H_ROW, H_SROW, H_VSLIDE, H_SCROLL, H_SET, H_BACK, H_PLAYALL };
struct Hit { int id; D2D1_RECT_F r; int arg; };
static vector<Hit> hits; static Hit hotHit{ H_NONE, {}, 0 };

static double now() { static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }(); LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart / f.QuadPart; }
static float ease(float t) { t = 1 - t; return 1 - t * t * t; }

// ---------------------------------------------------------------- innstillinger
static void saveCfg() {
    if (cur >= 0 && !tracks[cur].ext) { cfg.last = tracks[cur].path; cfg.pos = stream ? BASS_ChannelBytes2Seconds(stream, BASS_ChannelGetPosition(stream, BASS_POS_BYTE)) : 0; }
    char b[512];
    snprintf(b, sizeof b, "posisjon=%.1f\nlyd=%d\nshuffle=%d\ngjenta=%d\ncoverbakgrunn=%d\nbevegelse=%d\nalltidsynlig=%d\nmedietaster=%d\nplassering=%d\nsortering=%d\nsynkende=%d\nspotify=%d\n",
        cfg.pos, cfg.volume, cfg.shuffle, cfg.repeat, cfg.coverBg, cfg.drift, cfg.always, cfg.keys, cfg.align, cfg.sort, cfg.desc, cfg.spotify);
    writeFile(dir + L"tunebar.ini", "sprak=" + utf8(kLang[lang_].code) + "\nmappe=" + utf8(cfg.folder) + "\nsiste=" + utf8(cfg.last) + "\n" + b);
}
static void loadCfg() {
    std::string s; readFile(dir + L"tunebar.ini", s);
    if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) s.erase(0, 3);
    size_t a = 0;
    while (a < s.size()) {
        size_t b = s.find('\n', a); if (b == std::string::npos) b = s.size();
        std::string l = s.substr(a, b - a); a = b + 1;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        size_t q = l.find('='); if (q == std::string::npos) continue;
        std::string k = l.substr(0, q), v = l.substr(q + 1); int n = atoi(v.c_str());
        if (k == "sprak") { for (int i = 0; i < kLangs; i++) if (wide(v.c_str()) == kLang[i].code) lang_ = i; }
        else if (k == "mappe") cfg.folder = wide(v.c_str()); else if (k == "siste") cfg.last = wide(v.c_str());
        else if (k == "posisjon") cfg.pos = atof(v.c_str()); else if (k == "lyd") cfg.volume = std::clamp(n, 0, 100);
        else if (k == "volum") { n = std::clamp(n, 0, 100); cfg.volume = n ? std::max(1, (int)std::lround(n * n / 100.)) : 0; } // eldre utgaver brukte en annen kurve; lydstyrken blir den samme
        else if (k == "shuffle") cfg.shuffle = n; else if (k == "gjenta") cfg.repeat = std::clamp(n, 0, 2);
        else if (k == "coverbakgrunn") cfg.coverBg = n; else if (k == "bevegelse") cfg.drift = n;
        else if (k == "alltidsynlig") cfg.always = n; else if (k == "medietaster") cfg.keys = n;
        else if (k == "sortering") cfg.sort = std::clamp(n, 0, 2); else if (k == "synkende") cfg.desc = n; else if (k == "spotify") cfg.spotify = n;
        else if (k == "plassering") cfg.align = std::clamp(n, 0, 2);
    }
    if (cfg.folder.empty()) { PWSTR p; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Music, 0, nullptr, &p))) { cfg.folder = p; CoTaskMemFree(p); } }
}
static const wchar_t* kRun = REG L"Microsoft\\Windows\\CurrentVersion\\Run";
static bool autostart() { return RegGetValueW(HKEY_CURRENT_USER, kRun, L"TuneBar", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS; }
static void setAutostart(bool on) {
    if (on) { wstring v = L"\"" + dir + L"TuneBar.exe\""; RegSetKeyValueW(HKEY_CURRENT_USER, kRun, L"TuneBar", REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2); }
    else RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"TuneBar");
}
// Programmet het Strek før. Første start tar over innstillinger, autostart og filtyper derfra, og fjerner det gamle.
static void takeOver() {
    wstring oldIni = dir + L"strek.ini", ini = dir + L"tunebar.ini", oldExe = dir + L"Strek.exe";
    if (!PathFileExistsW(oldIni.c_str()) || PathFileExistsW(ini.c_str())) return;
    if (HWND o = FindWindowW(GAMMEL L"Window", nullptr)) { // den gamle lagrer innstillingene når den lukkes
        DWORD pid = 0; GetWindowThreadProcessId(o, &pid); HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
        PostMessageW(o, WM_CLOSE, 0, 0); bool gone = h && WaitForSingleObject(h, 8000) == WAIT_OBJECT_0; if (h) CloseHandle(h);
        if (!gone) { CopyFileW(oldIni.c_str(), ini.c_str(), TRUE); return; }
    }
    if (!MoveFileW(oldIni.c_str(), ini.c_str())) return;
    if (RegGetValueW(HKEY_CURRENT_USER, kRun, L"Strek", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS) { setAutostart(true); if (autostart()) RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"Strek"); }
    DeleteFileW(oldExe.c_str()); DeleteFileW((dir + L"Strek.gammel.exe").c_str());
}
// Er mappen flyttet eller fått nytt navn, peker autostart og filtyper på et program som ikke finnes lenger. Da rettes de hit.
static bool deadLink(const wchar_t* key, const wchar_t* val) {
    wchar_t b[2048]; DWORD n = sizeof b; if (RegGetValueW(HKEY_CURRENT_USER, key, val, RRF_RT_REG_SZ, nullptr, b, &n) != ERROR_SUCCESS || b[0] != L'"') return false;
    wstring p = b + 1; size_t q = p.find(L'"'); return q != wstring::npos && !PathFileExistsW(p.substr(0, q).c_str());
}
static void repairLinks() {
    if (deadLink(kRun, L"TuneBar")) setAutostart(true);
    for (auto k : { REG L"Classes\\Applications\\Strek.exe\\shell\\open\\command", REG L"Classes\\Applications\\TuneBar.exe\\shell\\open\\command" }) if (deadLink(k, nullptr)) {
        wstring v = L"\"" + dir + L"TuneBar.exe\" \"%1\""; RegSetKeyValueW(HKEY_CURRENT_USER, k, nullptr, REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2);
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
}
static void setKeys(bool on) {
    for (int i = 1; i <= 3; i++) UnregisterHotKey(hwnd, i);
    if (!on) return;
    RegisterHotKey(hwnd, 1, MOD_NOREPEAT, VK_MEDIA_PLAY_PAUSE);
    RegisterHotKey(hwnd, 2, MOD_NOREPEAT, VK_MEDIA_NEXT_TRACK);
    RegisterHotKey(hwnd, 3, MOD_NOREPEAT, VK_MEDIA_PREV_TRACK);
}

// ---------------------------------------------------------------- avspilling
static void makeCoverBitmaps(); static void pickAccent();
static double localPos() { return stream ? BASS_ChannelBytes2Seconds(stream, BASS_ChannelGetPosition(stream, BASS_POS_BYTE)) : 0; }
static double position() { return rs ? std::min(rem.len, rem.pos + (rem.playing ? now() - rem.at : 0)) : localPos(); }
static double duration() { return rs ? rem.len : length_; }
static bool active() { return rs ? rem.playing : playing; }
static void showCurrent(); static void buildSpotify(); static void askLists();
static double ownUntil = 0;
static void setSource(bool spotify) {
    if (rs == spotify) return;
    rs = spotify; marquee = 0; drag = 0; cover = rs ? coverRemote : coverLocal; makeCoverBitmaps(); pickAccent(); dirty = true;
    buildSpotify(); if (dopen) showCurrent();
    if (rs) { askQueue(true); volAsked = -9; if (dopen && curTab() == TAB_LIST) askLists(); }
}
static void setTick() {
    UINT ms = pv > 0 || panelOpen ? (cfg.drift && cfg.coverBg && active() && !cover.px.empty() && pv > 0 ? 33 : 100) : 500;
    if (ms != tickMs) { tickMs = ms; SetTimer(hwnd, 1, ms, nullptr); }
}
static void applyVolume() { if (stream) { BASS_ChannelSetAttribute(stream, BASS_ATTRIB_VOL, cfg.volume / 100.f); } }
static void CALLBACK onEnd(HSYNC, DWORD ch, DWORD, void*) { PostMessage(hwnd, WM_ENDED, ch, 0); }

static void setPlaying(bool p) {
    if (!stream) p = false;
    if (p) { if (rem.playing) sendRemote(R_PAUSE); setSource(false); } // aldri to kilder samtidig
    if (p) { heard = true; BASS_Start(); BASS_ChannelPlay(stream, FALSE); }
    else if (stream) { BASS_ChannelPause(stream); BASS_Pause(); } // stopper også lydenheten, så CPU går til null
    playing = p; dirty = true; setTick();
}
static bool load(int i, bool start, double pos = 0) {
    if (stream) { BASS_StreamFree(stream); stream = 0; }
    if (heard && cur >= 0 && cur < (int)tracks.size() && cur != i) { oPlayed.push_back(tracks[cur].path); if (oPlayed.size() > 200) oPlayed.erase(oPlayed.begin()); }
    heard = false; cur = i; length_ = 0; marquee = 0; dirty = true;
    stream = BASS_StreamCreateFile(FALSE, tracks[i].path.c_str(), 0, 0, BASS_UNICODE);
    if (!stream) { playing = false; return false; }
    length_ = BASS_ChannelBytes2Seconds(stream, BASS_ChannelGetLength(stream, BASS_POS_BYTE));
    BASS_ChannelSetSync(stream, BASS_SYNC_END, 0, onEnd, nullptr);
    applyVolume();
    if (pos > 0 && pos < length_ - 2) BASS_ChannelSetPosition(stream, BASS_ChannelSeconds2Bytes(stream, pos), BASS_POS_BYTE);
    post({ 1, ++coverGen, tracks[i].path, 0 });
    setPlaying(start); if (!rs && tabs[0] == TAB_QUEUE) { buildSpotify(); if (dopen) showCurrent(); }
    return true;
}
static void keepAnchor() { anchorT = fromQ && opos >= 0 && opos < (int)order.size() ? order[opos] : -1; }
static void buildOrder() {
    order.resize(tracks.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
    int c = anchorT >= 0 ? anchorT : cur; anchorT = -1;
    if (cfg.shuffle) {
        std::shuffle(order.begin(), order.end(), rng);
        if (c >= 0) std::iter_swap(order.begin(), std::find(order.begin(), order.end(), c));
        opos = c >= 0 ? 0 : -1;
    } else opos = c;
}
static void step(int d, bool automatic) {
    if (tracks.empty()) return;
    if (d < 0 && stream && BASS_ChannelBytes2Seconds(stream, BASS_ChannelGetPosition(stream, BASS_POS_BYTE)) > 3) {
        BASS_ChannelSetPosition(stream, 0, BASS_POS_BYTE); dirty = true; return;
    }
    bool start = playing || automatic;
    while (d > 0 && !oQueue.empty()) { // køen går foran resten av mappen
        auto it = pathIx.find(oQueue.front()); oQueue.pop_front();
        if (it != pathIx.end()) { fromQ = true; if (load(it->second, start)) { saveCfg(); return; } }
    }
    for (int tries = 0; tries < 20; tries++) { // hopper over filer som ikke kan åpnes
        int n = d < 0 && fromQ && opos >= 0 ? opos : opos + d; // forrige fra en kølåt = tilbake til mappen
        if (n >= (int)order.size()) {
            if (automatic && cfg.repeat == 0) { setPlaying(false); if (stream) BASS_ChannelSetPosition(stream, 0, BASS_POS_BYTE); return; }
            if (cfg.shuffle) {
                int last = cur; std::shuffle(order.begin(), order.end(), rng);
                if (order.size() > 1 && order[0] == last) std::swap(order[0], order.back());
            }
            n = 0;
        }
        if (n < 0) n = (int)order.size() - 1;
        opos = n; fromQ = false;
        if (load(order[n], start)) { saveCfg(); return; }
    }
    flash = tx(TX_NO_PLAYABLE); flashUntil = now() + 3;
}
static void playTrack(int i) {
    if (cfg.shuffle) { // flytt låten hit i rekkefølgen, så resten av runden beholdes
        int at = (int)(std::find(order.begin(), order.end(), i) - order.begin());
        if (at != opos) {
            order.erase(order.begin() + at); if (at < opos) opos--;
            order.insert(order.begin() + ++opos, i);
        }
    } else opos = i;
    fromQ = false; if (load(i, true)) saveCfg();
    else { flash = tx(TX_CANT_PLAY); flashUntil = now() + 3; }
}
static void playAside(int i) { // spiller en låt uten å miste plassen i mappen
    fromQ = true; if (load(i, true)) saveCfg(); else { flash = tx(TX_CANT_PLAY); flashUntil = now() + 3; }
}
static void toggle() {
    if (!stream) step(1, true); else setPlaying(!playing);
}
// Knapper og medietaster styrer den kilden som vises.
static void uiToggle() { if (rs) sendRemote(R_TOGGLE); else toggle(); }
static void uiStep(int d) { if (rs) sendRemote(d > 0 ? R_NEXT : R_PREV); else step(d, false); }

// ---------------------------------------------------------------- liste
static float topY() { return ownList() ? TOP : inList() ? HEAD + 34 : HEAD; }
static float viewH() { return LH - topY(); }
static float contentH() { return !ownList() ? (srows.empty() ? 0 : srows.back().y + srows.back().h + 6) : view.size() * ROW; }
static float maxScroll() { return std::max(0.f, contentH() - viewH()); }
static float barH() { return std::max(24.f, viewH() * viewH() / std::max(1.f, contentH())); }
// Som i Spotify: spilt i denne økten, spilles nå, lagt i kø, og resten av spillelisten.
static void buildSpotify() {
    srows.clear(); float y = 0; sNowY = 0;
    if (!rs) { // egen musikk: spilt, nå, lagt i kø, og det som kommer i mappen
        auto head = [&](wstring t) { srows.push_back({ 0, y, 26, nullptr, t }); y += 26; };
        auto row = [&](int type, int t, int n) { srows.push_back({ type, y, ROW, nullptr, L"", t, n }); y += ROW; };
        auto at = [](const wstring& p) { auto it = pathIx.find(p); return it == pathIx.end() || it->second >= (int)tracks.size() ? -1 : it->second; };
        bool h = false; for (auto& p : oPlayed) if (int t = at(p); t >= 0) { if (!h) head(tx(TX_PLAYED)); h = true; row(1, t, 0); } if (h) sNowY = y - ROW;
        if (cur >= 0 && cur < (int)tracks.size()) { head(tx(TX_NOW)); row(2, cur, 0); }
        h = false; for (size_t k = 0; k < oQueue.size(); k++) if (int t = at(oQueue[k]); t >= 0) { if (!h) head(tx(TX_NEXT_QUEUE)); h = true; row(4, t, (int)k); }
        int n = (int)order.size(), left = std::min(100, cfg.shuffle || cfg.repeat == 0 ? n - 1 - opos : n - 1); h = false;
        for (int k = 1; k <= left; k++) { int p = (opos + k) % n; if (order[p] >= (int)tracks.size()) continue; if (!h) head(tx(TX_NEXT_FROM, PathFindFileNameW(cfg.folder.c_str()))); h = true; row(6, order[p], p); }
        return;
    }
    if (tabs[1] == TAB_LIST && !plOpen.uri.empty()) {
        for (auto& q : plRows) { srows.push_back({ 7, y, ROW, &q, L"" }); y += ROW; }
        if (plState == 1 && plBusy) srows.push_back({ 0, y, 26, nullptr, tx(TX_S_READING) }); else if (plState == 1 && plEnd && rem.svc && plRows.size() == 50 && _wtoi(plOpen.artist.c_str()) > 50) srows.push_back({ 0, y, 26, nullptr, tx(TX_S_MORE) });
        return;
    }
    if (tabs[1] == TAB_LIST) { for (auto& q : sLists[rem.svc]) { srows.push_back({ 5, y, ROW, &q, L"" }); y += ROW; } return; }
    auto head = [&](wstring t) { srows.push_back({ 0, y, 26, nullptr, t }); y += 26; };
    auto row = [&](int type, const QItem& q) { srows.push_back({ type, y, ROW, &q, L"" }); y += ROW; };
    if (!sPlayed.empty()) { head(tx(TX_PLAYED)); for (auto& q : sPlayed) row(1, q); sNowY = y - ROW; } // siste spilte skimtes over
    if (!sCur.uri.empty()) { head(tx(TX_NOW)); row(2, sCur); }
    for (int k = 0; k < 2; k++) {
        bool first = true;
        for (auto& q : sNext) if ((q.provider == L"queue") == (k == 0)) { if (first) head(k == 0 ? wstring(tx(TX_NEXT_QUEUE)) : sContext.empty() ? wstring(tx(TX_NEXT)) : tx(TX_NEXT_FROM, sContext)); first = false; row(3, q); }
    }
    if (rem.svc == 1 && sNext.empty()) head(tx(TX_TIDAL_HINT));
}
static void closeList(bool stay = true) { if (plOpen.uri.empty()) return; plOpen = {}; plRows.clear(); plBusy = plEnd = false; buildSpotify(); if (stay) scroll = scrollTo = std::clamp(plScroll, 0.f, maxScroll()); dirty = true; }
template <class T> static void spawn(DWORD(WINAPI* f)(void*), T* p) { HANDLE t = CreateThread(nullptr, 0, f, p, 0, nullptr); if (t) CloseHandle(t); else delete p; }
static void openList(const QItem& q) { QItem c = q; plScroll = scrollTo; plOpen = c; plRows.clear(); plState = 0; plBusy = plEnd = false; scroll = scrollTo = 0; buildSpotify(); dirty = true; spawn(songsThread, new QItem(c)); if (rem.svc) { TidalCmd o; o.id = T_OPEN; o.name = c.uri; tidalCmd(o); } } // TIDAL gjør siden klar, så en sang starter raskere
static void moreSongs() { // TIDALs åpne side gir bare de 50 første; resten leses fra vinduet når brukeren blar ned
    if (!inList() || !rem.svc || plState != 1 || plBusy || plEnd || plRows.size() < 50 || scrollTo < maxScroll() - ROW * 20) return;
    plBusy = true; buildSpotify(); dirty = true; TidalCmd c; c.id = T_MORE; c.name = plOpen.uri; c.n = (int)plRows.size(); tidalCmd(c);
}
static void askLists() { listAt = now(); if (rem.svc) tidalCmd({ T_LISTS }); else askSpotifyLists(); }
static void filter() {
    view.clear(); vector<wstring> words; wstring q = lower(query); size_t a = 0;
    while (a < q.size()) { size_t b = q.find(L' ', a); if (b == wstring::npos) b = q.size(); if (b > a) words.push_back(q.substr(a, b - a)); a = b + 1; }
    for (int i = 0; i < (int)tracks.size(); i++) {
        if (!words.empty()) {
            wstring h = lower(tracks[i].title + L"\n" + tracks[i].artist); bool ok = true;
            for (auto& w : words) if (h.find(w) == wstring::npos) { ok = false; break; }
            if (!ok) continue;
        }
        view.push_back(i);
    }
    scrollTo = std::clamp(scrollTo, 0.f, maxScroll()); scroll = std::clamp(scroll, 0.f, maxScroll());
    dirty = true;
}
static void showCurrent() {
    if (!ownList()) { scroll = scrollTo = std::clamp(sNowY, 0.f, maxScroll()); return; }
    auto it = std::find(view.begin(), view.end(), cur);
    if (it != view.end()) scroll = scrollTo = std::clamp((it - view.begin()) * ROW - viewH() / 2 + ROW / 2, 0.f, maxScroll());
}
static void resort() {
    keepAnchor(); int n = (int)tracks.size(); vector<int> ix(n), to(n); for (int i = 0; i < n; i++) ix[i] = i;
    std::sort(ix.begin(), ix.end(), [](int x, int y) {
        const Track &a = tracks[x], &b = tracks[y]; int c = 0;
        if (cfg.sort == 1) c = a.mt < b.mt ? -1 : a.mt > b.mt;
        if (cfg.sort == 2) { if (a.date.empty() != b.date.empty()) return b.date.empty(); c = a.date.compare(b.date); } // uten dato havner sist
        if (cfg.sort == 0) c = a.key.compare(b.key);
        if (c) return cfg.desc ? c > 0 : c < 0;
        c = a.key.compare(b.key); return c ? c < 0 : a.path < b.path;
    });
    vector<Track> t(n); for (int i = 0; i < n; i++) { to[ix[i]] = i; t[i] = std::move(tracks[ix[i]]); }
    tracks.swap(t); if (cur >= 0) cur = to[cur]; if (anchorT >= 0) anchorT = to[anchorT];
    pathIx.clear(); for (int i = 0; i < n; i++) pathIx[tracks[i].path] = i;
    if (cfg.shuffle) for (int& o : order) o = to[o]; else buildOrder(); // en påbegynt shuffle-runde beholdes
    anchorT = -1; sel = -1; filter(); if (!rs) buildSpotify();
}
static void openFile(const wstring& p) {
    int i = -1; for (int k = 0; k < (int)tracks.size(); k++) if (!_wcsicmp(tracks[k].path.c_str(), p.c_str())) { i = k; break; }
    if (i < 0) {
        WIN32_FILE_ATTRIBUTE_DATA d; if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d) || d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { flash = tx(TX_FILE_MISSING); flashUntil = now() + 3; return; }
        Track t; t.path = p; t.mt = fileTime(d.ftLastWriteTime); t.title = PathFindFileNameW(p.c_str()); size_t e = t.title.find_last_of(L'.'); if (e != wstring::npos && e) t.title.erase(e);
        t.key = sortKey(t.title); t.ext = true; tracks.push_back(t); order.push_back((int)tracks.size() - 1); resort();
        for (int k = 0; k < (int)tracks.size(); k++) if (tracks[k].path == p) i = k;
        post({ 3, 0, p, 0 });
    }
    playTrack(i); if (dopen) showCurrent();
}
static u64 folderStamp() {
    WIN32_FILE_ATTRIBUTE_DATA d; return GetFileAttributesExW(cfg.folder.c_str(), GetFileExInfoStandard, &d) ? fileTime(d.ftLastWriteTime) : 0;
}
static void rescan() { folderTime = folderStamp(); post({ 0, 0, cfg.folder, 0 }); }
static bool langOpen = false; // språklisten vises i stedet for innstillingene
static void setDrawer(bool on) {
    langOpen = false;
    if (on == dopen) return;
    dopen = on; dirty = true;
    if (on) {
        if (folderStamp() != folderTime) rescan();
        if (rs) askQueue(false);
        query.clear(); sel = -1; buildSpotify(); filter(); showCurrent(); if (rs && curTab() == TAB_LIST) askLists();
        prevFg = GetForegroundWindow(); SetForegroundWindow(hwnd); SetFocus(hwnd);
    } else if (GetForegroundWindow() == hwnd && prevFg && IsWindow(prevFg)) SetForegroundWindow(prevFg);
}

// ---------------------------------------------------------------- tegning
static ID2D1Factory* d2; static IDWriteFactory* dw; static ID2D1DCRenderTarget* rt; static ID2D1SolidColorBrush* br;
static ID2D1Bitmap *bmCover, *bmBlur;
static IDWriteTextFormat *fTitle, *fSub, *fRow, *fRowSub, *fIcon, *fIconS, *fCenter, *fRight;
static HDC mdc; static HBITMAP dib; static uint32_t* bits; static int bw, bh;
struct Thumb { ID2D1Bitmap* b; unsigned used; };
static std::unordered_map<u64, Thumb> thumbs; static unsigned frame = 0;

static ID2D1Bitmap* bitmap(const Image& im) {
    ID2D1Bitmap* b = nullptr; if (im.px.empty()) return b;
    D2D1_BITMAP_PROPERTIES p{ { DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED }, 96, 96 };
    rt->CreateBitmap(D2D1::SizeU(im.w, im.h), im.px.data(), im.w * 4, p, &b); return b;
}
static void makeCoverBitmaps() {
    release(bmCover); release(bmBlur); if (cover.px.empty() || !rt) return;
    bmCover = bitmap(cover);
    Image s = square(cover, 20), o = s;
    for (int y = 0; y < 20; y++) for (int x = 0; x < 20; x++) {
        int r = 0, g = 0, b = 0, n = 0;
        for (int j = std::max(0, y - 2); j <= std::min(19, y + 2); j++) for (int i = std::max(0, x - 2); i <= std::min(19, x + 2); i++) { uint32_t c = s.px[j * 20 + i]; r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; n++; }
        o.px[y * 20 + x] = 0xff000000u | (r / n) << 16 | (g / n) << 8 | (b / n);
    }
    bmBlur = bitmap(o);
}
static void pickAccent() {
    accent = { 0.92f, 0.92f, 0.95f, 1 }; if (cover.px.empty()) return;
    Image s = square(cover, 32); double r = 0, g = 0, b = 0, w = 0;
    for (uint32_t c : s.px) {
        double R = (c >> 16 & 255) / 255., G = (c >> 8 & 255) / 255., B = (c & 255) / 255., hi = std::max({ R, G, B }), lo = std::min({ R, G, B }), k = (hi - lo) * hi;
        r += R * k; g += G * k; b += B * k; w += k;
    }
    if (w < 20) return; // nesten uten farge
    r /= w; g /= w; b /= w; double m = std::max({ r, g, b, 0.01 });
    auto f = [&](double v) { return (float)(v / m * 0.72 + 0.28); };
    accent = { f(r), f(g), f(b), 1 };
}
static IDWriteTextFormat* format(const wchar_t* fam, float size, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT al) {
    IDWriteTextFormat* f = nullptr; dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &f);
    f->SetTextAlignment(al); f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER); f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteInlineObject* e = nullptr; dw->CreateEllipsisTrimmingSign(f, &e); DWRITE_TRIMMING t{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 }; f->SetTrimming(&t, e); release(e);
    return f;
}
static void initGfx() {
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw);
    IDWriteFontCollection* fc = nullptr; UINT32 ix; BOOL has = FALSE; dw->GetSystemFontCollection(&fc);
    if (fc) { fc->FindFamilyName(L"Segoe Fluent Icons", &ix, &has); release(fc); }
    const wchar_t *ui = L"Segoe UI", *ic = has ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    auto C = DWRITE_TEXT_ALIGNMENT_CENTER, L = DWRITE_TEXT_ALIGNMENT_LEADING;
    fTitle = format(ui, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, C); fSub = format(ui, 11, DWRITE_FONT_WEIGHT_NORMAL, C);
    fRow = format(ui, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, L); fRowSub = format(ui, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, L);
    fCenter = format(ui, 12, DWRITE_FONT_WEIGHT_SEMI_BOLD, C); fRight = format(ui, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    fIcon = format(ic, 15, DWRITE_FONT_WEIGHT_NORMAL, C); fIconS = format(ic, 12, DWRITE_FONT_WEIGHT_NORMAL, C);
}
static void layout() { // skjermstørrelse eller DPI er endret
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    scale_ = GetDpiForWindow(hwnd) / 96.f;
    int w = (int)std::lround(W * scale_), h = (int)std::ceil((PH + LH) * scale_) + 2;
    if (w != bw || h != bh) {
        for (auto& t : thumbs) release(t.second.b);
        thumbs.clear(); release(bmCover); release(bmBlur); release(br); release(rt);
        if (!mdc) mdc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
        HBITMAP nb = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
        SelectObject(mdc, nb); if (dib) DeleteObject(dib); dib = nb; bw = w; bh = h;
        D2D1_RENDER_TARGET_PROPERTIES p{ D2D1_RENDER_TARGET_TYPE_SOFTWARE, { DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED }, 96 * scale_, 96 * scale_, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT };
        d2->CreateDCRenderTarget(&p, &rt); rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &br);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        makeCoverBitmaps();
    }
    dirty = true;
}

static D2D1_COLOR_F white(float a) { return { 1, 1, 1, a }; }
static D2D1_COLOR_F black(float a) { return { 0, 0, 0, a }; }
static void fill(D2D1_RECT_F r, D2D1_COLOR_F c, float rad = 0) { br->SetColor(c); if (rad) rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), br); else rt->FillRectangle(r, br); }
static void text(const wstring& s, IDWriteTextFormat* f, D2D1_RECT_F r, D2D1_COLOR_F c) { br->SetColor(c); rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, br, D2D1_DRAW_TEXT_OPTIONS_CLIP); }
static bool in(const D2D1_RECT_F& r) { return mouseIn && mxp >= r.left && mxp < r.right && myp >= r.top && myp < r.bottom; }
static bool hit(int id, D2D1_RECT_F r, int arg = 0) { hits.push_back({ id, r, arg }); return in(r); }
static void button(int id, float cx, float cy, float rad, const wchar_t* g, IDWriteTextFormat* f, D2D1_COLOR_F c) {
    D2D1_RECT_F r{ cx - rad, cy - rad, cx + rad, cy + rad };
    if (hit(id, r)) { fill(r, white(0.18f), rad); if (c.r == 1 && c.a < 1) c.a = 1; }
    text(g, f, r, c);
}
static wstring clock(double s) { int t = std::max(0, (int)s); wchar_t b[32]; swprintf(b, 32, L"%d:%02d", t / 60, t % 60); return b; }

static void drawPanel(float y) {
    D2D1_RECT_F all{ 0, y, W, y + PH };
    rt->PushAxisAlignedClip(all, D2D1_ANTIALIAS_MODE_ALIASED);
    fill(all, { 0.09f, 0.09f, 0.10f, 1 });
    float inset = 34;
    if (cfg.coverBg && bmCover) {
        auto z = bmCover->GetSize(); float h = W * z.height / z.width, room = std::max(0.f, h - PH);
        float k = cfg.drift ? 0.5f - 0.5f * (float)std::cos(driftT * 2 * 3.14159265 / 40 + 1.5708) : 0.5f;
        float top = y - room * k;
        D2D1_RECT_F d{ 0, top, W, top + std::max(h, PH) };
        rt->DrawBitmap(bmCover, d, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        fill(all, black(0.58f));
    } else if (!cfg.coverBg && bmBlur) {
        rt->DrawBitmap(bmBlur, D2D1::RectF(0, y - 100, W, y + 220), 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        fill(all, black(0.55f));
    }
    if (!cfg.coverBg) {
        inset = 66; D2D1_RECT_F c{ 21, y + 14, 61, y + 54 };
        if (bmCover) {
            auto z = bmCover->GetSize(); float s = std::min(z.width, z.height); D2D1_RECT_F src{ (z.width - s) / 2, (z.height - s) / 2, (z.width + s) / 2, (z.height + s) / 2 };
            rt->DrawBitmap(bmCover, c, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src);
        } else { fill(c, white(0.08f), 4); text(L"\uE8D6", fIcon, c, white(0.5f)); }
    }
    // tittel og artist, sentrert i hele spilleren
    wstring title = rs ? (rem.title.empty() ? svcName() : rem.title) : cur >= 0 ? tracks[cur].title : !scanned ? tx(TX_SCANNING) : tracks.empty() ? tx(TX_EMPTY) : L"TuneBar";
    wstring sub = rs ? rem.artist : cur >= 0 ? tracks[cur].artist : tracks.empty() && scanned ? tx(TX_PICK_HINT) : tx(TX_PRESS_PLAY);
    D2D1_RECT_F tr{ inset, y + 6, W - inset, y + 24 }, sr{ inset, y + 23, W - inset, y + 38 };
    // volum på høykant til venstre, i hele høyden ned til spolelinjen
    float vx = cfg.coverBg ? 17 : 10; volY0 = y + 8; volY1 = y + PH - 14; int vol = rs ? remVol : cfg.volume;
    bool vo = hit(H_VSLIDE, { vx - 10, y, vx + (cfg.coverBg ? 12 : 8), y + PH - 8 }) || drag == 3;
    bool over = hit(H_TITLE, { inset, y + 4, W - inset, y + 24 });
    { float vy = volY1 - (volY1 - volY0) * std::max(0, vol) / 100, k = vo ? 5 : 4;
      fill({ vx - 1.5f, volY0, vx + 1.5f, volY1 }, white(0.28f), 1.5f); fill({ vx - 1.5f, vy, vx + 1.5f, volY1 }, accent, 1.5f); fill({ vx - k, vy - k, vx + k, vy + k }, white(vol < 0 ? 0.4f : 1), k); }
    IDWriteTextLayout* tl = nullptr; dw->CreateTextLayout(title.c_str(), (UINT32)title.size(), fTitle, 4000, 18, &tl);
    DWRITE_TEXT_METRICS tm{}; if (tl) { DWRITE_TRIMMING none{}; tl->SetTrimming(&none, nullptr); tl->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING); tl->GetMetrics(&tm); }
    if (over && tl && tm.width > tr.right - tr.left) {
        float span = tm.width + 40, x = tr.left - std::fmod(marquee, span);
        rt->PushAxisAlignedClip(tr, D2D1_ANTIALIAS_MODE_ALIASED); br->SetColor(white(1));
        rt->DrawTextLayout({ x, tr.top }, tl, br); rt->DrawTextLayout({ x + span, tr.top }, tl, br);
        rt->PopAxisAlignedClip();
    } else { marquee = 0; text(title, fTitle, tr, white(1)); }
    release(tl);

    D2D1_RECT_F seek{ 0, y + PH - 8, W, y + PH };
    bool sk = in(seek) || drag == 1;
    double len = duration(); if (sk && len > 0) sub = clock(drag == 1 ? seekTo : std::clamp(mxp / W, 0.f, 1.f) * len) + L" / " + clock(len);
    else if (vo) sub = vol < 0 ? tx(TX_NO_SOUND, svcName()) : rs ? tx(TX_SVC_VOL, svcName(), std::to_wstring(vol)) : tx(TX_VOL, std::to_wstring(vol));
    else if (now() < flashUntil) sub = flash;
    text(sub, fSub, sr, white(0.78f));

    float cy = y + 53, m = W / 2; D2D1_COLOR_F dim = white(0.62f); int rep = rs ? rem.repeat : cfg.repeat;
    button(H_SHUF, m - 84, cy, 14, L"\uE8B1", fIconS, (rs ? rem.shuffle : cfg.shuffle) ? accent : dim);
    button(H_PREV, m - 42, cy, 14, L"\uE892", fIcon, white(0.95f));
    button(H_PLAY, m, cy, 15, active() ? L"\uE769" : L"\uE768", fIcon, white(1));
    button(H_NEXT, m + 42, cy, 14, L"\uE893", fIcon, white(0.95f));
    button(H_REP, m + 84, cy, 14, rep == 2 ? L"\uE8ED" : L"\uE8EE", fIconS, rep ? accent : dim);
    button(H_GEAR, W - 17, y + 17, 11, L"\uE713", fIconS, dopen ? accent : dim);
    if (cfg.spotify) button(H_SOURCE, W - 17, cy, 11, L"\uE8AB", fIconS, !rs ? dim : rem.svc ? D2D1_COLOR_F{ 0.2f, 1, 0.93f, 1 } : D2D1_COLOR_F{ 0.12f, 0.84f, 0.38f, 1 }); // egen musikk > Spotify > TIDAL
    hit(H_SEEK, seek);
    rt->PopAxisAlignedClip();
}
static void drawBar();
static void drawList() {
    D2D1_RECT_F s{ 10, HEAD, W - 10, HEAD + SEARCH - 6 }; hit(H_SEARCH, s);
    fill(s, white(0.07f), 6); text(L"\uE721", fIconS, { s.left + 4, s.top, s.left + 24, s.bottom }, white(0.6f));
    bool focus = GetForegroundWindow() == hwnd;
    if (query.empty()) text(tx(TX_SEARCH, std::to_wstring(tracks.size())), fRow, { s.left + 28, s.top, s.right - 8, s.bottom }, white(0.5f));
    else text(query + (focus ? L"|" : L""), fRow, { s.left + 28, s.top, s.right - 8, s.bottom }, white(1));
    const wchar_t* names[] = { tx(TX_NAME), tx(TX_ADDED), tx(TX_RELEASED) };
    for (int i = 0; i < 3; i++) {
        D2D1_RECT_F c{ W / 2 - 147 + i * 98, HEAD + SEARCH - 1, W / 2 - 49 + i * 98, HEAD + SEARCH + 20 }; bool o = hit(H_SORT, c, i), me = cfg.sort == i;
        if (me || o) fill(c, white(me ? 0.10f : 0.05f), 5);
        text(me ? wstring(names[i]) + (cfg.desc ? L"  \u2193" : L"  \u2191") : names[i], fSub, c, white(me ? 1 : 0.6f));
    }
    float top = TOP; D2D1_RECT_F area{ 0, top, W, LH };
    if (view.empty()) { text(tracks.empty() ? tx(TX_EMPTY) : tx(TX_NO_HITS), fSub, { 0, top, W, top + 60 }, white(0.6f)); return; }
    rt->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
    int a = std::max(0, (int)(scroll / ROW)), b = std::min((int)view.size(), (int)((scroll + viewH()) / ROW) + 1);
    vector<Job> need;
    for (int i = a; i < b; i++) {
        const Track& t = tracks[view[i]]; float y = top + i * ROW - scroll; D2D1_RECT_F r{ 6, y, W - 12, y + ROW };
        D2D1_RECT_F hr{ 6, std::max(y, top), W - 12, std::min(y + ROW, LH) };
        bool on = view[i] == cur, o = hit(H_ROW, hr, view[i]); if (o || i == sel) fill(r, white(0.09f), 6);
        u64 key = hashKey(t.path, t.mt); auto it = thumbs.find(key); D2D1_RECT_F c{ 12, y + 4, 40, y + 32 };
        if (it != thumbs.end()) it->second.used = frame; else need.push_back({ 2, 0, t.path, t.mt });
        if (it != thumbs.end() && it->second.b) rt->DrawBitmap(it->second.b, c, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        else { fill(c, white(0.07f), 3); if (it != thumbs.end()) text(L"\uE8D6", fIconS, c, white(0.4f)); }
        float right = W - 18;
        D2D1_RECT_F p{ W - 40, y + 6, W - 16, y + 30 }; bool po = hit(H_ADD, { p.left - 4, std::max(y, top), W - 12, std::min(y + ROW, LH) }, view[i]);
        if (o) { // legg i kø
            if (po) fill(p, white(0.14f), 5); text(L"\uE710", fIconS, p, white(po ? 1 : 0.7f)); right = W - 44;
        } else if (cfg.sort) {
            wstring d = t.date;
            if (cfg.sort == 1) { FILETIME ft{ (DWORD)t.mt, (DWORD)(t.mt >> 32) }; SYSTEMTIME u, st; FileTimeToSystemTime(&ft, &u); SystemTimeToTzSpecificLocalTime(nullptr, &u, &st); wchar_t q[16]; swprintf(q, 16, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay); d = q; }
            if (d.size() == 10) d = d.substr(8, 2) + L"." + d.substr(5, 2) + L"." + d.substr(0, 4);
            text(d, fRight, { W - 90, y, right, y + ROW }, white(0.5f)); right = W - 88;
        }
        if (t.artist.empty()) text(t.title, fRow, { 50, y, right, y + ROW }, on ? accent : white(0.95f));
        else { text(t.title, fRow, { 50, y + 3, right, y + 20 }, on ? accent : white(0.95f)); text(t.artist, fRowSub, { 50, y + 18, right, y + 33 }, white(0.6f)); }
    }
    { // bare rader som vises nå, venter på cover
        std::lock_guard<std::mutex> l(mx); std::erase_if(jobs, [](const Job& x) { return x.type == 2; });
        for (auto& j : need) if (hashKey(j.path, j.mt) != inflight) jobs.push_back(j);
    }
    if (!need.empty()) cv.notify_one();
    drawBar(); rt->PopAxisAlignedClip();
}
static void drawBar() {
    if (maxScroll() <= 0) return;
    float top = topY(), h = barH(), y = top + (viewH() - h) * scroll / maxScroll();
    bool o = hit(H_SCROLL, { W - 12, top, W, LH }) || drag == 2; fill({ W - (o ? 8.f : 6.f), y, W - 3, y + h }, white(o ? 0.5f : 0.25f), 1.5f);
}
static void drawSpotify() {
    float top = topY(); D2D1_RECT_F area{ 0, top, W, LH };
    int lt = curTab();
    if (srows.empty() && !rs) { text(tx(TX_EMPTY), fSub, { 0, top, W, top + 60 }, white(0.6f)); return; }
    if (inList()) { // tilbake, navnet på listen, og spill hele
        D2D1_RECT_F b{ 6, HEAD, W - 100, HEAD + 28 }, p{ W - 94, HEAD + 2, W - 12, HEAD + 26 };
        if (hit(H_BACK, b)) fill(b, white(0.09f), 6); text(L"\uE72B", fIconS, { 8, HEAD, 32, HEAD + 28 }, white(0.8f)); text(plOpen.name, fRow, { 36, HEAD, W - 104, HEAD + 28 }, white(1));
        fill(p, white(hit(H_PLAYALL, p) ? 0.2f : 0.12f), 6); text(L"\uE768", fIconS, { W - 92, HEAD + 2, W - 72, HEAD + 26 }, accent); text(tx(TX_S_PLAY), fRowSub, { W - 70, HEAD + 2, W - 14, HEAD + 26 }, white(0.95f));
        if (srows.empty()) { text(tx(plState == 0 ? TX_S_READING : plState == 2 ? TX_S_FAIL : TX_NO_PLAYABLE), fSub, { 0, top, W, top + 60 }, white(0.6f)); return; }
    }
    if (srows.empty() && lt == TAB_LIST) { text(tx(lState[rem.svc] == 0 ? TX_L_READING : rem.svc ? TX_L_TIDAL : lState[0] == 2 ? TX_UPDATE_SPOTIFY : TX_L_NONE), fSub, { 0, top, W, top + 60 }, white(0.6f)); return; }
    if (srows.empty()) { text(sState == 3 ? tx(TX_UPDATE_SPOTIFY) : sState == 2 ? tx(TX_QUEUE_FAIL) : sState == 1 ? tx(TX_QUEUE_EMPTY) : tx(TX_QUEUE_READING), fSub, { 0, top, W, top + 60 }, white(0.6f)); return; }
    rt->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED); vector<wstring> need; vector<Job> jneed; vector<std::pair<wstring, wstring>> im_;
    for (auto& s : srows) {
        float y = top + s.y - scroll; if (y + s.h < top || y > LH) continue;
        if (s.type == 0) { text(s.head, fRowSub, { 12, y + 6, W - 18, y + s.h }, white(0.55f)); continue; }
        bool o = hit(H_SROW, { 6, std::max(y, top), W - 12, std::min(y + ROW, LH) }, (int)(&s - srows.data()));
        if (o || s.type == 2) fill({ 6, y, W - 12, y + ROW }, white(o ? 0.11f : 0.07f), 6);
        const Track* tk = s.t >= 0 ? &tracks[s.t] : nullptr; bool now_ = s.type == 2 || (s.type == 7 && (s.q->uri == sCur.uri || (rem.svc && s.q->name == rem.title))) || (s.type == 5 && !rem.svc && !sContext.empty() && s.q->name == sContext);
        u64 key = tk ? hashKey(tk->path, tk->mt) : songKey(*s.q); auto it = thumbs.find(key); D2D1_RECT_F c{ 12, y + 4, 40, y + 32 }; float a = s.type == 1 ? 0.6f : 1;
        if (tk) { if (it == thumbs.end()) jneed.push_back({ 2, 0, tk->path, tk->mt }); }
        else if (it == thumbs.end() && !s.q->uri.compare(0, 6, L"tidal:")) { auto im = tImg.find(s.q->uri); if (im != tImg.end()) it = thumbs.insert_or_assign(key, Thumb{ bitmap(im->second), frame }).first; else if (!s.q->img.empty()) im_.push_back({ s.q->uri, s.q->img }); }
        else if (it == thumbs.end() && rem.svc) { if (!s.q->img.empty()) im_.push_back({ s.q->uri, s.q->img }); }
        else if (it == thumbs.end()) need.push_back(s.q->uri);
        if (it != thumbs.end()) it->second.used = frame;
        if (it != thumbs.end() && it->second.b) rt->DrawBitmap(it->second.b, c, a, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        else { fill(c, white(0.07f), 3); if (it != thumbs.end() || rem.svc) text(L"\uE8D6", fIconS, c, white(0.4f)); }
        const wstring &nm = tk ? tk->title : s.q->name, &ar = tk ? tk->artist : s.q->artist; float right = W - 18;
        if (s.type == 4) { // ta ut av køen
            D2D1_RECT_F p{ W - 40, y + 6, W - 16, y + 30 }; bool po = hit(H_DEL, { p.left - 4, std::max(y, top), W - 12, std::min(y + ROW, LH) }, s.n);
            if (o) { if (po) fill(p, white(0.14f), 5); text(L"\uE711", fIconS, p, white(po ? 1 : 0.7f)); right = W - 44; }
        }
        if (ar.empty()) text(nm, fRow, { 50, y, right, y + ROW }, now_ ? accent : white(0.95f * a));
        else { text(nm, fRow, { 50, y + 3, right, y + 20 }, now_ ? accent : white(0.95f * a)); text(ar, fRowSub, { 50, y + 18, right, y + 33 }, white(0.6f * a)); }
    }
    if (rs) { { std::lock_guard<std::mutex> l(qmx); qneed.swap(need); if (!qneed.empty()) qcv.notify_one(); } { std::lock_guard<std::mutex> l(imx); ineed.swap(im_); if (!ineed.empty()) icv.notify_one(); } }
    else {
        { std::lock_guard<std::mutex> l(mx); std::erase_if(jobs, [](const Job& x) { return x.type == 2; }); for (auto& j : jneed) if (hashKey(j.path, j.mt) != inflight) jobs.push_back(j); }
        if (!jneed.empty()) cv.notify_one();
    }
    drawBar(); rt->PopAxisAlignedClip();
}
static void drawSettings() {
    float y = HEAD;
    if (langOpen) {
        for (int i = 0; i < kLangs; i++, y += 24) {
            D2D1_RECT_F q{ 6, y, W - 6, y + 23 }; if (hit(H_SET, q, 100 + i)) fill(q, white(0.09f), 6);
            text(kLang[i].name, fRow, { 14, y, W - 40, y + 23 }, i == lang_ ? accent : white(0.95f)); if (i == lang_) text(L"\uE73E", fIconS, { W - 34, y, W - 14, y + 23 }, accent);
        }
        return;
    }
    const wchar_t* al[] = { tx(TX_CENTER), tx(TX_LEFT), tx(TX_RIGHT) };
    auto b = [](bool v) { return wstring(tx(v ? TX_ON : TX_OFF)); };
    struct R { int id; const wchar_t* n; wstring v; bool on; } rows[] = {
        { 0, tx(TX_FOLDER), cfg.folder, false }, { 1, tx(TX_BACKGROUND), tx(cfg.coverBg ? TX_COVER : TX_SMALL), false }, { 2, tx(TX_DRIFT), b(cfg.drift), cfg.drift },
        { 3, tx(TX_PLACEMENT), al[cfg.align], false }, { 4, tx(TX_ALWAYS), b(cfg.always), cfg.always }, { 5, tx(TX_KEYS), b(cfg.keys), cfg.keys }, { 6, tx(TX_SVCS), b(cfg.spotify), cfg.spotify },
        { 7, tx(TX_AUTOSTART), b(autostart()), autostart() }, { 9, tx(TX_LANGUAGE), kLang[lang_].name, false }, { 8, tx(TX_QUIT), L"", false } };
    for (auto& r : rows) {
        D2D1_RECT_F q{ 6, y, W - 6, y + 28 }; if (hit(H_SET, q, r.id)) fill(q, white(0.09f), 6);
        text(r.n, fRow, { 14, y, 220, y + 28 }, white(0.95f)); text(r.v, fRight, { 130, y, W - 14, y + 28 }, r.on ? accent : white(0.65f));
        y += 29;
    }
}

static void render() {
    // Når bare coveret eller tiden har flyttet seg, tegnes panelet alene og listen over blir stående.
    bool part = !dirty && dv == 1 && pv == 1; dirty = panelDirty = false; frame++;
    float P = ease(pv) * PH, L = ease(dv) * LH, h = std::max(REST, P + L);
    int hp = std::min(bh, (int)std::lround(h * scale_)); h = hp / scale_;
    if (part) std::erase_if(hits, [&](const Hit& q) { return q.r.top >= L; }); else hits.clear();
    RECT rc{ 0, 0, bw, hp }; if (FAILED(rt->BindDC(mdc, &rc))) return;
    rt->BeginDraw(); if (!part) rt->Clear(black(0));
    if (P + L > REST) {
        if (!part) fill({ 0, 0, W, h }, { 0.085f, 0.085f, 0.095f, 1 });
        if (L > 0.5f && !part) {
            rt->PushAxisAlignedClip({ 0, 0, W, L }, D2D1_ANTIALIAS_MODE_ALIASED);
            int tab = curTab();
            for (int i = 0; i < 3; i++) {
                D2D1_RECT_F r{ W / 2 - 147 + i * 98, 6, W / 2 - 49 + i * 98, 28 }; bool o = hit(H_TAB, r, i);
                if (tab == i || o) fill(r, white(tab == i ? 0.12f : 0.06f), 6);
                text(tx(i == TAB_SET ? TX_SETTINGS : i == TAB_QUEUE ? TX_QUEUE : rs ? TX_PLAYLISTS : TX_PLAYLIST), fCenter, r, white(tab == i ? 1 : 0.65f));
            }
            if (tab == TAB_SET) drawSettings(); else if (ownList()) drawList(); else drawSpotify();
            rt->PopAxisAlignedClip();
            std::erase_if(hits, [&](Hit& q) { q.r.bottom = std::min(q.r.bottom, L); return q.r.top >= L; });
        }
        drawPanel(L);
    } else fill({ 0, 0, W, h }, black(0.012f)); // nesten usynlig, men fanger musen
    float th = in({ 0, h - 8, W, h }) || drag == 1 ? 5 : LINE;
    double len = duration(), p = len > 0 ? (drag == 1 ? seekTo : position()) / len : 0; lastPx = (int)(p * bw);
    fill({ 0, h - th, W, h }, P > REST ? white(0.22f) : D2D1_COLOR_F{ 0.35f, 0.35f, 0.38f, 0.75f });
    fill({ 0, h - th, (float)(W * std::clamp(p, 0., 1.)), h }, accent);
    HRESULT hr = rt->EndDraw(); GdiFlush();
    if (hr == (HRESULT)D2DERR_RECREATE_TARGET) { bw = 0; layout(); return; }

    float R = std::min(10 * scale_, (float)hp / 2); // runde hjørner øverst
    if (hp > 12 * scale_ && !part) for (int y = 0; y < R; y++) for (int x = 0; x < R; x++) {
        float dx = R - x - .5f, dy = R - y - .5f, a = std::clamp(R - std::sqrt(dx * dx + dy * dy) + .5f, 0.f, 1.f); if (a >= 1) continue;
        for (int q : { y * bw + x, y * bw + bw - 1 - x }) { uint32_t c = bits[q], o = 0; for (int k = 0; k < 32; k += 8) o |= (uint32_t)((c >> k & 255) * a) << k; bits[q] = o; }
    }
    int gap = (int)(12 * scale_), x = cfg.align == 1 ? work.left + gap : cfg.align == 2 ? work.right - bw - gap : (work.left + work.right - bw) / 2;
    POINT dst{ x, work.bottom - hp }, src{ 0, 0 }; SIZE sz{ bw, hp }; BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(hwnd, nullptr, &dst, &sz, mdc, &src, 0, &bf, ULW_ALPHA);

    if (thumbs.size() > 80) for (auto it = thumbs.begin(); it != thumbs.end();) { if (it->second.used + 30 < frame) { release(it->second.b); it = thumbs.erase(it); } else ++it; }
}

// ---------------------------------------------------------------- animasjon og tidsstyring
static bool animate() {
    double t = now(); float dt = (float)std::min(0.05, t - lastT); lastT = t; bool a = false;
    auto go = [&](float& v, bool on, float sec) { float to = on ? 1.f : 0.f; if (v == to) return; v = on ? std::min(1.f, v + dt / sec) : std::max(0.f, v - dt / sec); a = true; };
    go(pv, panelOpen || dv > 0, 0.16f); go(dv, dopen, 0.20f);
    if (dv > 0 && std::fabs(scrollTo - scroll) > 0.3f) { scroll += (scrollTo - scroll) * std::min(1.f, dt * 18); a = true; } else scroll = scrollTo;
    if (hotHit.id == H_TITLE && mouseIn && pv == 1 && cur >= 0 && marquee > 0) { marquee += dt * 40; a = true; }
    if (a) setTick();
    return a;
}
static bool cursorInside() {
    POINT p; RECT r; GetCursorPos(&p); GetWindowRect(hwnd, &r); return PtInRect(&r, p) && IsWindowVisible(hwnd);
}
static bool fullscreen() {
    HWND f = GetForegroundWindow(); if (!f || f == hwnd || f == GetDesktopWindow() || f == GetShellWindow()) return false;
    wchar_t c[64]; GetClassNameW(f, c, 64); if (!wcscmp(c, L"WorkerW") || !wcscmp(c, L"Progman") || !wcscmp(c, L"XamlExplorerHostIslandWindow")) return false;
    HMONITOR m = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY); if (MonitorFromWindow(f, MONITOR_DEFAULTTONULL) != m) return false;
    MONITORINFO mi{ sizeof mi }; GetMonitorInfo(m, &mi); RECT r; GetWindowRect(f, &r); LONG_PTR st = GetWindowLongPtr(f, GWL_STYLE);
    if ((st & WS_CAPTION) == WS_CAPTION && !IsZoomed(f)) return false;
    if ((st & WS_CAPTION) == WS_CAPTION && !EqualRect(&mi.rcMonitor, &mi.rcWork)) return r.bottom >= mi.rcMonitor.bottom && r.top <= mi.rcMonitor.top;
    return (st & WS_CAPTION) != WS_CAPTION && r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
}
static void tick() {
    double t = now(); static double lastTick = t, lastFs = 0; double dt = t - lastTick; lastTick = t;
    if (t - lastFs > 0.45) {
        lastFs = t; bool f = !dopen && !dialog && fullscreen();
        if (f != hiddenFs) { hiddenFs = f; ShowWindow(hwnd, f ? SW_HIDE : SW_SHOWNOACTIVATE); if (!f) SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
    }
    moreSongs();
    if (lostFocus && !quiet) { lostFocus = false; if (dopen && !dialog && GetForegroundWindow() != hwnd) { dopen = false; prevFg = nullptr; leftAt = t; dirty = true; } }
    if (rs && dopen && curTab() == TAB_LIST && !inList() && t - listAt > (lState[rem.svc] == 1 ? 60 : 5)) askLists();
    if (rs && dopen && curTab() == TAB_QUEUE && t - askedAt > 4) { askedAt = t; askQueue(false); } // fanger opp endringer i køen
    // følger med når volumet endres i appen selv, men bare mens spilleren er synlig
    if (rs && pv > 0 && t - volSet > 2.2 && t - volAsked > (mouseIn || dopen ? 3 : 20)) { volAsked = t; if (rem.svc) sendRemote(R_GETVOL); else spotifyVolume(-1); }
    bool inside = cursorInside();
    if (mouseIn && !inside) { mouseIn = false; hotHit = { H_NONE, {}, 0 }; dirty = true; }
    if (inside) leftAt = t;
    bool keep = cfg.always || inside || drag || dialog || dopen || t < holdUntil;
    if (panelOpen && !keep && t - leftAt > 0.5) { panelOpen = false; dirty = true; }
    if (cfg.always && !panelOpen) { panelOpen = true; dirty = true; }
    if (pv > 0 && !hiddenFs) {
        if (cfg.drift && cfg.coverBg && active() && bmCover) { driftT += std::min(dt, 0.1); panelDirty = true; }
        static bool fl = false; bool nf = t < flashUntil; if (nf != fl) { fl = nf; dirty = true; }
    }
    if (active() && duration() > 0 && !hiddenFs && (int)(position() / duration() * bw) != lastPx) panelDirty = true;
    setTick();
}

// ---------------------------------------------------------------- handlinger
static void pickFolder() {
    dialog = true; IFileOpenDialog* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&d)))) {
        d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM); d->SetTitle(tx(TX_PICK_TITLE)); IShellItem *s = nullptr, *o = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(cfg.folder.c_str(), nullptr, IID_PPV_ARGS(&o)))) { d->SetFolder(o); o->Release(); }
        if (SUCCEEDED(d->Show(hwnd)) && SUCCEEDED(d->GetResult(&s))) {
            PWSTR p; if (SUCCEEDED(s->GetDisplayName(SIGDN_FILESYSPATH, &p))) { cfg.folder = p; while (cfg.folder.size() > 1 && cfg.folder.back() == L'\\') cfg.folder.pop_back(); CoTaskMemFree(p); saveCfg(); scanned = false; rescan(); }
            s->Release();
        }
        d->Release();
    }
    dialog = false; leftAt = now(); dirty = true;
}
static void setting(int i) {
    if (i >= 100) { lang_ = std::clamp(i - 100, 0, kLangs - 1); langOpen = false; flash.clear(); flashUntil = 0; buildSpotify(); saveCfg(); dirty = true; return; }
    switch (i) {
    case 9: langOpen = true; dirty = true; return;
    case 0: pickFolder(); return;
    case 1: cfg.coverBg = !cfg.coverBg; break;
    case 2: cfg.drift = !cfg.drift; break;
    case 3: cfg.align = (cfg.align + 1) % 3; holdUntil = now() + 2; break;
    case 4: cfg.always = !cfg.always; break;
    case 5: cfg.keys = !cfg.keys; setKeys(cfg.keys); break;
    case 6: cfg.spotify = !cfg.spotify; { std::lock_guard<std::mutex> l(rmx); renabled = cfg.spotify; } if (!cfg.spotify) { noRemote(); setSource(false); } break;
    case 7: setAutostart(!autostart()); break;
    case 8: DestroyWindow(hwnd); return;
    }
    saveCfg(); setTick(); dirty = true;
}
static void setVol(int v) {
    v = std::clamp(v, 0, 100); if (rs) { volSet = now(); if (v != remVol) { if (rem.svc) sendRemote(R_SETVOL, v); else spotifyVolume(v); } remVol = v; } else { cfg.volume = v; applyVolume(); } dirty = true;
}
static void dragMove() {
    if (drag == 3) setVol((int)std::lround((volY1 - myp) / (volY1 - volY0) * 100));
    if (drag == 1) { seekTo = std::clamp(mxp / W, 0.f, 1.f) * duration(); dirty = true; }
    if (drag == 2) {
        float h = barH(); scrollTo = std::clamp((myp - topY() - h / 2) / (viewH() - h), 0.f, 1.f) * maxScroll(); scroll = scrollTo; dirty = true;
    }
}
static Hit find(float x, float y) { for (auto it = hits.rbegin(); it != hits.rend(); ++it) if (x >= it->r.left && x < it->r.right && y >= it->r.top && y < it->r.bottom) return *it; return { H_NONE, {}, 0 }; }
static void jumpSpotify(int i) {
    if (i < 0 || i >= (int)srows.size()) return;
    if (srows[i].t >= 0) { // egen musikk
        SRow r = srows[i];
        if (r.type == 2) { if (!playing) setPlaying(true); }
        else if (r.type == 6) playTrack(r.t);
        else { if (r.type == 4 && r.n < (int)oQueue.size()) oQueue.erase(oQueue.begin() + r.n); playAside(r.t); }
        return;
    }
    if (!srows[i].q) return;
    if (srows[i].type == 5) { jumpAt = now() - 1.6; openList(*srows[i].q); return; } // et dobbeltklikk skal ikke treffe en sang i listen
    if (srows[i].type == 7) {
        if (now() - jumpAt < 2) return;
        jumpAt = now(); flash = tx(TX_SWITCHING); flashUntil = now() + (rem.svc ? 8 : 4); const QItem& q = *srows[i].q;
        if (rem.svc) { TidalCmd c; c.id = T_SONG; c.name = plOpen.uri; c.artist = q.name; c.n = q.raw; tidalCmd(c); return; }
        auto* j = new SongJob; j->list = plOpen; j->song = q; j->first = q.raw == 1 && !rem.shuffle; spawn(songThread, j); return;
    }
    if (srows[i].type == 2) { if (!rem.playing) sendRemote(R_PLAY); return; }
    if (now() - jumpAt < 2) return; // dobbeltklikk skal ikke hoppe to ganger
    if (rem.svc) {
        if (srows[i].type == 1) { flash = tx(TX_TIDAL_REPLAY); flashUntil = now() + 2.5; return; }
        jumpAt = now(); tidalCmd({ T_PLAY, srows[i].q->name, srows[i].q->artist }); flash = tx(TX_SWITCHING); flashUntil = now() + 2; return;
    }
    jumpAt = now(); QItem q = *srows[i].q; if (srows[i].type == 1) q.uid.clear();
    // Plassen i listen stemmer bare når den er nylest og låten ikke er i ferd med å bytte.
    if (now() - queueAt > 6 || now() - songAt < 2.5 || rem.len - position() < 3) q.raw = -1;
    auto* copy = new QItem(q); HANDLE t = CreateThread(nullptr, 0, jumpThread, copy, 0, nullptr); if (t) CloseHandle(t); else delete copy;
    flash = tx(TX_SWITCHING); flashUntil = now() + 2;
}
static void playList() {
    if (plOpen.uri.empty() || now() - jumpAt < 2) return;
    jumpAt = now(); flash = tx(TX_L_START); flashUntil = now() + 3;
    if (rem.svc) tidalCmd({ T_LIST, plOpen.uri }); else spawn(listThread, new QItem(plOpen));
}
static void click() {
    Hit h = find(mxp, myp); dirty = true;
    switch (h.id) {
    case H_SHUF:
        if (rs && rem.svc) { tidalCmd({ T_SHUFFLE }); break; }
        if (rs) { if (rem.canShuffle) { shufWant = !rem.shuffle; shufAt = now(); sendRemote(R_SHUFFLE, shufWant); } else { flash = tx(TX_DENIED); flashUntil = now() + 1.5; } break; }
        cfg.shuffle = !cfg.shuffle; keepAnchor(); buildOrder(); buildSpotify(); saveCfg(); flash = cfg.shuffle ? tx(TX_SHUF_ON) : tx(TX_SHUF_OFF); flashUntil = now() + 1.2; break;
    case H_REP:
        if (rs && rem.svc) { tidalCmd({ T_REPEAT }); break; }
        if (rs) { if (rem.canRepeat) sendRemote(R_REPEAT, (rem.repeat + 1) % 3); else { flash = tx(TX_DENIED); flashUntil = now() + 1.5; } break; }
        cfg.repeat = (cfg.repeat + 1) % 3; saveCfg(); buildSpotify(); flash = cfg.repeat == 0 ? tx(TX_REP_OFF) : cfg.repeat == 1 ? tx(TX_REP_ALL) : tx(TX_REP_ONE); flashUntil = now() + 1.2; break;
    case H_PREV: uiStep(-1); break;
    case H_PLAY: uiToggle(); break;
    case H_NEXT: uiStep(1); break;
    case H_SOURCE:
        if (rs && !rem.svc && rem.mask & 2) sendRemote(R_SOURCE, 1);
        else if (rs) { // egen musikk; en tjeneste som akkurat er i ferd med å starte, skal ikke ta over igjen
            bool was = rem.playing; setSource(false); ownUntil = now() + 2; if (!playing) toggle(); if (playing && !was) sendRemote(R_PAUSE);
        } else if (rem.present) { ownUntil = 0; if (playing) setPlaying(false); sendRemote(R_SOURCE, rem.mask & 1 ? 0 : 1); setSource(true); }
        else { flash = tx(TX_OPEN_FIRST); flashUntil = now() + 2.5; } break;
    case H_SORT: if (cfg.sort == h.arg) cfg.desc = !cfg.desc; else { cfg.sort = h.arg; cfg.desc = h.arg != 0; } resort(); scroll = scrollTo = 0; saveCfg(); break; // datoer: nyeste først
    case H_GEAR: setDrawer(!dopen); break;
    case H_SEEK: if (rs ? rem.canSeek && rem.len > 0 : stream && length_ > 0) { drag = 1; SetCapture(hwnd); dragMove(); } break;
    case H_TAB:
        langOpen = false; setOpen = h.arg == TAB_SET; if (setOpen) break;
        if (inList() && h.arg == TAB_LIST) { closeList(); break; }
        tabs[rs] = h.arg; buildSpotify(); showCurrent(); if (rs && h.arg == TAB_LIST) askLists(); break;
    case H_ADD: if (h.arg < (int)tracks.size()) { oQueue.push_back(tracks[h.arg].path); buildSpotify(); flash = tx(TX_Q_ADDED); flashUntil = now() + 1.5; } break;
    case H_DEL: if (h.arg < (int)oQueue.size()) { oQueue.erase(oQueue.begin() + h.arg); buildSpotify(); scrollTo = std::clamp(scrollTo, 0.f, maxScroll()); scroll = std::clamp(scroll, 0.f, maxScroll()); } break;
    case H_SEARCH: SetForegroundWindow(hwnd); SetFocus(hwnd); break;
    case H_ROW: playTrack(h.arg); break;
    case H_VSLIDE: drag = 3; SetCapture(hwnd); dragMove(); break;
    case H_SROW: jumpSpotify(h.arg); break;
    case H_BACK: closeList(); break;
    case H_PLAYALL: playList(); break;
    case H_SCROLL: drag = 2; SetCapture(hwnd); dragMove(); break;
    case H_SET: setting(h.arg); break;
    }
}
static void key(WPARAM k) {
    if (!dopen) return;
    if (k == VK_ESCAPE) { if (inList()) closeList(); else if (!query.empty()) { query.clear(); sel = -1; filter(); showCurrent(); } else setDrawer(false); return; }
    if (curTab() != TAB_SET && !ownList()) {
        float d = k == VK_DOWN ? ROW : k == VK_UP ? -ROW : k == VK_NEXT ? viewH() - ROW : k == VK_PRIOR ? ROW - viewH() : 0;
        if (d) { scrollTo = std::clamp(scrollTo + d, 0.f, maxScroll()); dirty = true; } return;
    }
    if (curTab() == TAB_SET || view.empty()) return;
    int n = (int)view.size(), page = (int)(viewH() / ROW);
    if (k == VK_DOWN || k == VK_UP || k == VK_NEXT || k == VK_PRIOR) {
        if (sel < 0) sel = (int)(scrollTo / ROW) + (k == VK_DOWN ? 0 : 1) - (k == VK_DOWN ? 0 : 1);
        else sel += k == VK_DOWN ? 1 : k == VK_UP ? -1 : k == VK_NEXT ? page : -page;
        sel = std::clamp(sel, 0, n - 1);
        if (sel * ROW < scrollTo) scrollTo = sel * ROW; if ((sel + 1) * ROW > scrollTo + viewH()) scrollTo = (sel + 1) * ROW - viewH();
        dirty = true;
    }
    if (k == VK_RETURN) playTrack(view[std::clamp(sel, 0, n - 1)]);
}
static void onScan(vector<Track>* v) {
    wstring keep = cur >= 0 ? tracks[cur].path : cfg.last; bool first = !scanned; scanned = true;
    wstring curPath = cur >= 0 ? tracks[cur].path : L"";
    Track extra; bool ext = cur >= 0 && tracks[cur].ext; if (ext) extra = tracks[cur];
    wstring anchor = fromQ && opos >= 0 && opos < (int)order.size() ? tracks[order[opos]].path : L"";
    tracks.swap(*v); delete v; cur = -1; sel = -1; order.clear();
    if (ext && std::none_of(tracks.begin(), tracks.end(), [&](const Track& t) { return t.path == extra.path; })) tracks.push_back(extra);
    resort();
    int f = -1; for (size_t i = 0; i < tracks.size(); i++) if (tracks[i].path == keep) { f = (int)i; break; }
    if (!curPath.empty() && f >= 0) cur = f;
    else {
        if (stream) { BASS_StreamFree(stream); stream = 0; playing = false; length_ = 0; }
        coverLocal = {}; coverGen++; if (!rs) { cover = {}; makeCoverBitmaps(); pickAccent(); }
        if (!pending.empty()) {} // filen under åpnes i stedet
        else if (first && f >= 0) load(f, false, cfg.pos);
        else if (!tracks.empty()) load(cfg.shuffle ? (int)(rng() % tracks.size()) : 0, false);
    }
    if (auto it = pathIx.find(anchor); fromQ && it != pathIx.end()) anchorT = it->second; else fromQ = false;
    buildOrder(); filter(); buildSpotify(); if (dopen) showCurrent(); dirty = true;
    if (!pending.empty()) { wstring p; p.swap(pending); openFile(p); }
}
static void onQueue(QueueMsg* m) {
    if (m->ok) queueAt = now();
    if (!rem.present || m->svc != rem.svc) { delete m; return; }
    if (rem.svc) { // TIDAL oppgir bare listen når den er åpen i vinduet; ellers brukes den sist leste
        if (m->shuffle >= 0) { rem.shuffle = tShuf = m->shuffle; rem.repeat = tRep = m->repeat; }
        if (!m->next.empty()) tRows = std::move(m->next);
        m->next.clear(); if (!rem.title.empty()) m->cur = tidalItem(rem.title, rem.artist);
        auto it = std::find_if(tRows.begin(), tRows.end(), [](const QItem& q) { return q.name == rem.title; }); if (it != tRows.end()) m->cur.img = embedPath(it->img);
        if (it != tRows.end()) for (++it; it != tRows.end(); ++it) { m->next.push_back(tidalItem(it->name, it->artist)); m->next.back().img = embedPath(it->img); }
    }
    if (!m->ok) { sState = m->missing ? 3 : 2; if (m->missing) { sNext.clear(); sCur = {}; } delete m; buildSpotify(); if (rs) dirty = true; return; }
    bool atNow = std::fabs(scrollTo - std::clamp(sNowY, 0.f, maxScroll())) < 1; sState = 1;
    if (!isSong(m->cur.uri)) m->cur = {}; // reklame
    if (m->cur.uri != sCur.uri) {
        if (sCur.played && (sPlayed.empty() || sPlayed.back().uri != sCur.uri)) sPlayed.push_back(sCur);
        if (sPlayed.size() > 1000) sPlayed.erase(sPlayed.begin());
        bool back = sCur.uri.empty() && !sPlayed.empty() && sPlayed.back().uri == m->cur.uri; if (back) sPlayed.pop_back(); // tilbake til samme låt etter kildebytte
        sCur = m->cur; sCur.played = back;
    }
    if (rem.playing) sCur.played = !sCur.uri.empty();
    sNext = std::move(m->next); sContext = m->context; delete m; buildSpotify();
    if (rs) { if (atNow && curTab() == TAB_QUEUE) showCurrent(); else { scrollTo = std::clamp(scrollTo, 0.f, maxScroll()); scroll = std::clamp(scroll, 0.f, maxScroll()); } dirty = true; }
}
static void onRemote(Remote* r) {
    if (!r->present) r->svc = rem.svc;
    bool swap = r->svc != rem.svc;
    if (swap) closeList(false);
    if (swap) { // hver tjeneste har sin egen øktliste
        if (sCur.played) sPlayed.push_back(sCur);
        sOther[rem.svc].swap(sPlayed); sPlayed.clear(); sPlayed.swap(sOther[r->svc]); sCur = {}; sNext.clear(); sState = 0; shufAt = 0; qsvc = r->svc;
    }
    if (r->svc && tShuf >= 0) { r->shuffle = tShuf; r->repeat = tRep; }
    if (r->svc && r->newCover && !r->cover.px.empty()) {
        if (tImg.size() > 600) tImg.clear();
        QItem q = tidalItem(r->title, r->artist); tImg[q.uri] = square(r->cover, TH); auto it = thumbs.find(songKey(q)); if (it != thumbs.end()) { release(it->second.b); thumbs.erase(it); }
    }
    if (r->title != rem.title) songAt = now();
    bool news = r->present && (swap || !rem.present || r->title != rem.title || r->artist != rem.artist || r->playing != rem.playing || r->shuffle != rem.shuffle || r->repeat != rem.repeat);
    bool was = rem.playing; if (r->newCover) coverRemote = std::move(r->cover);
    bool nc = r->newCover; if (r->title != rem.title) marquee = 0; r->cover = {}; rem = std::move(*r); delete r;
    if (shufAt > 0) { // Spotify svarer "ok" også når den nekter, så resultatet må sjekkes
        if (!rem.present || rem.shuffle == shufWant) shufAt = 0;
        else if (now() - shufAt > 1.5) { shufAt = 0; flash = rem.shuffle ? tx(TX_SHUF_LOCKED) : tx(TX_SHUF_DENIED); flashUntil = now() + 3.5; dirty = true; }
    }
    if (!cfg.spotify) noRemote(); else if (news) askQueue(true);
    if (swap) { buildSpotify(); remVol = -1; volAsked = -9; if (dopen && rs) { showCurrent(); if (curTab() == TAB_LIST) askLists(); } }
    if (!rem.present && (sState || !srows.empty())) { if (sCur.played) sPlayed.push_back(sCur); sCur = {}; sNext.clear(); sState = 0; buildSpotify(); }
    if (rem.playing && (!was || swap) && !(playing && now() < ownUntil)) { if (playing) setPlaying(false); setSource(true); } // Spotify startet: vis den
    else if (!rem.present) setSource(false);
    if (rs && nc) { cover = coverRemote; makeCoverBitmaps(); pickAccent(); }
    if (rs) dirty = true; setTick();
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        mxp = GET_X_LPARAM(l) / scale_; myp = GET_Y_LPARAM(l) / scale_;
        if (!mouseIn) { mouseIn = true; dirty = true; if (!panelOpen) SetTimer(h, 2, 90, nullptr); }
        leftAt = now(); if (drag) { dragMove(); return 0; }
        Hit n = find(mxp, myp);
        if (n.id != hotHit.id || n.arg != hotHit.arg || n.id == H_SEEK) dirty = true;
        if (n.id == H_TITLE && hotHit.id != H_TITLE) marquee = 0.01f;
        hotHit = n; return 0;
    }
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        mxp = GET_X_LPARAM(l) / scale_; myp = GET_Y_LPARAM(l) / scale_;
        if (!panelOpen) { panelOpen = true; dirty = true; } else click();
        return 0;
    case WM_LBUTTONUP:
        if (drag == 1 && rs) { sendRemote(R_SEEK, seekTo); rem.pos = seekTo; rem.at = now(); }
        else if (drag == 1 && stream) { BASS_ChannelSetPosition(stream, BASS_ChannelSeconds2Bytes(stream, std::min(seekTo, std::max(0., length_ - 0.3))), BASS_POS_BYTE); }
        if (drag == 3 && !rs) saveCfg();
        if (drag) { drag = 0; ReleaseCapture(); dirty = true; } return 0;
    case WM_CAPTURECHANGED: drag = 0; dirty = true; return 0;
    case WM_MOUSEWHEEL: {
        POINT p{ GET_X_LPARAM(l), GET_Y_LPARAM(l) }; ScreenToClient(h, &p); float d = GET_WHEEL_DELTA_WPARAM(w) / 120.f;
        if (dopen && p.y / scale_ < LH) { if (curTab() != TAB_SET) { scrollTo = std::clamp(scrollTo - d * ROW * 3, 0.f, maxScroll()); dirty = true; } }
        else if (hotHit.id == H_VSLIDE && (!rs || remVol >= 0)) setVol((rs ? remVol : cfg.volume) + (d > 0 ? 1 : -1)); // over slideren: ett hakk = 1 %
        else if (rs && rem.svc) sendRemote(R_VOLUME, d * 4);
        else if (rs) { if (remVol < 0) volAsked = -9; else { setVol(remVol + (int)std::lround(d * 4)); flash = tx(TX_SVC_VOL, svcName(), std::to_wstring(remVol)); flashUntil = now() + 1.2; } }
        else { cfg.volume = std::clamp(cfg.volume + (int)std::lround(d * 4), 0, 100); applyVolume(); flash = tx(TX_VOL, std::to_wstring(cfg.volume)); flashUntil = now() + 1.2; dirty = true; }
        return 0;
    }
    case WM_KEYDOWN: key(w); return 0;
    case WM_CHAR:
        if (!dopen || curTab() == TAB_SET) return 0;
        if (w == 8) { if (inList()) closeList(); if (!ownList()) return 0; if (!query.empty()) query.pop_back(); }
        else if (w == L' ' && (!ownList() || query.empty())) { uiToggle(); return 0; }
        else if (!ownList()) return 0; // søket gjelder listen med egen musikk
        else if (w >= 32 && w != 127) query += (wchar_t)w; else return 0;
        sel = query.empty() ? -1 : 0; scroll = scrollTo = 0; filter(); if (query.empty()) showCurrent(); return 0;
    case WM_ACTIVATE: if (LOWORD(w) != WA_INACTIVE) lostFocus = false; else if (dopen && quiet) lostFocus = true; else if (dopen && !dialog) { dopen = false; prevFg = nullptr; leftAt = now(); dirty = true; } return 0;
    case WM_HOTKEY: if (w == 1) uiToggle(); else uiStep(w == 2 ? 1 : -1); return 0;
    case WM_TIMER:
        if (w == 2) { KillTimer(h, 2); if (cursorInside()) { panelOpen = true; leftAt = now(); dirty = true; } }
        else tick();
        return 0;
    case WM_SCAN: onScan((vector<Track>*)l); return 0;
    case WM_COVER: { auto* c = (CoverMsg*)l; if (c->gen == coverGen) { coverLocal = std::move(c->img); if (!rs) { cover = coverLocal; makeCoverBitmaps(); pickAccent(); dirty = true; setTick(); } } delete c; return 0; }
    case WM_THUMB: { auto* t = (ThumbMsg*)l; auto& e = thumbs[t->key]; release(e.b); e = { bitmap(t->img), frame }; delete t; dirty = true; return 0; }
    case WM_META: {
        auto* v = (vector<Meta>*)l; std::unordered_map<wstring, Meta*> q; for (auto& x : *v) q[x.path] = &x;
        for (auto& t : tracks) { auto it = q.find(t.path); if (it != q.end()) { if (!it->second->title.empty()) t.title = it->second->title; t.artist = it->second->artist; t.date = it->second->date; t.key = it->second->key; } }
        delete v; resort(); dirty = true; return 0;
    }
    case WM_ENDED:
        if ((HSTREAM)w != stream) return 0;
        if (cfg.repeat == 2) { BASS_ChannelPlay(stream, TRUE); dirty = true; } else step(1, true);
        return 0;
    case WM_WAKE: panelOpen = true; holdUntil = now() + 3; dirty = true; return 0;
    case WM_COPYDATA: {
        auto* c = (COPYDATASTRUCT*)l; if (c->dwData != 1 || c->cbData < 4 || c->cbData % 2) return 0;
        wstring p((wchar_t*)c->lpData, c->cbData / 2); if (scanned) openFile(p); else pending = p;
        panelOpen = true; holdUntil = now() + 3; dirty = true; return 1;
    }
    case WM_REMOTE: onRemote((Remote*)l); return 0;
    case WM_QUEUE: onQueue((QueueMsg*)l); return 0;
    case WM_LISTS: {
        auto* m = (ListMsg*)l;
        if (!m->of.empty()) { // sangene i en åpnet spilleliste
            if (m->of == plOpen.uri && m->from == (int)plRows.size()) {
                if (m->svc) for (auto& q : m->rows) { QItem t = tidalItem(q.name, q.artist); t.raw = q.raw; t.img = q.img.compare(0, 8, L"https://") || q.img.find(L"/track/") == wstring::npos ? q.img : embedPath(q.img); q = t; }
                if (m->from) { plBusy = false; plEnd = m->rows.empty() && m->ok; } else plState = m->ok ? 1 : 2;
                plRows.insert(plRows.end(), m->rows.begin(), m->rows.end()); buildSpotify(); scrollTo = std::clamp(scrollTo, 0.f, maxScroll()); scroll = std::clamp(scroll, 0.f, maxScroll()); dirty = true;
            }
            delete m; return 0;
        }
        if (m->svc) for (auto& q : m->rows) q.img = embedPath(q.uri);
        if (m->ok) { sLists[m->svc] = std::move(m->rows); lState[m->svc] = 1; } else if (lState[m->svc] != 1) lState[m->svc] = 2;
        delete m; buildSpotify(); if (rs && curTab() == TAB_LIST) { scrollTo = std::clamp(scrollTo, 0.f, maxScroll()); scroll = std::clamp(scroll, 0.f, maxScroll()); } dirty = true; return 0;
    }
    case WM_JUMPED: askQueue(true); flash = w ? wstring() : wstring(tx(l && !rem.svc ? TX_L_FAIL : rem.svc ? TX_TIDAL_OPEN : TX_JUMP_FAIL)); flashUntil = now() + (w ? 0 : 2.5); if (w && rs && curTab() == TAB_QUEUE) scrollTo = std::clamp(sNowY, 0.f, maxScroll()); dirty = true; return 0;
    case WM_REMVOL: if (drag != 3 && !(l && now() - volSet < 2 && (int)w >= 0) && ((int)w < 0 || remVol < 0 || std::abs((int)w - remVol) > (l ? 1 : 0))) remVol = (int)w; dirty = true; if (l) return 0; flash = (int)w < 0 ? tx(TX_NO_SOUND, svcName()) : tx(TX_SVC_VOL, svcName(), std::to_wstring((int)w)); flashUntil = now() + 1.2; dirty = true; return 0;
    case WM_DPICHANGED: case WM_DISPLAYCHANGE: layout(); return 0;
    case WM_SETTINGCHANGE: if (w == SPI_SETWORKAREA) layout(); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_ENDSESSION: if (w) saveCfg(); return 0;
    case WM_DESTROY: saveCfg(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1) { wchar_t b[4096]; DWORD n = GetFullPathNameW(argv[1], 4096, b, nullptr); if (n && n < 4096) pending = b; }
    if (argv) LocalFree(argv);
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\" NAVN);
    if (GetLastError() == ERROR_ALREADY_EXISTS) { // kjører allerede: gi filen videre til den
        HWND o = nullptr; for (int i = 0; i < 60 && !(o = FindWindowW(kClass, nullptr)); i++) Sleep(50);
        COPYDATASTRUCT c{ 1, (DWORD)(pending.size() * 2), pending.data() }; DWORD_PTR res;
        if (o && !pending.empty()) SendMessageTimeoutW(o, WM_COPYDATA, 0, (LPARAM)&c, SMTO_ABORTIFHUNG, 5000, &res); else if (o) PostMessage(o, WM_WAKE, 0, 0);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); dir = exeDir(); takeOver(); repairLinks(); loadCfg();

    BASS_SetConfig(BASS_CONFIG_DEV_DEFAULT, 1); BASS_SetConfig(BASS_CONFIG_BUFFER, 1000); BASS_SetConfig(BASS_CONFIG_UPDATEPERIOD, 100);
    if (!BASS_Init(-1, 48000, 0, nullptr, nullptr) && !BASS_Init(0, 48000, 0, nullptr, nullptr)) { MessageBoxW(nullptr, tx(TX_AUDIO_FAIL), L"TuneBar", MB_ICONERROR); return 1; }
    BASS_Pause();
    for (auto p : { L"bassopus.dll", L"basswebm.dll", L"bassflac.dll" }) BASS_PluginLoad((const char*)(dir + p).c_str(), BASS_UNICODE);

    WNDCLASSEXW wc{ sizeof wc }; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = kClass; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassExW(&wc);
    hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"TuneBar", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, inst, nullptr);
    initGfx(); layout(); pickAccent(); setKeys(cfg.keys);
    renabled = cfg.spotify; std::thread th(worker), rth(remoteWorker); HANDLE qth = CreateThread(nullptr, 0, queueWorker, nullptr, 0, nullptr); for (auto f : { volumeWorker, imageWorker }) if (HANDLE vth = CreateThread(nullptr, 0, f, nullptr, 0, nullptr)) CloseHandle(vth); rescan();
    lastT = now(); panelOpen = true; holdUntil = now() + 3; // vis kort ved oppstart, så man ser hvor den er
    render(); ShowWindow(hwnd, SW_SHOWNOACTIVATE); setTick();

    MSG msg; bool run = true;
    while (run) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { if (msg.message == WM_QUIT) { run = false; break; } TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (!run) break;
        bool a = animate(); if (a) dirty = true; if (a || dirty || panelDirty) render();
        if (a) DwmFlush();
        else if (!dirty && !panelDirty) { MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE); if (pv == (panelOpen ? 1.f : 0.f) && dv == (dopen ? 1.f : 0.f)) lastT = now() - 0.008; }
    }
    { std::lock_guard<std::mutex> l(mx); quitting = true; } cv.notify_one(); { std::lock_guard<std::mutex> l(rmx); rquit = true; } rcv.notify_one(); { std::lock_guard<std::mutex> l(qmx); qquit = true; } qcv.notify_one(); th.join(); rth.join();
    if (qth) { WaitForSingleObject(qth, 3000); CloseHandle(qth); } // et tregt nett skal ikke holde programmet åpent
    BASS_Free(); CloseHandle(mutex);
    return 0;
}
