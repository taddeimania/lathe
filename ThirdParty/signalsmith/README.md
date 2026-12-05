# Vendored DSP: Signalsmith Stretch

Clip Tempo and Pitch (time-stretching and pitch-shifting audio clips) uses
Geraint Luff's Signalsmith Stretch. Lathe's own wrapper is
`Source/Engine/Stretch.*`.

| File | From |
|---|---|
| `signalsmith-stretch.h` | https://github.com/Signalsmith-Audio/signalsmith-stretch, tag `1.4.0` (commit `a670068d`) |
| `signalsmith-linear/fft.h`, `signalsmith-linear/stft.h` | https://github.com/Signalsmith-Audio/linear, tag `0.6.4` (commit `de55e6a5`), the version 1.4.0 asks for |

Only these three headers are here (no tests, web or command-line tools). They're
unchanged. With no `SIGNALSMITH_USE_*` defined, the FFT is the library's own
portable C++, so nothing else is needed on any platform.

## Licence

MIT (`LICENSE-stretch.txt`, `LICENSE-linear.txt`), compatible with Lathe's AGPL.
Keep the licence files with the headers.
