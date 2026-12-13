# Custom Dialogue Handler

A standalone Windows utility for combining overlapping Ocarina of Time mod files for Lichii. No Cheat GUI installation is needed.

## Use it with Lichii

1. Extract the entire Windows ZIP and open **Custom Dialogue Handler.exe**.
2. Select your original Ocarina of Time **.nup** game file and the game's **0400486024DEC000** mod folder. In Lichii, use the game's **Open Mod Data Location** action to find it.
3. Enable the standalone mods you want in Lichii. If you use the bank, pick either **Banker Only** or **Banking and Bottles**.
4. Close the running game, then click **Build dialogue overlay**. Start Zelda in Lichii after the build finishes.

The app reads Lichii's enabled states. It creates its own **! Custom Dialogue Handler** folder in the game mod directory and leaves the standalone folders alone. Rebuild after adding, updating, enabling, or disabling mods. The handler removes its generated folder when the enabled mods no longer need an overlay.

The handler combines supported language archives, dialogue records, game-data additions, and resource size tables. Mods that edit different lines can share an archive. If edits to the same interaction cannot be combined safely, the handler reports the overlap and clears its previous overlay. Resolve the overlap before launching that mod combination.

The Windows package contains no game files. It reads the stock files from your own NUP. The old combined Bank + Epona test packages should be disabled when using the standalone mods with this handler.

## Build from source

Requires CMake 3.21+, a C++20 toolchain, Qt 6 Widgets, and zstd. On Windows with MSYS2 UCRT64:

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build

To create the Windows release ZIP and the matching source ZIP, run **Package.ps1** from PowerShell. It defaults to the project's UCRT64 installation path. Set **-Msys** to use a different path.

For scripted builds of an overlay, use **Custom Dialogue Handler.exe --apply <game.nup> <title-mod-folder>**. A nonzero exit code indicates failure.

Licensed under GPL-3.0-or-later.
