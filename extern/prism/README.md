# Prism

Screen reader and speech output for the accessibility layer (2026-12-01, in place of Tolk; Tolk stays in `extern/tolk` as a fallback for one release).

- Project: https://github.com/ethindp/prism (source code for these files is there, under the same version tag)
- Version: 0.18.4, from https://github.com/ethindp/prism/releases/download/v0.18.4/prism-windows-x64.zip
- SHA-256 of that zip: `623AB4D0EFB00D0CD278ED9E6C79C96B60951D285BF2BA8524CE4B718D003520`
- `prism.dll`: `dynamic/release/bin/prism.dll` from the zip, unmodified (SHA-256 `ADBE41D4C01435B3093C57B72C3E337394348D7C40EC4D22B98D9E29CC149697`). Static runtime; it imports only Windows system DLLs, with NVDA, JAWS, Narrator (UIA), SAPI, OneCore, ZoomText, System Access, ZDSR and others built in.
- `include/`: the C header, for the types and function names (the DLL is loaded at run time, not linked).
- License: Mozilla Public License 2.0 (`LICENSES/prism/mpl-2.0.txt`); third-party notices in `NOTICE.md` and `LICENSES/`.

`src/recomp/access.cpp` loads `prism.dll` at run time, so the game still starts when it is missing (then Tolk, then no speech). The build copies it next to `LuigisMansionRecomp.exe`, and an install copies `NOTICE.md` and the license texts.
