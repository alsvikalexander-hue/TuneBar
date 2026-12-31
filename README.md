# TuneBar

*[Norsk](README.no.md)*

I had a folder full of WebM songs and wanted something small to play them with. TuneBar sits as a thin line above the taskbar, and the controls slide out when you hover over it.

It plays most formats, uses the cover art as the background, and treats a normal folder as your playlist. It can control Spotify and TIDAL too, and you switch between them with one click.

It's a small native Windows app, so there's no browser running in the background. It's a hobby project, so expect a rough edge here and there. The TIDAL part is the most fragile, since it reads the queue and playlists straight from the TIDAL window. If something breaks, open an issue and tell me what happened.

## Screenshots

| Personalize TuneBar | Control playback | Stays out of the way |
| --- | --- | --- |
| <img src="https://raw.githubusercontent.com/alsvikalexander-hue/TuneBar/main/utgivelse/TuneBar-promo-innstillinger.png" alt="TuneBar settings" width="300"> | <img src="https://raw.githubusercontent.com/alsvikalexander-hue/TuneBar/main/utgivelse/TuneBar-promo-minispiller.png" alt="TuneBar mini player controls" width="300"> | <img src="https://raw.githubusercontent.com/alsvikalexander-hue/TuneBar/main/utgivelse/TuneBar-promo-diskret.png" alt="TuneBar unobtrusive taskbar state" width="300"> |

## Download

1. Get the zip from [the latest release](https://github.com/alsvikalexander-hue/TuneBar/releases/latest).
2. Extract the whole folder somewhere you can write to, for example Documents. Not Program Files, because settings are saved next to the program.
3. Start `TuneBar.exe`. No installation needed.

Windows may warn about an unknown publisher the first time, because the program is not signed. Choose "More info" and then "Run anyway". Needs 64-bit Windows; tested on Windows 11.

TuneBar is free for non-commercial use and plays audio with BASS from [un4seen.com](https://www.un4seen.com). It is not made, endorsed or supported by Spotify or TIDAL.

## How it works

- Click along the bottom edge of the player to seek, and use the mouse wheel for volume.
- The gear opens the playlist, search and settings. "Quit TuneBar" is there too.
- In the list: type to search, arrow keys and Enter to play, Esc to close.
- Sort the list by name, date added (modified date) or release. Click again to reverse the order.
- Open a song with TuneBar from File Explorer and it starts playing right away.
- The arrows at the bottom right switch between your own music, Spotify and TIDAL (those that are open). The one you switch to starts playing, and the others are paused.
- When Spotify is shown, the Queue tab shows: played this session (since TuneBar was started), now playing, and next songs. Click a song to jump to it; the rest of the queue is kept. The list is read from `spotify_cli.exe`, which comes with Spotify from spotify.com, and small covers are fetched from Spotify's image server.
- TIDAL: the queue is shown when "Play queue" is open in the TIDAL window. Shuffle, repeat and clicking in the queue need the TIDAL window to exist (not just the system tray icon).
- Volume: the vertical slider on the left. 50 % means half the sound level for all three sources. For Spotify it changes the volume inside Spotify and follows along when you change it there. Spotify's own slider uses a different curve, so 50 % here is about 71 % there. For TIDAL it changes the level in the Windows volume mixer. The mouse wheel over the slider changes 1 % at a time. Drag it all the way down to mute.
- Queue for your own music: hover over a song in the playlist and click + to add it to the queue. Queued songs play before the rest of the folder. Click × in the Queue tab to remove one. The queue is not saved when TuneBar closes.
- Playlists for Spotify and TIDAL: open the Playlists tab and click a playlist to see its songs. Click a song to play it, or Play to start the whole list. In Spotify, the playlist starts first and TuneBar then jumps to the song you picked, so it does not necessarily continue with the song after it. TIDAL playlists are read from the sidebar in the TIDAL window; playlists inside folders are not shown.
- TIDAL covers and the first 50 songs come from TIDAL's public embed pages (embed.tidal.com). Later songs are read from the TIDAL window as you scroll, so the window has to be open. They have no cover, and often no artist.
- Shuffle in Spotify can only be turned off where Spotify itself allows it. TuneBar tells you if Spotify refuses.
- Formats: WebM, MKA, MP3, FLAC, OGG, Opus, M4A/AAC, WAV, AIFF and WMA.
- Languages (Settings → Language): English, Norwegian, Swedish, Danish, Finnish, German, Dutch, French, Spanish, Portuguese, Italian and Polish. All texts are in `src/lang.h`.

Everything is stored next to `TuneBar.exe`: `tunebar.ini` (settings), `bibliotek.tsv` (titles and artists) and `cover.cache` (small covers). The last two can be deleted and will be rebuilt.

## Building

This repo only contains the source code. Create a folder named `verktoy` and extract these into it:

- `llvm-mingw-…-ucrt-x86_64` from [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (tested with 20261215)
- `bass24`, `bassopus24`, `basswebm24` and `bassflac24` from [un4seen.com](https://www.un4seen.com), each in its own folder with that name

Then run `powershell -ExecutionPolicy Bypass -File bygg.ps1`. The finished program ends up in `app`.

Audio uses BASS from un4seen.com, which is free for non-commercial use.
