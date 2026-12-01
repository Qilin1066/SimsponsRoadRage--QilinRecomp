# Changelog

All notable changes to this project are recorded here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/). While the recompiler is being built, a minor bump (0.**x**) marks a milestone and a patch bump (0.x.**y**) a fix. 1.0.0 will be the first build that plays the game. Past entries are never rewritten.

## [Unreleased]

## [0.1.0] - 2026-12-01

### Added
- The project, seeded from BarbieWildHorseRescue--QilinRecomp 0.17.1 (the newest original-Xbox sister, itself from GBTGhoulies--QilinRecomp): the recompiler (`qilin`: XISO, XBE, function discovery, the x86 lifter), the runtime (kernel, scheduler, the Vulkan 1.3 renderer, the mixer, SDL3 platform layer, the F1 settings menu), the player kit and its launcher, the tests and CI. Renamed for The Simpsons: Road Rage; nothing about the other game is kept: `recomp/src/game.hpp`'s tables, the code regions, the game's hooks and native functions are empty, and the native Direct3D and DirectSound still carry the other game's XDK internals until they are ported to this build (XDK 4034; DirectSound 3936).
- The supported build recorded: the USA release (EA-019, title ID 45410013, built 2001-10-27), SHA-256 `ffd49eb8…9410`.
- `xdk_symbols.inc` (315 XDK functions named by XbSymbolDatabase) and `xdk_ret_bytes.inc` (271) generated from this game's `default.xbe`.
- The documents, scripts, player kit, CI and `.recomp.json` describe this game (Radical Entertainment / Electronic Arts / Fox Interactive, 2001) and this project's state: early, the game not yet running, no download released. Barbie's validation record is gone.
