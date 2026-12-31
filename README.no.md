# TuneBar

*[English](README.md)*

Jeg hadde en mappe full av WebM-sanger og ville ha noe lite å spille dem med. TuneBar ligger som en tynn strek over oppgavelinjen, og knappene kommer fram når du holder musen over den.

Den spiller de fleste formater, bruker coveret som bakgrunn og en vanlig mappe som spilleliste. Den kan også styre Spotify og TIDAL, og du bytter mellom dem med ett klikk.

Det er et lite Windows-program uten nettleser i bakgrunnen. Det er et hobbyprosjekt, så ikke alt er like polert. TIDAL-delen er mest sårbar, fordi den leser køen og spillelistene rett fra TIDAL-vinduet. Hvis noe ikke virker, opprett en sak (issue) og fortell hva som skjedde.

## Skjermbilder

| Tilpass TuneBar | Styr avspillingen | Diskré når den ikke brukes |
| --- | --- | --- |
| <img src="https://raw.githubusercontent.com/alsvikalexander-hue/TuneBar/main/utgivelse/TuneBar-promo-innstillinger.png" alt="TuneBar-innstillinger" width="300"> | <img src="https://raw.githubusercontent.com/alsvikalexander-hue/TuneBar/main/utgivelse/TuneBar-promo-minispiller.png" alt="Kontroller i TuneBar-minispilleren" width="300"> | <img src="https://raw.githubusercontent.com/alsvikalexander-hue/TuneBar/main/utgivelse/TuneBar-promo-diskret.png" alt="TuneBar diskret ved oppgavelinjen" width="300"> |

## Last ned

1. Hent zip-filen fra [siste utgivelse](https://github.com/alsvikalexander-hue/TuneBar/releases/latest).
2. Pakk ut hele mappen et sted du kan lagre filer, for eksempel i Dokumenter. Ikke i Program Files, fordi innstillingene lagres ved siden av programmet.
3. Start `TuneBar.exe`. Du trenger ikke å installere noe.

Windows kan advare om ukjent utgiver første gang, fordi programmet ikke er signert. Velg «Mer info» og så «Kjør likevel». Krever 64-biters Windows; testet på Windows 11.

TuneBar er gratis for ikke-kommersiell bruk og spiller lyd med BASS fra [un4seen.com](https://www.un4seen.com). Den er ikke laget, godkjent eller støttet av Spotify eller TIDAL.

## Slik virker den

- Klikk nederst i spilleren for å spole, og bruk musehjulet for volum.
- Tannhjulet åpner spilleliste, søk og innstillinger. Der ligger også «Avslutt TuneBar».
- I listen: skriv for å søke, piltaster og Enter for å spille, Esc for å lukke.
- Listen kan sorteres på navn, lagt til (endringsdato) og utgivelse. Trykk én gang til for å snu rekkefølgen.
- Åpne en låt med TuneBar fra Utforsker, så spilles den med en gang.
- Pilene nede til høyre bytter mellom egen musikk, Spotify og TIDAL (de som er åpne). Den du bytter til, begynner å spille, og de andre settes på pause.
- TIDAL: køen vises når «Play queue» er åpen i TIDAL-vinduet. Shuffle, gjenta og klikk i køen krever at TIDAL-vinduet finnes (ikke bare i systemstatusfeltet).
- Når Spotify vises, viser fanen Kø: spilt i denne økten (siden TuneBar ble startet), spilles nå, og neste låter. Trykk på en låt for å hoppe til den; resten av køen beholdes. Listen leses fra `spotify_cli.exe`, som følger med Spotify fra spotify.com, og små cover hentes fra Spotifys bildeserver.
- Volum: slideren står på høykant til venstre. 50 % gir halvparten av lydnivået for alle tre kildene. For Spotify endrer den volumet inne i Spotify, og den følger etter når du endrer det der. Spotifys egen slider bruker en annen kurve, så 50 % her er ca. 71 % der. For TIDAL endrer den nivået i volummikseren i Windows. Musehjulet over slideren endrer 1 % om gangen. Dra helt ned for å dempe.
- Kø for egen musikk: hold musen over en låt i spillelisten og trykk + for å legge den i kø. Låter i kø spilles før resten av mappen. Trykk × i fanen Kø for å ta en ut. Køen huskes ikke når TuneBar avsluttes.
- Spillelister for Spotify og TIDAL: åpne fanen Spillelister og trykk på en spilleliste for å se sangene. Trykk på en sang for å spille den, eller Spill av for å starte hele listen. I Spotify startes listen først, og så hopper TuneBar til sangen du valgte. Derfor fortsetter den ikke nødvendigvis med sangen etter. For TIDAL leses spillelistene fra sidefeltet i TIDAL-vinduet; spillelister inne i mapper vises ikke.
- Cover fra TIDAL og de første 50 sangene kommer fra TIDALs åpne innbyggingssider (embed.tidal.com). Resten leses fra TIDAL-vinduet når du blar nedover, så vinduet må være åpent. De har ikke cover, og ofte ikke artist.
- Shuffle i Spotify kan bare slås av der Spotify selv tillater det. TuneBar sier fra hvis Spotify nekter.
- Formater: WebM, MKA, MP3, FLAC, OGG, Opus, M4A/AAC, WAV, AIFF og WMA.
- Språk (Innstillinger → Språk): engelsk er standard, og det finnes 11 andre, blant dem norsk. Alle tekstene ligger i `src/lang.h`.

Alt lagres ved siden av `TuneBar.exe`: `tunebar.ini` (innstillinger), `bibliotek.tsv` (titler og artister) og `cover.cache` (små cover). De to siste kan slettes og lages på nytt.

## Bygge selv

Repoet inneholder bare kildekoden. Lag mappen `verktoy` og pakk ut dette i den:

- `llvm-mingw-…-ucrt-x86_64` fra [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (testet med 20261215)
- `bass24`, `bassopus24`, `basswebm24` og `bassflac24` fra [un4seen.com](https://www.un4seen.com), hver i sin egen mappe med det navnet

Kjør så `powershell -ExecutionPolicy Bypass -File bygg.ps1`. Ferdig program havner i `app`.

Lyden bruker BASS fra un4seen.com, som er gratis til ikke-kommersiell bruk.
