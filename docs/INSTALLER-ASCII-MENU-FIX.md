# Installer menu compatibility update — 2026-09-16

Build marker: `ascii-menu-20260916`.

The reported failure occurs immediately after the Simplified Chinese language
label, before any user input: `'2' is not recognized ...`. The preceding build
marker confirms the affected user was running the updated installer. Calling the
system `choice.exe` explicitly did not solve that user's failure.

The exact remote-machine cause has **not** been reproduced locally. This update
is a compatibility workaround, not a confirmed diagnosis of that machine:

- Both BAT files now contain ASCII command source only. An embedded Base64 text
  table is decoded once by Windows PowerShell, then displayed through environment
  variables. CMD no longer reads Chinese multibyte text as batch source.
- The scripts remain standalone, with no separate translation download.
  Windows PowerShell must be available; failure to load translations stops safely.
- All choice menus reject error/cancellation return codes instead of interpreting
  them as a valid option. An actual local EOF test reproduced the old installer
  selecting Chinese after input failure.
- Proxy selection and installation behavior are unchanged, including `d3d12.dll`.
- `Diagnose_Installer.bat` runs only the first language menu with a command trace.
  It does not install or delete files. Report the trace if the error persists.

## Maintenance and validation

`scripts/Convert-InstallerText.ps1` decodes existing text variables and regenerates
the embedded tables. New Chinese text may be written directly into an echo line;
rerun the converter before distribution. It writes ASCII, CRLF batch files.

`scripts/Test-InstallerMenus.ps1` tests English/Chinese selection, EOF failure,
and uninstaller cancellation under code pages 437, 936 and 65001 in temporary
directories containing spaces and Chinese characters. It also tests full
English/Chinese installation with a deliberately non-loadable rename-only DLL
fixture, checks `d3d12.dll` selection and saved menu language. No game is launched.

An interactive local console test also verified that no input leaves the menu
waiting and pressing 2 selects Chinese. These tests do not replace confirmation
on the originally failing machine.
