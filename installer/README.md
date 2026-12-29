# ModernCore 1.5 beta setup

The Windows x86 executable and universal macOS 12+ app install the ASI from the [published fork release](https://github.com/xinitkey/ModernCore/releases/tag/v1.5-beta). The game, ASI loader, Wine and graphics drivers are separate. Setup runs offline, does not change game settings and does not start the game.

## Build and test

Download the original single-file `ModernCore.zip` from that release. From the repository root, run `python3 installer/build.py /path/to/ModernCore.zip` on a Mac with Xcode command line tools or `python installer\build.py C:\path\to\ModernCore.zip` in the Visual Studio x86 Native Tools prompt on Windows. Use a fresh build directory or move the previous app bundle before rebuilding.

The script checks the pinned archive and plugin SHA-256 digests, compiles and runs the tests in temporary directories, then packages the installer in `build/installer`. The final `--verify` check reads the embedded ASI without opening a window or writing to a game folder. Windows builds use the static MSVC runtime. macOS builds use an ad hoc signature. Neither package has a publisher certificate.

## Scope and recovery

The folder picker accepts a game directory, common Arizona launcher paths, or a Sikarugir wrapper with a recognized game layout. A matching file name does not verify a client version or server compatibility. Only the selected game directory is scanned for existing ModernCore files. Check other plugin directories manually.

Setup recognizes `ModernCore.asi` and `ModernCore(tg @softik_inquisitor).asi`. Backups go under `%LOCALAPPDATA%\ModernCore\Backups` or `~/Library/Application Support/ModernCore/Backups`. If setup is interrupted, preserve any files in `.moderncore-install` and check the backups before starting the game. To revert, close the game and launcher, remove the installed ASI, then restore the prior INI and one previous ASI.

ModernCore by Softik Inquisitor - https://github.com/xKumorio/ModernCore

Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor)

Modified fork and installer by xinitkey. [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/). See [LICENSE](../LICENSE).
