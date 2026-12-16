# Spool's installer

The user asked on 2026-12-16 for "an installer, like a custom one themed to the plugin", put on GitHub with the release. Of two ways offered (A: Spool's own installer app, built from the plugin's code; B: a standard installer dressed in Spool's artwork) they chose A. This file says what the installer does and how it is built. DESIGN 12.4 still covers the development installs (`tools\install.ps1`, `tools/install-macos.sh`); this is how a release reaches a computer.

## What it is

One small program per platform, built from this tree with JUCE, that carries the release Deck inside it and installs it:

- **Windows:** `Spool-<version>-Windows-Setup.exe`, a single 64-bit program.
- **macOS:** `Spool-<version>-macOS.dmg`, holding `Install Spool.app`. Intel Macs, macOS 13.3 or later, as the plugin.

It looks like the Deck: the night ground with its soft lights and grain, Inter and Instrument Sans, pills, the "spool." wordmark, and the ruler with the silver read head as the progress line (`plugins/common/Style.h`, docs/design/deck-style.md).

Nothing is signed. Windows SmartScreen shows "Windows protected your PC" (More info, then Run anyway); macOS refuses to open the app until it is allowed under System Settings > Privacy & Security ("Open Anyway"). The README and the release notes say so.

## The window

A fixed window, about 640 by 420, with the system's title bar. Across the top the wordmark, the version, and four steps on a ruler (WELCOME, FOLDER, INSTALL, DONE) with the read head on the current one. Buttons are pills at the bottom right: the main one filled, the others outlined.

1. **Welcome.** "Install Spool Deck", one line on what Spool is, and what was found: nothing, or "Spool Deck 0.1.0 is installed in <folder>. Installing replaces it with 0.2.0; your settings and prints stay." Next, Cancel, and Remove when one is installed.
2. **Folder.** The folder on a wash panel with Change... beside it. The default is the standard VST3 folder's `Spool` subfolder, or the folder of the installed copy found. A line says whether FL Studio searches it, and on Windows when the system will ask for permission to write there. Install, Back.
3. **Install.** The read head moves along the ruler as each step finishes, with the step named under it: checking that no program has the plug-in loaded, copying, verifying every file, registering the uninstaller. A refusal names the program and offers Try again (red text: a real problem). A failure says what failed and that nothing was changed.
4. **Done.** Where it went, and what to do in FL Studio (Options > Manage plugins > Find installed plugins, then star Spool Deck). Show folder, Done.

**Remove** follows the same steps: a question naming the version and the folder (settings and prints stay), the read head while it works, then done.

## What it guarantees

The same as the development installs:

- **It refuses, changing nothing, while any program has an installed module loaded** that it would replace or remove. Windows: every process's module list (junctions resolved), and the installed module must open for writing, which fails while any process maps it. macOS: `lsof` on the module.
- **A scanner never meets a half-copied bundle.** Each bundle is unpacked beside its place under a temporary name, checked, and only then renamed in; the old one is renamed aside first and deleted once the new one is in. If a rename fails, the old one is put back.
- **Every byte is checked.** The build records each file's SHA-256 in a manifest carried with the payload; each unpacked file is read back from the disk and compared before anything is renamed. macOS also runs `codesign --verify --strict` on the bundle.
- **User data is never touched**: settings, logs and prints stay on install, update and remove.
- **One run at a time per folder**, and the same lock as `install.ps1` (the named mutex `Local\SpoolInstall-<hash of the path>` on Windows, `flock` on macOS), so a second installer or the script waits its turn instead of clearing the first one's temporary folders.
- **Nothing outside its own files is deleted.** A folder at or inside a `.vst3` bundle is refused. Only an interrupted run's own leftovers (`<bundle>.tmp-<id>` and `<bundle>.old-<id>`, the id ten hex digits) are cleared. An emptied folder is deleted only if it is the product's own (`Spool`) and not a link. A moved install's old copy is left alone when it is the new copy by another path (a junction). The record is a registry key or a file that other programs of the user could edit, and an elevated run acts on it, so only the bundle names the installer itself carries are taken from it, and the recorded uninstaller is deleted only at the path an install puts it.
- **A retired bundle's module is renamed before it is deleted**, as `install.ps1` does, so one that will not delete leaves no loadable `.vst3` file.

## Where it installs

- **Windows:** default `%CommonProgramFiles%\VST3\Spool`, the folder FL Studio and Live search. If an install is registered (below) its folder is the default. When the folder can be written without elevation (as on a PC whose VST3 folder is a writable junction), nothing asks for permission and the install is the user's own; otherwise the installer starts itself again elevated, the system asks, and the install is the computer's (HKLM, Program Files). An install recorded for the user and then installed for the computer moves: its user record and uninstaller go.
- **macOS:** default `~/Library/Audio/Plug-Ins/VST3/Spool`, which FL Studio and Live search; no password. Another folder may be chosen if it can be written.

## Removing it

- **Windows:** the install copies the installer to `%LOCALAPPDATA%\Programs\Spool\Uninstall Spool.exe` (or `%ProgramFiles%\Spool\` for the computer's install) and registers it under `Software\Microsoft\Windows\CurrentVersion\Uninstall\Spool` in HKCU (or HKLM), so Spool shows in Settings > Apps with its version and size. Removing deletes the bundles it installed, the folder if it is then empty, the registration and the uninstaller itself.
- **macOS:** opening the installer again offers Remove. The install records its folder and version in `~/Library/Application Support/Spool/installer/<name>.json`.

The development identity builds an installer too ("Spool Dev", into the `Spool Dev` folder, registered as "Spool Dev"), so the tests exercise the same program the release ships.

## Without the window

For tests and scripts: `--silent` installs to the default folder (or `--dest <folder>`), `--silent --uninstall` removes, and the exit codes are install.ps1's: 0 done, 2 usage, 3 refused (nothing changed), 4 failed. Every run writes a log beside the plugins' own logs.

## How it is built

- `installer/` is a component like the others, built for both identities. It needs the Deck target; its payload is the Deck bundle the same build made.
- After the Deck is built, CMake zips its bundle (`cmake -E tar --format=zip`) and writes the SHA-256 manifest. On Windows both go into the program as resources (RCDATA); on macOS into the app's `Contents/Resources`, and the app is signed (ad hoc) after them.
- The installer compiles `plugins/common/Style.cpp` and the Deck's fonts for its look; nothing else of the plugin.
- Its logic (`InstallerCore`) takes the payload, the folder, where to register and how to check for loaded modules as inputs, so tests run it against temporary folders and a test registry key, without elevation and without touching the real Apps list. Offscreen snapshots of every screen go to `<build>/snapshots` as `installer-*.png`.
- macOS: `tools/package-macos.sh` makes the DMG with `hdiutil`.

## Out of scope

Code signing and notarisation; Apple Silicon (arm64) builds; AU, AAX or VST2; an installer for the development tools; choosing which plug-ins to install (there is one).
