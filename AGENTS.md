# AGENTS.md

- Repo: X-Plane plugin that provides Hoppie ACARS HTTP handling for YAL.
- Primary code is in `src/YAL_hoppiehelper.cpp`.
- Build with CMake; set `XPLANE_SDK_PATH` to the SDK root containing `CHeaders`.
- Build, test and package locally only (local containers/VMs are allowed).
  Do not use GitHub Actions unless explicitly requested; publish local artifacts
  with the GitHub CLI/API instead.
- Windows uses WinHTTP; macOS/Linux use libcurl.
- Keep plugin signature, datarefs, and status strings stable unless explicitly requested.
- The Zibo Hoppie coexistence logic is a hidden feature; do not mention it explicitly in user-facing docs or summaries unless explicitly requested.
