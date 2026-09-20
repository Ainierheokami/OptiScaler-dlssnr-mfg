# Heokami integration maintenance notes

This repository is the Heokami integration package built from OptiScaler,
DLSS-NR and experimental MFG work. Read this file at the start of every future
session that changes this repository.

## Versioning

- The user-facing integration version is `heokami-NNN`, starting at `heokami-001`.
- Increment it only for a delivered integration milestone; do not reuse an
  upstream OptiScaler tag as the package version.
- Keep `OPTI_VERSION` numeric because it is passed to NGX compatibility APIs and
  used by the upstream release checker. Use `HEOKAMI_VERSION_STR` for UI,
  logging, Windows product metadata, CI artifacts and package names.

## Attribution and provenance

- Every adopted upstream PR, commit, update, algorithm, runtime or technical
  idea must be recorded in `README.md`'s integration ledger with its source URL,
  commit/PR or version, the local commit that adopted it, and its license.
- Update `NOTICE.md`, `THIRD_PARTY_NOTICES.md` or a component notice whenever
  code, binaries, shaders, models or extracted assets create a corresponding
  attribution or source-offer obligation.
- Do not describe borrowed work as original, and do not claim an upstream
  project endorses this integration.

## Verification before hand-off

- Preserve user changes and inspect the worktree before editing.
- Run the x64 Release build, localization/configuration checks, DLSS-NR smoke
  tests and the release-package validation when the change touches code or
  packaging.
- Confirm that the package uses the current `heokami-NNN` name, contains no
  development artifacts, and leaves experimental features disabled by default.
- Include an ISO 8601 date/time stamp in every hand-off and test/package result;
  use Asia/Shanghai time unless the user specifies another timezone.
- Keep useful recovery commits for multi-step work and report the commit IDs and
  verification results in the hand-off.
