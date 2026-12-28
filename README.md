# e3_roadrage

A fork of SimsponsRoadRage--QilinRecomp that runs the E3 2001 build of The Simpsons: Road Rage

## Windows launcher

**[Download the prebuilt Windows x64 launcher (ZIP)](https://github.com/crede03/e3_roadrage/releases/download/e3-1.0.0/e3-roadrage-1.0.0-windows-x64.zip)**

Extract the ZIP, open **Play E3 Road Rage.exe**, and select your extracted 12 May 2001 Xbox E3 Alpha disc folder containing `default.xbe`. The bundled compiler builds the runner locally on first use. No separate source download is required.


## AI disclaimer

For the sake of clarity, I must say that Codex was used heavily in the creation of this fork. If you're looking to avoid AI-assisted recomps, roadrage-e3 isn't for you.



## Why does this exist?

The Simpsons Road Rage's E3 prototype is a rather fascinating build - it has a more cartoonish art style compared to the final game, Evergreen Terrace and the Entertainment District are connected as one map, and there's tons of cut art and voice lines.



However, the build requires an Xbox Alpha Development Kit to run. Given the fact I don't have the patience of a saint and a few grand kicking around just to play an obscure build of a game that's considered by most to be pretty mid, it's much easier to point a coding agent at the fantastic Qilin project XQc style and tell it to port the game and 'make no mistakes' (I promise it was more technical than that)


## Features

- Windowed Vulkan rendering, stereo sound and controller support.
- Press **F10** for session-only cheats. Unlock drivers and five supplied maps, add 30 seconds, freeze or resume the timer, or toggle player vehicle collision bypass.
- Mountains has no dedicated track on this disc. Drivers configured for the missing Family Sedan mesh use the supplied Pink Family Car mesh.

## Build from source on Windows

Install Visual Studio Build Tools with Desktop development with C++, the Windows SDK, CMake and Git. Use an extracted copy of the registered 12 May 2001 Xbox E3 Alpha, including its adjacent disc files.

From the source folder, run:

```powershell
.\build-e3.ps1 -Disc 'C:/path/to/extracted-E3-disc'
.\build-e3\Release\roadrage_e3.exe --data-dir .\e3-player 'C:/path/to/extracted-E3-disc'
```

The release contains the build sources. The script generates the lift and builds the runner locally from your disc. Keep the disc and generated build output outside anything you publish. See [the Alpha build documentation](docs/multi-game.md#road-rage-e3-alpha-12-may-2001) for captures and diagnostics.

Upstream documentation is preserved in [README-upstream.md](README-upstream.md).

## Contributors

- **[OpenAI Codex](https://github.com/codex)** — contributed to the E3 port, cheat menu, and Windows launcher packaging.
