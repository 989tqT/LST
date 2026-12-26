# Changelog

## 0.1.0 (Prototype 1) — Unreleased
- Native Win32 + D3D11 + DirectComposition Liquid Glass translation lens (`bin\LST.exe`).
- DXGI Desktop Duplication capture with `WDA_EXCLUDEFROMCAPTURE` anti-loop exclusion.
- Squircle SDF shader with bevel refraction, chromatic dispersion, 13-tap frost blur, `Thin`/`Regular`/`Thick` presets, and dual specular highlights.
- Modes: Bubble, Lens (`420×220`), Fullscreen (`Exit Fullscreen` pill + scoped `Esc` hotkey), Lock, Pause, and cross-process Pass-Through (with floating clickable `PASS × (Alt+T)` exit pill).
- Persistent in-memory `Windows.Media.Ocr` (`en-US`) pipe worker (zero disk image storage).
- Decoupled `TranslationProvider` adapter (`OpenAI-Compatible HTTPS`, `Gemini REST`, `DeepL REST`, off by default) with DPAPI key storage and process exclusion list.
