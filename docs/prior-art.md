# Prior art

## The sister projects on the same console
**GBTGhoulies--QilinRecomp** and **BarbieWildHorseRescue--QilinRecomp** (the same owner, the same licence) are static recompilations of other original-Xbox games. Barbie's was seeded from Ghoulies' and went from seed to playable in 64 commits; this repository was seeded from Barbie's (v0.17.1) and follows both in everything: requirements, architecture, tools, tests, the runtime's shape, the settings menu, the downloads. GBTGhoulies' `docs/prior-art.md` reviews the other original-Xbox recompilation efforts (sp00nznet's xboxrecomp, TGP482's XboxXBERecomp, a Halo 2 matching decompilation, XbSymbolDatabase, Anybox) and records the decisions drawn from them; they hold here unchanged and are not repeated:

1. Zydis as the decoder, vendored, cross-checked against LLVM on every instruction.
2. XDK library functions named with XbSymbolDatabase (MIT) signatures; our own only where it lacks the game's XDK build.
3. Guest registers in host locals inside each lifted function, a context struct at call boundaries.
4. An unknown instruction or a decode failure is a build error; an unknown indirect target at run time is a trap with the address logged.
5. The memory aliases the game uses are found during bring-up, and an access anywhere else stops the runtime naming the address (a fault handler, or every access checked with `QILIN_CHECKED_MEMORY`).
6. x87 precision control honoured, transcendentals from a bundled implementation with the same bits on every host.
7. The main loop's timing analysed early (fixed or variable step decides how high refresh rates are done).
8. xemu running the original game is ground truth.

What is taken from those projects is code and method, never facts about their games: every address, region, count and convention in them describes another executable built with another XDK (Ghoulies 5659, Barbie 5558; this game is 4034, its DirectSound 3936). Here they are all measured again (`recomp/src/game.hpp` started empty). Ghoulies also lifts the Bink video library; this game links Bink too (its movies are `.bik`), so Ghoulies' handling is the model for that.

## This game
- **The Simpsons: Road Rage**, developed by Radical Entertainment and published by Electronic Arts with Fox Interactive; on the Xbox in North America on 1 December 2001, also on the PlayStation 2 and GameCube ([Wikipedia](https://en.wikipedia.org/wiki/The_Simpsons_Road_Rage); Wikidata Q2031634). The supported release is the USA one, EA-019; its executable was built on 27 October 2001.
- **xemu** rates the game (title ID 45410013) "Perfect", playable from start to finish ([xemu.app/titles/45410013](https://xemu.app/titles/45410013/), a report of February 2023 on xemu 0.7.83), so the ground truth is there to compare against.
- **No recompilation, decompilation or port** of the game was found (searches of 2026-12-01, GitHub and the web). If one turns up, record it here with its licence before reading any of its code.
- **Its archives** are Radical's RCF ("Radcore Cement") files. Donut Team's modding documentation says Road Rage and The Simpsons: Hit & Run share version 1.2 of the format, which their RCF builder reads and writes ([Lucas' Radcore Cement Library Builder](https://docs.donutteam.com/docs/LucasRadcoreCementLibraryBuilder/Intro)); their Pure3D chunk list marks some chunks as Road Rage's ([Pure3D chunk types](https://docs.donutteam.com/docs/pure3d/chunk-types/all-types)). Neither page describes the layout. The runtime opens files for the game's own lifted code to read, so it needs no RCF reader; the format matters only for knowing what the game loads while debugging, and anything recorded about it here comes from this game's own reading code.
- **Not used:** the leaked source code of The Simpsons: Hit & Run (Radical's next Simpsons game, 2003) is unlicensed; it is never read, cited or taken into this project.

## References
- **xemu** (run, never read into this code) for behaviour and pictures.
- **nxdk**'s kernel export list (CC0), vendored.
- **XbSymbolDatabase** (its library MIT, its signature database ODbL-1.0) at commit `20eced5`, its library and signature database vendored in `third_party/xbsymboldatabase` and run by `qilin lift` to name the XDK functions of the build it lifts (`recomp/src/xdk_scan.cpp`).
- The Xbox DVD file system as publicly described (the volume descriptor, the directory tree); `recomp/src/xiso.cpp` is written from that description, with no code taken from an extraction tool.
