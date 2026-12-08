# Windows DLL repair implementation plan

Goal: repair the approved incremental DLL deployment, configuration isolation and compiler runtime validation; restore VS Code builds affected by Make startup failure.

- [x] Reproduce tool startup and deployment failures without changing user sources.
- [x] Add CMake fixture regressions for incremental repair, Debug/Release separation and invalid compiler root.
- [x] Implement compiler-derived runtime validation and an always-run deployment target.
- [x] Configure VS Code with the working Make and existing MSVCRT compiler, without replacing vendor binaries.
- [x] Run fixture regressions and configure/build checks; record any unrelated failures.

The existing user changes remain in place. The user's approved scope is the design. No commit or branch integration is requested.

## Verification

- Broken bundled Make: `--version` returned `0xc0000142`; the Downloads Make returned 0 with the same restricted PATH.
- `cmake --preset windows-msvcrt-debug`: succeeded.
- `cmake --build --preset windows-msvcrt-debug`: succeeded (`Built target sigflow`).
- Initial link with system Temp failed with Permission denied. Build-directory temporary files succeeded; the preset now confines TEMP/TMP/TMPDIR to the build directory.
- Real incremental repair: removed `build-main-msvcrt/libwinpthread-1.dll`, built the normal preset, observed exact bytes restored and EXE timestamp unchanged.
- Windows loader probes: all three GCC runtime DLLs and six directly imported wx DLLs loaded successfully in a separate Python process.
- Five fixture regressions passed, including the final batched copy implementation.
- The standalone toolchain Make name regression was observed failing before repair and passing afterwards.

Changes are limited to build/runtime configuration, tests and build documentation; existing application source edits were retained.
