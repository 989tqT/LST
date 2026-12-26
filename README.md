# LST — Live Screen Translate (Prototype 1)

Native Windows 11 screen translation lens using Win32, D3D11, DirectComposition, DXGI Desktop Duplication, DirectWrite, and `Windows.Media.Ocr`. Zero WebView2, zero MSVC, zero bundled ML models.

## Build & Run

Requires MinGW-w64 (`C:\mingw64\bin\g++.exe`) with Windows D3D11/DXGI/DirectComposition headers (no MSVC or Windows SDK required).

```powershell
.\build.ps1 -Tests
.\bin\LST.exe
```

Pass `--bubble` to start collapsed as a floating orb.

## Controls & Hotkeys

- Drag top strip (or bubble orb) to move; drag corner grips to resize; double-click top strip for fullscreen.
- `Alt+L` — toggle Bubble / Lens
- `Alt+F` — toggle Fullscreen (press `Alt+R` to scan in fullscreen, `Esc` to collapse)
- `Alt+T` — toggle cross-process Pass-Through (click-through)
- `Alt+K` — lock / unlock position
- `Alt+P` — pause / resume capture
- `Alt+S` — open Settings sheet
- `Alt+R` — force re-scan inside lens
- `Ctrl+Alt+Q` — quit

Right-click the system tray icon at any time to recover controls (including disabling Pass-Through).

## Privacy & Cloud Translation

- Capture stays local via DXGI with `WDA_EXCLUDEFROMCAPTURE` anti-loop exclusion; no screenshots are written to disk or uploaded.
- Cloud translation is **off by default**. Prototype 1 displays local `en-US` OCR preview until you explicitly opt in under Settings (`OpenAI-Compatible HTTPS`, `Gemini REST`, or `DeepL REST`).
- API keys are encrypted per Windows user via DPAPI (`CryptProtectData`) and stored in `%APPDATA%\LST\config.ini`.
- Processes listed in `Excluded apps` (default: password managers) pause capture automatically when under the lens center.

## Known Prototype 1 Limitations

- Source OCR is English-only (`Windows.Media.Ocr` `en-US`). Vietnamese/CJK source OCR is deferred to the next milestone.
- DXGI capture returns black frames on DRM-protected video and cannot overlay exclusive-fullscreen games (use borderless windowed).
- Settings UI is a plain Win32 dialog in Prototype 1; optical glass shader runs on the lens/bubble/fullscreen window only.
