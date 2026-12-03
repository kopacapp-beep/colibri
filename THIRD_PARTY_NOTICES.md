# Third-party notices

## colibri

The console is a front end for [colibri](https://github.com/JustVugg/colibri),
the inference engine it drives. It is **not linked and not bundled**: every
interaction is a process (`coli ... --json`) or an HTTP request to the gateway
that process serves. colibri is the work of Vincenzo Fornaro, (c) 2026, licensed
under the Apache License 2.0 — see its
[LICENSE](https://github.com/JustVugg/colibri/blob/main/LICENSE) and
[NOTICE](https://github.com/JustVugg/colibri/blob/main/NOTICE).

A distributed copy of this console therefore does not contain colibri code, but
it does expect a colibri checkout to be pointed at in Settings.

## KOPAC brand artwork

`res/kopac-colibry.ico` and the palette in `ui.cpp` come from the KOPAC desktop
reference (`PROGRAMING CONVENTIONS\KOPAC HARNES USED MODULES\KOPAC PAD`) and are
the same author's work as this console.

## Windows

Everything else is the Windows SDK and the libraries Windows ships: user32,
gdi32, gdiplus, comdlg32, comctl32, shell32, ole32, oleaut32, uuid, winhttp,
dwmapi, shlwapi, advapi32, bcrypt, crypt32, ws2_32, iphlpapi, version and
uiautomationcore. There is no third-party library to audit or install.
