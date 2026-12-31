# TuneBar

*[Norsk](README.no.md)*

A minimal music player for Windows. Start `app\TuneBar.exe`. At rest it is a thin line above the taskbar; hover over it to open it.

- Click along the bottom edge of the player to seek, and use the mouse wheel for volume.
- The gear opens the playlist, search and settings. "Quit TuneBar" is there too.
- In the list: type to search, arrow keys and Enter to play, Esc to close.
- Sort the list by name, date added (modified date) or release. Click again to reverse the order.
- Open a song with TuneBar from File Explorer and it starts playing right away.
- The arrows at the bottom right switch between your own music, Spotify and TIDAL (those that are open). The one you switch to starts playing, and the others are paused.
- When Spotify is shown, the gear opens the queue: played this session (since TuneBar was started), now playing, and next songs. Click a song to jump to it; the rest of the queue is kept. The list is read from `spotify_cli.exe`, which comes with Spotify from spotify.com, and small covers are fetched from Spotify's image server.
- TIDAL: the queue is shown when "Play queue" is open in the TIDAL window. Shuffle, repeat and clicking in the queue need the TIDAL window to exist (not just the system tray icon).
- Volume: the vertical slider on the left. For Spotify it changes the volume inside Spotify, and it follows along when you change it there. For TIDAL it changes the level in the Windows volume mixer. The mouse wheel over the slider changes 1 % at a time. Drag it all the way down to mute.
- Shuffle in Spotify can only be turned off where Spotify itself allows it. TuneBar tells you if Spotify refuses.
- Formats: WebM, MKA, MP3, FLAC, OGG, Opus, M4A/AAC, WAV, AIFF and WMA.
- Languages (Settings → Language): English, Norwegian, Swedish, Danish, Finnish, German, Dutch, French, Spanish, Portuguese, Italian and Polish. All texts are in `src/lang.h`.

Everything is stored in `app`: `tunebar.ini` (settings), `bibliotek.tsv` (titles and artists) and `cover.cache` (small covers). The last two can be deleted and will be rebuilt.

## Building

This repo only contains the source code. Create a folder named `verktoy` and extract these into it:

- `llvm-mingw-…-ucrt-x86_64` from [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (tested with 20261215)
- `bass24`, `bassopus24`, `basswebm24` and `bassflac24` from [un4seen.com](https://www.un4seen.com), each in its own folder with that name

Then run `powershell -ExecutionPolicy Bypass -File bygg.ps1`. The finished program ends up in `app`.

Audio uses BASS from un4seen.com, which is free for non-commercial use.
