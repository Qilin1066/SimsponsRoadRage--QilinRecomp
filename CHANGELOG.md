# Changelog

All notable changes to this project are recorded here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/). While the recompiler is being built, a minor bump (0.**x**) marks a milestone and a patch bump (0.x.**y**) a fix. Version 1.0.0 targets complete Road Rage playability. Past entries are never rewritten.

## [Unreleased]

- This update builds the whole game once more, as at the first start; your saves and settings stay as they are.
- Road Rage's E3 2001 demo, the half-finished game shown that May, is a game of its own in the list: choose the folder of its disc (its program is `simpsons.xbe`). It plays from the title to the high scores, on wide screens too.
- Road Rage's loading pages are much shorter: the way into a race takes about 1 second where it took 5, the way out of it 1.4 where it took 9, and another try of a mission loads faster too (with the frame rate set to "the game's own" it stays as on the console).
- Road Rage's own cheats are switches in the settings menu (Game page): night, more cameras, seen from above, two players side by side, no map, slow motion, flat people, special moves, collision boxes and the time trial. The button codes work as before. With a cheat on, a mission you win doesn't count, by the game's own rule; the menu says so.
- Road Rage: player 1 can drive a hidden car, chosen on the Game page: Mr Burns' limousine, the nuclear bus or the red brick car.
- Road Rage: the films before the title screen can be left out (Game page). "View Movies" shows them as ever.
- Road Rage: the field of view of a race can be set from 80% to 140% of the game's own (Game page).
- Mods: a folder in the data folder's `mods`, laid out as the disc is, has its files read in place of the disc's, and a folder in it named as one of the game's `.rcf` archives replaces single songs, sounds and pictures inside that archive. The Game page lists them, each with a switch.
- On a graphics card that can't keep up with 60 frames a second, the automatic render resolution goes down a step by itself, and back up if that brought nothing (Display page; it can be switched off).
- Render resolutions of 5x and 6x the original (up to 2880 lines), for large screens and the smoothest edges.
- Window size (Display page): the picture at a whole multiple of the original's size.
- On a laptop: 60 frames a second at most while it runs on its battery (Display page; off until you turn it on).
- The menu says how many pictures of a texture pack were found, and when a pack or a mod is still in its archive, or a mod has no file the disc knows.
- A mod unpacked with a folder around it works too.
- Buttons in the menu open the folders of the mods, the textures and the screenshots.
- "Copy details for a report" also has the system's version, the processor's threads, the memory, the size drawn at and the kind of controllers.
- Texture packs can have DDS pictures (DXT1, DXT3, DXT5, BC7 and 32-bit) beside PNGs, pictures of any size no longer glitter in the distance, and the log says when pictures are there whose names no texture has.
- Road Rage: a race without its HUD, for screenshots and videos (Game page).
- The mouse's buttons can be set as controls.
- A dead zone for the triggers (Controls page), for a controller whose trigger no longer rests at nothing.
- Gentler steering with the keyboard, its arrows too (Controls page): a key can turn the wheel over up to half a second instead of all at once.
- Road Rage: steering by tilting the controller, one with motion sensors such as a DualSense or a Switch Pro Controller, or the phone itself (Controls page).
- Road Rage: a gas pedal that stays down, for hands that tire: one press of A or the right trigger holds it, the next lets it go (Controls page).
- Two players at one keyboard (Controls page): the arrows and the keys beside them, or the number pad, are controller 2.
- A controller's Share or Capture button saves a screenshot, where no control and no mute is on it.
- After a crash the next start says so, and the report is kept in the data folder (`crash-report.txt`), also where the game was started without the launcher.
- A wireless controller whose battery is nearly empty says so on the screen, once.
- With several controllers, any of them can be made controller 1 from the Controls page, a fifth one too.
- With several controllers, each can be shaken from the Controls page, to tell which is which.
- A controller whose buttons aren't known is named on the Controls page, with a button that lets it play.
- Nintendo controllers: A, B, X and Y can count by their letters instead of by their places (Controls page).
- Linux: a controller your account may not read is named on the Controls page also while another one is connected.
- A window surface lost in the moment the graphics card is chosen no longer ends the start of the game.
- The launcher says where the unpacked disc and the compiled files go as you choose your disc, and lets you pick another folder there.
- Linux and Steam Deck: the downloads read Nintendo's Switch 2 controllers by USB cable (they need the system's libusb, and leave to open the controller, which the `steam-devices` rules give).
- Setting the game up in Recomp Launcher, or with `--setup`, says before the disc is unpacked, not minutes later, that Vulkan 1.3 or room on the drive is missing. A folder with too long a path is named as the reason when a build fails.
- Recomp Launcher no longer asks for another disc when the drive is too full to unpack the one you chose: it says so.
- Linux: started by a program that is an AppImage, the launcher no longer takes that program's libraries for a missing graphics driver.
- "This download is incomplete" is said only when a file is gone. A file that an antivirus holds for a moment is waited for.
- The launcher starts faster from FAT and exFAT drives (many USB sticks and cards): the game's files are no longer read whole each time.
- Files that Finder or Explorer leave in the download's folder no longer have the game built again.
- Linux: the game is compiled for one C library version (2.35) instead of your system's own. It keeps starting after Bazzite, Silverblue or SteamOS go back to an earlier image, and inside a Flatpak's or Steam's container.
- Linux on ARM: the game is compiled for every 64-bit ARM processor, no longer for what the compiler takes yours to be. On some, such as the Snapdragon 8 Gen 2, that could end a game with "illegal instruction".
- A save cut off by a crash or a power cut is put back in more cases: with a part of it missing in the middle, and where the history had no copy yet. An older save is never put over one the game made since.
- Your saves as one file: the launcher's More page (and `--export-saves`) packs all of them into a .zip, to keep or to take to another computer, and takes such a file in again. The saves it replaces are kept first.
- Every start backs the saves up where something changed, the last 30 times. The launcher's More page, or `--restore-saves`, goes back to one of them.
- Road Rage takes saves copied from an Xbox. It said "damaged".
- Road Rage: where a save really is damaged, the game now says that earlier states are kept, and where to find them.
- The boxes that come before the game's window opens, or as it stops (the data folder in use, a full drive, a graphics driver that failed), are in German, French, Spanish and Italian too.
- Notices about a save name it as you named it in the game. They said "A.SAV" for every one.
- The game says so when it puts back a save that was cut off by a crash or a power cut, and when an earlier save you chose is in place, or couldn't be.
- "21:9 ultrawide" is 21:9 exactly. It was a hair wider.
- A short lack of memory while the compiled shaders are saved no longer ends the game.
- NVIDIA cards: a crash that could follow when the graphics card stopped and was started again is mended.
- FSR 3 and its frame generation: the first pictures after turning them on show the game alone, nothing left over from what the graphics card's memory held before.
- A stick or a button that hangs as the settings menu is closed no longer holds back the other controls.
- The full screen takes the refresh rate of the monitor it is on, also after it was moved to another one.
- Windows: texture packs can load PNG files from folders with very long paths.
- Mute: a switch on the Game page, and a key or a spare controller button of your choice for it.
- Night mode (Game page): quiet sounds louder and loud ones quieter.
- Try the controllers (Controls page): each controller's sticks, triggers, buttons and battery. The menu leaves the controllers alone meanwhile, so that every button can be tried; hold B for a second to close it.
- Quick choices (Display page): Light, Balanced or Best, and Least delay.
- The frame rate counter (F3) says at what size the picture is drawn, and when the automatic resolution went lower.
- The frame rate counter (F3) says what holds the picture rate back when it falls behind: the graphics card or the processor.
- Phones and tablets: move the buttons on the screen to where your thumbs are.
- Android: the phone's own motor can play the game's rumble while no controller is connected, and can be felt at each press. Both are off until you turn them on.
- Phones and tablets: fewer pictures between the game's own while the device is hot or saves its battery.
- The settings menu, standing open, takes far fewer pictures from the graphics card while nothing changes.
- The game no longer writes the graphics driver's compiled shaders in the middle of play, but while the settings menu is open, or when you quit; the window closes at once.
- Texture packs: PNG textures load faster. Screenshots and dumped textures are smaller files.
- A guide for when something goes wrong: docs/troubleshooting.md.
- Windows: the game no longer freezes for good where a graphics driver has something to ask the window while the screen changes or the game closes (#8).
- Where a graphics driver has no answer for a moment while the screen changes its mode, the game tries again for up to ten seconds. It ended (#8).
- When the window's surface is gone (the screen changes, the driver is updated, a remote session takes over), the game goes on without a picture for up to half a minute, and shows it again as soon as it can. It ended after ten seconds.
- With two graphics cards: when the window goes to a screen that the card in use can't show it on, the game goes on at once with the card that can, and says so. It ended.
- Scarface: the sky and the sea are in their places. In the training camp the sky ended above the horizon, and the sea lay over the ground, the fences and the houses.
- Windows: when the game froze and Windows closed it, the launcher says so. It gave a number, 0xCFFFFFFF (#8).
- Crash reports and F9 captures leave out your account's name in Windows' short folder names too (`C:\Users\ALICES~1`), and on Linux where the home folder is a link, as on Bazzite, and where a tool prints an accented name in Windows' own code page (#9).
- Started from Recomp Launcher for the first time, the game shows how to open its settings menu, as it does everywhere else.
- Hit & Run (USA, Japan): the launcher's saves backup, "Take in saves" and "Open the saves folder", and Recomp Launcher's copy of the saves, are the game's own saves. They looked in a folder the game didn't use. Saves made before are copied to the new folder at the next start, and stay where they were too. Where both folders have a save, the later one is used, and one it replaces is kept in `saves-before`.
- Hit & Run (USA, Japan): Fullscreen and Volume can be set in Recomp Launcher.
- Android: the game's controls work again as soon as it is touched, where another app's floating panel keeps the focus. They stayed dead until the panel was closed.
- Android: a change of the phone's text weight, language form or mobile network no longer ends the game.
- Android: back from another app, also after a quick switch, the picture goes to the window's new surface at once. One that was gone again already ended the game.
- Android: when setting the game up fails, the reason is kept in the log the app shares (without the names of your folders), and a file it can't read or write is named in a sentence in your language.
- Android and iPad: when the system runs short of memory, the game gives some back.
- When the graphics device is lost, the log says what the driver knows of the reason.
- Graphics chips that can't count the visible pixels of a glare draw it whole or not at all. The game ended at the first one.
- On wide pictures, a picture placed in a way the game's widescreen doesn't know is drawn as the game made it. The game ended.
- Sound: when the system changes to another playback device (a Bluetooth headset connecting), the game no longer stands still until that one is open.
- Steam Deck: in game mode the full screen box in the menu is the desktop's setting only, F11 leaves the game over the whole screen, and the screen's refresh rate is left to game mode.
- A message the game writes for the console's debugger goes into the log. It ended the game.
- When one of the game's own checks fails, the message names the check and what the game said of it.
- The first press of Enter, or of a controller's A, does what the menu's highlighted button says, in its questions too, and a key held since the game answers nothing. It did nothing where a mouse or the program itself had opened the question. The same goes for the launcher.
- Launcher 48: moving the files folder, or unpacked discs, to another place no longer loses the rest of a file the drive couldn't read to its end. Such a file stays where it is, and the launcher names it.
- Road Rage: on a wide screen GAME OVER's sign keeps its shape as it comes in from the right. It was pulled wide with the picture.

## [0.9.0] - 2026-12-27

- Road Rage: above 60 pictures a second the camera follows a fast car as closely as at the original rate. It hung back a little.
- The Controls page names the keys in the menu's language too: Space is Leertaste in German, Espace in French, Espacio in Spanish, Spazio in Italian.
- The settings menu and the hint at the start call a controller's buttons by the names on your controller: View and Menu, Create and Options, Cross or Circle, instead of an Xbox 360 controller's.
- Android: the app speaks German, French, Spanish and Italian as well as English: your phone's language, or the one chosen for the app in Android's settings.
- Phones and tablets: less traffic to memory for each picture. The depth of a finished picture, which the next one nearly always throws away, is no longer written out; where it is wanted after all it is drawn again. The picture is the same.
- Road Rage's opening and title screen run at 60 pictures a second again where they fell to 48, with far less work for the processor: the game's loading thread, waiting for something to load, kept a whole core busy and the game waiting.
- Windows: less work for the processor before each picture. The game watched the clock for the last 2 thousandths of a second, an eighth of the time at 60 pictures a second; now only for as long as this computer needs to be on time. (The original frame rate keeps the whole of it.)
- Laptops and handhelds: while the game waits for its next picture the processor can rest. A clock woke it a thousand times a second.
- The settings menu, its notices and its questions speak German, French, Spanish and Italian as well as English: your system's language, or the one you choose under "The menu's language" on the Game page. If a wording reads wrong in your language, tell us and it is corrected.
- Long texts and buttons in the settings menu stay inside the window, on small screens too.
- Phones and tablets: the settings menu leaves out what only a computer has (function keys, muting for another window).
- When the graphics driver stops or is updated while you play, the game waits for the graphics card and goes on where it was. It ended, and what wasn't saved was lost. (Not on a Mac or iPad.)
- Hit & Run: the launcher's preparation after a build gets as far as Springfield. It ended in the opening movies, so the first play stopped for up to a third of a second at the menu and as the first level began.
- Mac: the game's picture is shown in its window. The window could stay black, with the game running and heard behind it.
- A save that can't be written (a full drive, a folder that can't be written to) is told on the screen, with the reason and what to do.
- Phones and tablets: on a new installation the settings menu opens, with the game paused, when another app comes to the front (a call's screen, the notifications). "Pause when another app is in front" in the menu turns this on or off.
- Steam Deck: in game mode the game starts full screen. Its small window was enlarged and blurred.
- Sound: on a Bluetooth headset whose microphone is in use, and other devices of a low sample rate, music and voices no longer have a harsh hiss or ringing over them. Every other device sounds exactly as before.
- The earlier saves in the menu (About, "At the next start"): after your computer's clock was set back, the newest copy is the first in the list, and each choice gives back the state it stands for.
- The earlier saves in the menu: saves made a few seconds apart, one after another, become choices of their own. All of them were one choice, the state before the first.
- An earlier state of a save is given back whole. A file of it could come from an older copy or be left out.
- Less work for the processor in a race: a draw costs the game's main thread about 8% less, and music and filtered sounds are mixed in about two thirds of the time. The picture and the sound are the same to the byte.
- Less work for a graphics card with memory of its own: it keeps the scenery there instead of fetching it from the computer's memory for every picture. In a race a GTX 1080 Ti needs about half as long for a picture at the original resolution.
- The launcher's download line and building time are wholly in German, French, Spanish and Italian. The time left was in English.
- The launcher calls a disc image damaged only when it is. A full drive or a folder that can't be written to is named for what it is.
- Windows: a download or update in the launcher that breaks off goes on where it stopped. It began again from the start.
- The launcher finishes an update that was cut off (a power cut, say) the next time you start it, and its leftover folder of over 1 GB is removed. A "Play ..." file to start is always there.
- The launcher's Update button finishes. 0.8.0 and 0.8.1 still stay at "Unpacking and installing..." when updating to this version, though it is in place by then: end the launcher (on Windows with Task Manager, or restart the computer) and start it again.
- The launcher waits longer for an antivirus that is still reading the game it has just built, and tries once more when one is in the way, where the build used to fail.
- The launcher says so when its folder is on a drive that was taken out during a build, or when the drive with the temporary files is the full one.
- Linux, Steam Deck, Mac and Android: on a device busy with other programs the game's work goes first, as it already did on Windows. On Android the system is also told how much time the game's pictures need, so that it gives them fast enough processor cores.
- Building leaves less on the disk: the recompiled code goes once the game is built (not on a Mac), and on Linux no second copy of it stays in your home folder.
- "Room on the disk" in the launcher also shows the download itself and what updates that didn't finish left beside it, which can be removed there.
- The launcher's line on which file to choose is in German, French, Spanish and Italian too.
- Windows: the game starts a little sooner.
- Windows: the launcher finds a disc's files in a very deep folder, on a network drive too.
- Windows: when another program has several saves in use, the message names them. Of more than three it names two and says how many more there are. A save in a very deep folder is waited for too.
- Windows: a disc image can be unpacked into a very deep folder (paths of more than 260 characters), the game plays from there, and "Scan a folder for discs" finds discs there too.
- Windows: the game no longer keeps one core of the processor busy as long as it runs, so a laptop stays cooler and its battery lasts longer.
- Windows: a file with half a character in its name (rare) no longer ends the program when it lies beside the game's files.
- Mac, iPad and iPhone: textures seen from far away have the detail the game asks for, and FSR 3's sharper textures work. Metal ignored both.
- Android: a phone that goes off or restarts just after the game was built or copied no longer leaves half a game that counts as ready. The app sees that it isn't whole and offers to build it.
- Android: when memory is short and Android ends a part of the build, that part is started again, up to twice, instead of the whole build stopping. After that the app says that memory ran out.
- Android: a build that was cut off while the compiler was being unpacked is told of when you next open the app.
- Android: plain messages, with what to do, when the game has to be built first, when an SD card or USB drive is taken out during a copy, and when the phone doesn't give the app its storage. In that case the app asked for the game again; it now says that your game is still there.
- Android: a saves file that was cut off while it was copied is always refused, and your saves stay as they are. One cut exactly between two files was taken for whole, and the saves after the cut were gone from the game.
- A `gamecontrollerdb.txt` saved in Windows' Notepad is read in full. One saved as "Unicode" gave no layouts, one saved as "UTF-8 with BOM" lost its first.
- The screen may turn off, as in other programs, once the game has been paused and untouched for a minute: its menu is open. The game kept it lit, on a phone until the battery was empty. The game and its sound wait where they were.
- Android: the phone's screen is asked for the rate of the game's pictures where the frame rate is the game's own, 60 or a number of yours. A 90 Hz screen can then show each for the same time, and one at 120 Hz needn't refresh twice for each.
- Android: while the phone's battery saver is on, or Android's battery mode is chosen for this game, no more than 60 pictures a second are shown, whatever the frame rate setting says. The menu says so.

## [0.8.1] - 2026-12-25

- Windows: a save that another program (a virus scanner, a cloud folder, a backup) has open is no longer taken for lost or damaged. The game waits up to two seconds for it. If it stays in use, a message on the screen says so, and the save isn't written over or deleted until the game has read it.
- Android: the game stays in landscape, either way up. Held upright, it turned with the phone and was a strip across the middle of the screen.
- Android and iPad: changes made in the settings menu are kept when you leave the app with the menu open and the system ends it.
- Android: when the game is closed it gets up to five seconds to finish what it is writing. After one second a save or the settings still being written could be cut off.
- Linux: the launcher builds the game properly where it was started from another program's AppImage or in a shell with a developer's compiler settings (NixOS, say), and says plainly when the system's security rules (SELinux, AppArmor) refuse a program. On Bazzite and Silverblue its advice on Vulkan drivers names the right command.
- Messages about other releases of the disc say plainly that they aren't officially supported.

## [0.8.0] - 2026-12-25

### Added

- Road Rage: **F1 → Game → Holiday costume** puts Halloween Bart, Pilgrim Marge, Christmas Apu or New Year's Krusty on the character select on any day (#12). By the calendar, the default, keeps each to its own day.
- Split disc images (`NAME.1.iso` with `NAME.2.iso`, or `NAME.001`, `NAME.002` and so on) are read as one disc from whichever part is chosen. `Play Road Rage.bat` and `build-roadrage.sh` take a disc image as well as an extracted folder.
- Android: the app takes an `.iso` on the device itself, compiles several files at once, and shows why a disc is refused.
- The settings menu can be used with a controller alone: B closes it, L1 and R1 turn its pages, and keys and buttons can be removed. Every page can go back to its defaults.
- The Simpsons: Hit & Run's USA/Japan release (VU-021, version 1) can be built and played, beside the European one. The two share their saves. Experimental, as the European one is.
- Android: **Back up saves** and **Restore saves** take the saves off the device and put them back, from a PC too. **Stop** ends a copy or a build, a disc image split in parts can be chosen, and **Save troubleshooting log** has the game's own messages.
- Android: the one app builds and plays every supported game, not Road Rage alone. Add a disc and the app sees which game it is; several can be installed side by side, and removing one keeps its saves. A disc image needs room for one copy instead of two, copying and building go on while you use another app, a stopped build carries on where it was, and a backup holds every game's saves.
- **F12**, or a button on the **Display** page, saves a screenshot in the data folder's `screenshots`, without the menu.
- **Controls**: the keyboard can be player 2, 3 or 4 while controller 1 is connected, the sticks have a sensitivity, and **Try it** lets the rumble's strength be felt.
- **Game → Pause when I leave the window**, off by default, pauses the game when another window takes the focus or controller 1 is unplugged.
- **Touch controls** on Android, iPad and iPhone: with no controller connected, touch the screen for one drawn on it. Its size, how solid it is and a left-handed layout are on the settings menu's **Controls** page, and the menu works by touch.
- **Game → Saves** puts a save back as it was before one of its last changes, at the game's next start. The save as it is now is kept too.
- Steering wheels are controllers: the wheel steers, the first two pedals are the triggers, and the buttons can be changed on the **Controls** page.
- A controller's paddles, touchpad button and Share or Capture button can be given to any control.
- **Display → Graphics card** picks the card that draws where a computer has several.
- **Game → Pause when the computer sleeps**, on by default, opens the menu when the computer has slept in the middle of the game.
- The launcher is new (40): the big files can go to another folder or drive, split disc images are joined, the window speaks German, French, Spanish and Italian, and a stopped download goes on where it was. The first start after this update compiles the game once in full.
- **Game → Open the data folder** and **Copy details for a report**, for sending a report.
- **Display → Colours**: brightness, contrast, gamma and saturation, and an aid for three kinds of colour blindness. At their defaults the picture is exactly as before.
- **Display → Size of this menu**: 75% to 200%, as far as the window has room.
- **Display → Screen** moves the game to another monitor, in full screen too.
- **Display → Frame rate → A number of my own**: 30 to 500 frames a second, for variable refresh screens and to save power.
- **Display → Full screen at a multiple of 60 Hz**, off by default, for the frame rates **Original** and **60** on a screen whose rate isn't one (144 Hz).
- **Game → Mono**, **Balance** and **Sound latency** (20 to 200 ms; 60 as before).
- **Display → Graphics device** says why the chosen graphics card isn't in use, and the log says so when the computer has no graphics driver and draws in software, which is slow.
- Linux: a controller your account may not read is named in the menu too, with what to install.

### Changed

- **Quit the game** and the menu's resets ask first.
- The mouse cursor hides over the game after two seconds without a move.
- The games use the PC's time zone, so save dates and Road Rage's holiday costumes follow the local date.
- **Original** display settings use the console's draw distance too.
- Both Simpsons games take less processor time while playing: about 2 to 4% less on the main thread in a Road Rage race, about 9% less in a Hit & Run drive.
- The first build on your computer takes less work: about half as much on a Raspberry Pi, a quarter to two fifths less on other Linux computers, a fifth less on Android and a tenth less on Windows. Linux computers short of memory compile more files at once.
- Mixing the games' sound takes about half the time it did.
- Road Rage's and Hit & Run's main threads take about 5% less processor time, and the built games are smaller.
- Back and Start together open the menu without the game seeing either press. Back or Start alone reaches the game up to 0.15 s later than before.
- The settings and the window's place are written without holding the game up.
- After a start that never showed a picture, the next one leaves other programs' Vulkan overlays (Steam's, OBS's, RivaTuner's and others) out of the game. `QILIN_VULKAN_LAYERS=on` keeps them, `off` always leaves them out.
- The log names the computer, the graphics driver, the overlays loaded and the settings that aren't at their defaults, and says what the game was waiting for when no frame has come for 15 seconds.
- Android: Back opens and closes the settings menu. **Quit the game** is in it.
- With vsync and **Low latency**, frames wait for the one before to be on the screen, where the graphics driver can say so: less delay between a button and the picture.

### Fixed

- A save or settings file marked read-only (copied from a disc, or by a backup) can be saved again.
- A second damaged settings file is kept beside the first one's copy (`roadrage.ini.damaged.1` and on), and so is the copy of a file with lines that couldn't be read (`.bak`, `.bak.1`): the newer one replaced the older.
- Signing out of Windows or shutting it down with the game open finishes the save being written, and the game ends in order.
- A short lack of graphics memory while a frame is handed over no longer ends the game: it is tried again for up to three seconds.
- When the game stops with an error, it first finishes a save being written (two seconds at most), and the report names the place in the program and in the game. A second part of the game failing meanwhile no longer cuts the report off.
- A computer that can't start another thread draws on the game's own, and does without texture packs, instead of ending the game.
- Linux: the game notices that the computer slept, as it does on Windows.
- The mouse cursor, hidden over the game after two seconds, stays while a mouse button is held and shows while another window has the focus.
- Road Rage: on wide screens, the timer no longer flickers between two places behind the **Mission Over** board, and the mission's count and the money behind the pause menu no longer move next to the board (#11). With the custom HUD placement, the timer no longer sways as the clock beside it pulses.
- Saves: a full disk no longer costs the save being written over, a save is written through to the disk as soon as the game closes it, a file held for a moment by a virus scanner or a cloud folder is tried again, and saving the same thing again no longer pushes older versions out of the save history.
- Two copies of any of the games can no longer write over each other's saves; a data folder that can't be written to is reported before the game starts.
- After the PC sleeps, the game carries on from where it was, without a jump in time or a long freeze.
- Memory no longer grows for as long as Road Rage or Hit & Run is played, and large texture packs need much less of it.
- Road Rage: side-by-side races on 5:3 screens no longer stop the game, and custom HUD placement treats both players' views alike.
- Changing the volume, muting in the background and opening the settings menu no longer click.
- The game no longer drops to about four frames a second behind other windows on some desktops, and no longer ends when the graphics driver refuses the window for a moment, video memory runs out while spare images could be freed, or its cache file is damaged.
- The menu's text fits narrow windows and stays readable on dense screens, letter keys have names on Russian and Greek keyboard layouts, and settings that can't be saved say so on screen.
- A disc file that is packed, cut short, incomplete or another console's is named as that, with what to do. Extraction checks for free space first, and one that was interrupted no longer passes for a whole disc.
- Building Dark Summit, Crash Tag Team Racing, Hit & Run or Scarface from source with CMake links again.
- Road Rage: the longest freeze while a race loads is about a third of what it was.
- Road Rage: with FSR 3 upscaling, the car's shadow is where it belongs and the pickup rings are whole.
- Road Rage: on wide screens, Krusty is inside his television on the rating screen, messages slide in and out without a jump, and the HUD stays put when a cheat hides the map. With custom HUD placement, the destination's caption no longer appears before its picture.
- Road Rage: the night cheat's sky stays black with a longer draw distance.
- Road Rage: on wide screens, the clock and money stay put at GO, as their digits change, and when **GAME OVER** or **MISSION COMPLETED!** comes up, and the trip's stopwatch flies smoothly into the money.
- Road Rage: with custom HUD placement, the clock, money and map keep their place while a passenger rides, the flag and money no longer jump under a destination's picture in a head-to-head, and the second player's map moves too.
- Fewer hitches in Road Rage's menus, and turning SMAA or FSR off gives its video memory back.
- Road Rage: speech, music and effects are clean: a faint rasp under every sound is gone, and engines and other looping sounds no longer tick as they repeat.
- Road Rage: at 120 frames a second and above, cars handle more nearly as they do on the console, over crests above all, and traffic brakes behind other cars as it should.
- Road Rage: **Loading...** no longer jumps after a head-to-head on a wide screen.
- Hit & Run: levels load faster at frame rates other than **Original**: a new game's first level in about 2 seconds instead of 7.5.
- Hit & Run: the 3D view, the films and the menus reach the picture's edges, without a line at the sides. On 21:9 screens the menu's television spans the picture and **MISSION COMPLETE!** stays in one line.
- Hit & Run: the game no longer stops when Professor Frink's car comes into view, which kept level 7 from being finished. On ultra-wide screens the mission's clock, count and icon stay together.
- Hit & Run: the game no longer stands still while it reads music and sounds from a slow or busy disk, and its scenes start with a shorter pause. On ultra-wide screens, mission cards are on black, and nothing flickers beside the films.
- Hit & Run: smoke from damaged cars is no longer thicker at high frame rates, and no stray line shows along the bottom of the menus and credits or under the circle that closes as a mission restarts. On ultra-wide screens, the phone booth's and the bonus game's pages fill the picture, the films are no longer stretched and cut off at the top and bottom, and the coin sits beside the coin count.
- Android: an interrupted import no longer leaves gigabytes behind, connecting a controller during a build no longer loses its progress, and a build short of memory carries on with one file at a time. Uninstalling offers to keep the saves.
- iPad: the log of a run that stopped is kept for the next start, and the disc folder is left out of the device's backup.
- Building from a clone: a wrong disc is asked for again, a moved project folder or a removed Visual Studio no longer blocks the build, and on Linux and macOS it no longer uses up the memory.
- Windows: a game started without the launcher that stops with an error says why in a box, instead of disappearing. A failed graphics driver no longer leaves a controller rumbling or a save's older copy unwritten.
- Windows: a game that ends because the computer has run out of memory says so, with what to do, whichever part of it ran out.
- Sound: **Sound output** takes effect as soon as it is chosen, and 5.1 carries the game's 3D sound behind you without a restart. Plugging a chosen headset back in no longer holds the picture. A disc drive that drops out more than once is waited for each time.
- Android: a disc folder whose storage doesn't tell its files' sizes is no longer refused as cut short.
- With more than one graphics device, the next best is used when the best one's driver doesn't start.
- Android: leaving the app during a game no longer risks ending it, and the game's clocks, sound and rumble stand still until you come back.
- A controller connected as controller 1 while the game holds a rumble takes it up.
- A **Sound device** chosen while no device can be opened is no longer forgotten: the game keeps trying it.
- Opening a list in the settings menu no longer ends the game on some graphics cards with vsync and low latency on, as they are by default.
- Alt+Enter with the settings menu open changes only full screen, and no longer presses the item chosen too. A key in `roadrage.ini` that the program keeps for itself is named in the log.
- Road Rage: on wide screens, the menus' sky fills the picture, their clouds no longer pop in and out, the options' lorry is whole and drives in from the side, and no pale line shows along the top. Side by side, both players' maps are at the side of their half.
- Road Rage: skid marks are as long at 120 and 240 frames a second as on the console.
- Hit & Run plays the same at high frame rates in more ways: sparks and dust no longer fly several times too far, coins glint and are drawn to you as they should, engines rev, car windows clear and cars settle in the right time, and jumps are the right height.
- Hit & Run at high frame rates: sounds fade and change pitch at the right speed instead of cutting off, and the camera takes the right time to move to a fixed or rail view.
- A save cut off by a power cut or a crash is put back from its newest copy when the game next starts.
- Windows: saving works in a data folder with a very long path.
- Road Rage: drivers bob in their seats as much at high frame rates as at 60.
- Road Rage: with custom HUD placement, the money in a head-to-head no longer jumps when the flag appears.
- FSR 1 sharpens the picture right to its edges.
- Windows: the game opens its files in very deep folders where Windows allows long paths.
- Android: a device that can't play says which Vulkan version it has and which is needed.
- Hit & Run at very high frame rates: a sliding car's engine and tyre sounds no longer stutter.
- Hit & Run in ultra-wide pictures: the arms that bring and take a mission's card come from the sides of the picture instead of appearing part of the way in.
- In The Simpsons: Road Rage, waiting passengers no longer vanish near the sides of a 21:9 or wider picture, and smoke and dust are as thick at high frame rates as on the console.
- The settings menu keeps Close, Quit and its tabs in sight as a page scrolls.
- Touch controls: a short tap on the camera's side clicks the right stick, for Hit & Run's camera.
- In The Simpsons: Hit & Run, a fade to black no longer flashes bright when a coin glints, and the radar's roads and houses no longer stay behind on their own as a film begins.
- A render resolution too large for the graphics card's memory is refused. It ended the game, and again at every start.
- The game goes on when the graphics card runs short of memory: SMAA, FSR 1, FSR 3 or frame generation turns itself off, large textures (a texture pack's, for one) are shown smaller, and a screenshot there is no room for is left out. Each of these ended the game.
- The settings menu says when the graphics card can't run the chosen render resolution, anti-aliasing or upscaling, and what is used instead.
- Shadows and decals laid on a surface can no longer drop behind it for a frame.
- FSR 3 and frame generation turn themselves off, and the log says why, on graphics hardware that can't run all of their passes.
- Hit & Run at high frame rates: slowly turning and tipping objects no longer stick, people no longer come and go faster on the street, jointed things no longer spring back too stiffly, and a slowly rolling car's spinning effect no longer stops.
- Hit & Run at high frame rates: the jumping cars cheat no longer throws cars far higher than on the console, cameras on a rail catch up at the right speed, and traffic no longer answers your horn too eagerly.
- Road Rage: knocked-over objects no longer drop through the ground. The original game does this too, now and then.
- Road Rage at high frame rates: posts and signs that lean over slowly no longer almost stop on their way down, knocked objects come to rest when the console's do, and the arrow turns to its aim at the console's pace.
- Road Rage: signs, bins, lamp posts and cars you knock away slide and tumble as far at high frame rates as on the console. At 240 they stopped about four times as soon.
- **RecompLauncher** shows a whole disc image that matches Redump's record as verified, for every game, and knows all the games' saves for its backups and cloud saves.
- **Android app**: it says when a game stops by itself and what to do, and when a copy or build is done, also by a notification. It counts the space Android can free, reads folders and files kept online more reliably, keeps clear of the clock and buttons on Android 15, has an icon, works better with TalkBack and builds Crash Tag Team Racing and Scarface faster. A backup of a game you never saved in can't replace your saves.
- The downloads' instructions name the launcher's buttons and folders as they are, and the Raspberry Pi system that is needed.

- Graphics: the game no longer quits when the screen is switched off, the driver restarts or a remote session takes over (it waits up to 30 seconds for the window to come back). The picture fills 16:9 and other screens to the exact pixel, and thin lines no longer flicker when the render resolution is above the window's. Textures stay sharp under FSR 3 and use the game's own anisotropic filtering. Decals and shadows no longer fight with the surfaces under them on high-precision depth buffers. A minimised game drops to 30 fps instead of running flat out. Video memory is freed when SMAA, FSR or frame generation is turned off and after a screenshot, and running low on it no longer ends the run in several more places. On NVIDIA, quitting right after starting no longer crashes, and the pipeline cache is written only when it has changed.
- Texture packs: large replacements no longer shimmer in the distance, turning texture dumping on or off no longer reloads the whole pack, and a scene with many replacements no longer hitches.
- Sound: room reverb changes and switches off smoothly; 3D sounds no longer click as they move or start, and a restarted sound no longer replays the end of the last one; high-sample-rate devices no longer crackle; the sound device and speaker layout chosen in the menu apply at once; a device that comes back fades in, one that keeps running short gets a longer cushion, and with no sound device the game no longer pauses every second to look for one.
- Saves and disc: a save that fails half way is put back as it was, the save folder no longer lists Finder's, Explorer's or the runtime's own files to the game, and MoveFile works. A disc read cut short by a drive that went away is retried for a few seconds and otherwise reported. Failed file operations are named in the log.
- Off Windows the frame pacing spins far less; the guest clock rests under the settings menu; running out of memory is a named stop that finishes saving first; uncaught exceptions on any thread are logged, and the log keeps its last lines when the game is killed.
- Settings: a settings file damaged by a power cut is replaced by the last good one, an edit made to roadrage.ini while the game runs is kept as roadrage.ini.edited, and the file is no longer rewritten when nothing changed.
- Controls: Alt+Enter no longer presses Start when Alt is let go first; a trigger or stick given a button no longer flickers at its press point; controllers SDL doesn't know can be added with a gamecontrollerdb.txt in the data folder, and unknown or (on Linux) unreadable controllers are named in the log.
- Window: the game remembers where its window was and how big; a window that opens behind another no longer takes controller input; the screen can sleep while the game is minimised; the mouse pointer no longer reappears after a resize. The F3 frame-time counter covers the last 20 seconds at any refresh rate.
- Android: the game fills the screen; a TV remote works the menus without taking controller 1; disc folders with DEFAULT.XBE in capitals import; a cut-short cloud copy is refused, and a folder copy checks for room first.
- Lifted code: float compares, 32-bit divides, square roots and float-to-integer truncation run as the host's own instructions, packed SSE uses NEON on ARM64, and lifted files compile faster.
- Building from a clone: a failed step shows its first errors and a likely cause and keeps everything in build-game\build.log; a pull that fails says why, including a folder another Windows account owns; the PC stays awake during the build.
- Crackling sound on a busy computer: the longer queue meant for it never came, as the check for a dry sound device never saw one. It now grows when needed and shrinks again after ten minutes without a gap.
- The sound mixer runs ahead of the game's own threads, so other programs disturb it less, and a new default sound device that takes its sound in larger pieces (a Bluetooth headset) gets a longer queue.
- A chosen sound device that keeps refusing is asked again ever more rarely instead of every second.
- Saves: a copy left unfinished by a power cut or a crash is published at the next chance instead of thrown away, and a save cut off at that moment is put back from it. On macOS and iPadOS saves are written through to the drive itself.
- A short tap of a key or button while the picture is slow isn't lost.
- When the computer is short of memory for a moment the game waits up to two seconds instead of ending.
- Closing the console window, logging off, Ctrl+C or a closed terminal ends the game in order, with its files written.
- A graphics card that stops answering ends the game with a message after 30 seconds instead of leaving it frozen for good.
- A damaged pipeline cache is noticed before the driver reads it, and each graphics card keeps its own.
- A window whose picture stops coming is set up again after two seconds. Android: the picture is no longer squeezed on devices that turn it themselves.
- Linux and macOS: the game no longer ends when the program reading its log goes away. A crash of any kind says what and where it was.
- One refused window image, a minute away and another refused one no longer end the game.

## [0.7.5] - 2026-12-21

- Expand Xbox disc inputs and graphics settings.
- Fix widescreen rendering and display settings in Hit & Run.
- Redact local profile paths in crash reports and GPU captures.

## [0.7.4] - 2026-12-19

- The Mac launcher's **Play on iPad** action now builds and installs Crash Tag Team Racing, Dark Summit, The Simpsons: Hit & Run, and Scarface: The World Is Yours alongside The Simpsons: Road Rage. Each game installs as its own iPhone or iPad app with separate saves.

## [0.7.3] - 2026-12-19

- Show the settings shortcut hint only on the first launch.

## [0.7.2] - 2026-12-18

- Run the Android packaging scripts' syntax checks with Bash and continue checking POSIX scripts with both shells.

## [0.7.1] - 2026-12-18

- Tests: `qilin_menu_preview`'s ctest run draws and presents in a hidden window (`--hidden`), so running the tests never puts a window on the desktop or takes the focus; `qilin_menu_preview` reads its arguments as UTF-8 on Windows (a data folder outside the code page)
- macOS, Linux and Android: the game's threads get a 16 MB stack, as on Windows (512 KB on macOS, about 1 MB on Android, which the game's deepest calls can outgrow); Linux and macOS: a crash from a stack overflow is said in run-errors.log (the crash handler runs on a stack of its own)
- A stop the port reports (a part of the game it doesn't do yet) first finishes writing the files the game wrote and the save history's copies, so a save the game had just begun rewriting isn't lost with its backup
- A save that can't be written because the disk is full is reported to the game as a full disk, not as "access denied"
- XcSHAUpdate and XcHMAC (the save signatures) hash the game's memory where it is, and a length past the end of the address space stops with a message naming it instead of an out-of-memory exception
- Kernel: NtYieldExecution gives way to a ready thread of lower priority too, as the console's does; an alertable wait on an object that is already signalled returns it, leaving a queued APC for the next alertable wait; a thread suspended while waiting takes nothing it waits on until it's resumed
- Kernel: NtQueryDirectoryFile refuses a buffer too small for an entry before resetting its event, and on a short buffer gives the name's length as written; RtlTimeToTimeFields reads a time before 1601 (an unset FILETIME) as 1601-01-01 instead of stopping the game; NtQuerySymbolicLinkObject's buffer too small is STATUS_BUFFER_TOO_SMALL, an error, as the kernel's; NtOpenSymbolicLinkObject finds `D:` under ObDosDevicesDirectory() as `\??\D:`
- Sound: the 60 ms cushion ahead of the sound device is put back when the game's sound starts and after the settings menu closes, so the first sounds after them don't crackle; two sound devices of one name (two of the same headset) are listed apart, "Name" and "Name (2)", so the second can be chosen
- `qilin_run` refuses options that would be ignored or replaced without a word: `--press ""`, an option given twice, two scripts for one controller port, `--frames 0`, and `--dump-every` without `--dump-frames`
- `aspect` in roadrage.ini outside 4:3 to 4:1 is named in the log and left at its default, as the file's comment says (1:1 was read, shown in the menu and drawn at 4:3)
- A roadrage.ini with a line that can't be read (a hand edit such as `vsync = of`) is kept as `roadrage.ini.bak` before the menu writes it again without that line
- Settings menu: F11 and Alt+Enter switch full screen with the menu open, as its Full screen entry says; a switch the system refuses is said in the log and not saved as full screen; keys on the Controls page are named by the keyboard's own layout (an AZERTY keyboard's A key showed as "Q"), the file still keeping the key's place
- Unfinished temporary files a crash or power cut left in the data folder are removed at the next start
- Renderer: FSR 3's shared setup that failed part-way (out of memory) is taken up where it stopped instead of going on with an unmapped buffer; combiner output mappings and alpha-test functions the shader builder can't make stop with their name instead of an exception out of the game's code; the CPU's copies of the frame buffer stop, named, where the frame runs past guest memory instead of reading or writing past it
- `qilin identify --allow-disc-image` (the launcher's) on a folder holding the right disc image says to choose that image, instead of sending the player off to extract it with another tool; `qilin identify` finds the disc's folders where a file of the same name in other capitals is beside them (a case-sensitive folder)
- `qilin anchors`: a pattern whose address is past its last byte keeps its `|`
- `tools/build-roadrage.sh` finds default.xbe and the art, movies and sound folders whatever their case (an extraction may write DEFAULT.XBE), no longer fails to parse when run with `bash` (a quote inside `${...}`), and works with `CDPATH` set (cd printed the folder into the path); the packaging scripts clear `CDPATH` too
- `Analyse game.bat`: `-AnyBuild` analyses another release (it stopped at the first step with exit code 4, now said plainly); cancelling the file picker ends quietly
- The macOS app asks for macOS 14.5 or later, as the README says and Apple's compiler needs (it opened on 13.3 and failed at the build)
- Android build: `build-android-apk.sh` takes SDL from a local checkout when CMake was given one, as the licence step already did; `tools/fsr3_sdk.py` downloads DXC again when its extraction was cut short instead of using it broken; `difftest.py` shows qilin's own error when the lift fails
- CI: the Android workflow's token is read-only except in the release job, a release tag must match CMakeLists.txt's version, and the Gradle cache follows the Gradle version; ctest runs of one named test fail when no test matches; new tests parse every shell script with sh and bash, and run the game's own `qilin_run` option checks
- Route checks (`tools/regression/roadrage-menu-routes.json`): Mission Mode's first mission run out, retried and reloaded; a race paused, quit and a second race loaded in the same process; the options pages
- Docs: how `qilin identify` picks the release (by the SHA-256 of default.xbe, not its timestamp) and what the launcher's disc images get; four test programs, the x87 one among them; `qilin --help` lists the exit codes
- The launcher's Fullscreen choice for each game is written as `on`/`off`, as the game writes it, so after the game saves its settings the launcher still shows which is chosen
- Setting a key in the menu: a key kept for the menu (F1, F3, F9, F11, Esc) or one with no name says so instead of the press doing nothing; a key on two controls from a hand edit is named on the Controls page
- A controller only Windows' XInput sees (SDL lists none) now opens the settings menu with Back and Start, moves about it, comes back from looking at the picture, can have its buttons set on the Controls page, and is listed there instead of "None connected"
- `Analyse game.bat` also finds Visual Studio 2026 and passes over one without the C++ tools, needs Git only with `-Pull`, and opens its file picker on top of the console
- `Play Road Rage.bat`, `Update Road Rage.bat` and `Analyse game.bat` work when the project folder is on a network share (`\\server\...`), where `cd` can't go and the script wasn't found
- The build script finds Visual Studio 2026 and uses its generator (an older CMake on the PATH that doesn't know it is passed over for Visual Studio's own), and passes over a Visual Studio without the C++ tools, saying what to add
- The disc folder (and Analyse game's game path) remembered with an accented letter in its name is read back correctly in Windows PowerShell
- Starting the game while it's already running says so instead of starting a second copy; a rebuild while it runs stops with "close it" instead of a link error
- `Update Road Rage.bat` says why it can't update (a downloaded .zip, a branch that follows nothing), runs the updated build script after pulling, and needs Git only when updating
- Choosing a disc image instead of the extracted folder says to extract it; the folder picker opens on top of the console window
- Kernel: events, mutants and semaphores the game creates are freed when their last handle closes (only timers were, so each one leaked); creating one makes its handle under the same lock, so a close on another thread can't free it first; alertable waits look only at the wait-mode byte, so queued completions are delivered whatever the caller left above it
- Kernel: `NtQueryFullAttributesFile` answers a missing folder on the way as "path not found" (a file on the way: "not a directory"), as opening the file does; file reads, writes and directory queries refuse an Event handle that isn't an event instead of signalling a semaphore or timer
- A save-history copy left half-published by a run that was stopped is recovered on the next save; a hard-disk folder that can't be made is named once in the log with the reason
- qilin_run names an unusable data folder at the start (a file in the way, no permission; `--data-dir` stops with exit 2), and warns when the disc folder has no default.xbe at its top
- Crash reports name divide-by-zero, illegal-instruction and page-read errors (Windows) and SIGSEGV/SIGBUS/SIGILL/SIGFPE (Linux, macOS); a stop in the game names the guest thread that was running; a failed guest-memory mapping on Windows names its address in hex
- D3D: CopyRects with more rectangles than guest memory holds, and vertex counts past guest memory, stop with the call named instead of running out of memory
- A rumble the game sets once no longer stops after SDL's 65-second limit; the game's rumble resumes when the window gets the focus back, after the settings menu and after the app returns from the background (it stayed off until the game set it again)
- The press that closes the settings menu (Start, A on Close, Enter) no longer also reaches the game, which could pause it again or choose in its menus
- roadrage.ini saved as UTF-16 (Notepad's "Unicode") or with old Mac CR line ends is read instead of every setting falling back to its default; whole-line `;` comments are skipped; warnings say what the setting takes ("0-100 expected"), a name not in that section, or a section the file doesn't have
- Settings this version doesn't know (a newer version's, or your own sections) are kept and written back when the menu saves, instead of dropped
- A settings file that exists but can't be read (a cloud copy not downloaded, no permission) is no longer overwritten with the defaults when the menu closes or F3/F11 are pressed; a roadrage.ini that is a link (to a synced copy) is saved through the link
- A keyboard key bound to several controls by hand is named in the log once; the `[controls]` comments sit above their own lines
- The log says "no key is called" and "a fifth controller isn't used" once, not on every settings change or reconnection
- qilin_menu_preview applies the controller layout, rumble strength and stick dead zone as the game does, and saves the menu's changes when its window is closed with the menu open
- DirectSound: a stream paused to start in step with others keeps its envelope's delay and attack instead of starting at full level
- The window's swapchain is no longer rebuilt (with a wait for the GPU) every frame when the system gives it a size other than the window's own (a compositor's clamp, a HiDPI display); screenshots and read-backs of a window in RGBA order no longer swap red and blue, and a 10-bit or HDR window format is read back as 8-bit instead of past the buffer
- A texture pack's picture larger than the GPU's largest image (8192 on many phones) is drawn shrunk to fit instead of ending the run; read-backs larger than the GPU allows are refused instead of failing
- PNG files (screenshots, texture dumps) are written to a `.part` file and renamed, so a full disk leaves no cut-short picture and keeps the one there before
- Texture-pack load errors say what's wrong with the file (too short, not a PNG, its size, can't be decoded)
- F9 capture archives carry the time they were made, not 1 January 1970, once extracted
- `qilin`: JSON output (`info`, `cfg --json`, `identify`, read by the launcher) stays valid when a name isn't UTF-8 (a debug path, a section's name, a Linux file name); `info`'s `title_id_str` no longer prints a NUL for a title ID whose top bytes aren't letters
- `qilin`: a command with no game, an unknown command, an option before the game, `lift --out` naming a file and `identify --build` without a title each say what's wrong; `lift --only` at an address where no function starts fails (exit 3) instead of lifting nothing; `--json`, `image` and `insns -o` refuse to write over the game's own file; a closed output pipe or full disk is reported instead of an internal error; `qilin help` prints the usage
- `qilin`: a folder holding several disc images names the right one (then another release, then any readable one) whichever is listed first, and several extracted discs one folder down are all named; a disc image whose `default.xbe` is damaged is said to need a new copy, not re-extracting; a folder holding only a disc image names it and says to extract it; a missing path says it doesn't exist
- `qilin extract --only /default.xbe` (with the leading slash `qilin disc` lists) matches
- `qilin cfg`: implicit register writes (cbw, cwd, xlat, rdtsc, cmpxchg, leave, push/pop) end the value ranges used for switch bounds, and the coverage summary no longer counts 0x90/0xCC bytes inside instructions as padding (it could read over 100%)
- Developer tools: the shader generators (`tools/gen/*_spirv.sh`) no longer empty the committed `.inc` and hide glslangValidator's error when a shader fails, and run from any folder; `kernel_exports.py` and `xdk_ret_bytes.py` write LF line ends on Windows (they rewrote every line of the committed file) and `kernel_exports.py -h` no longer regenerates; `verify_decoder.py` picks the newest LLVM by number (llvm-9 beat llvm-18 as text); the x87 checks remove their temporary driver folders and the transcendental check fails if the driver answers fewer cases
- Packaging scripts print their usage on missing arguments instead of failing on an unset variable; `android-selftest.sh` says when no `.device` package was installed; `package-android.py` names a wrong NDK or several host toolchains instead of a traceback
## [0.7.0] - 2026-12-17

- `qilin identify` names the release with `build.hpp`'s `select_build` (Road Rage's; the other games are still known by their SHA-256 alone): the USA build by its `default.xbe`'s SHA-256 (it went by the title ID and timestamp, leaving a changed `default.xbe` to `qilin_run`); a PAL disc as an unchecked release, with its SHA-256, timestamp, title ID and regions, and that it can't be built yet (exit 3); the USA certificate on another SHA-256 as changed or damaged. Its JSON adds `"build"` and `"checked"`. `qilin_run` runs the `default.xbe` the game was lifted from (the lift records its SHA-256 in `gen/build.cpp`, `kBuildSha256`), not only the USA one.
- Licences: XbSymbolDatabase is compiled into the download's `qilin` now. Its library is MIT, but its signature database files are marked ODbL-1.0, whose text upstream doesn't ship: `third_party/xbsymboldatabase/ODbL-1.0.txt` is added, and every download carries `LICENSES/XbSymbolDatabase` with `LICENSE.txt`, `ODbL-1.0.txt` and a README saying what is included (it said "None of its code is included"). The Windows, Linux and macOS checks and the Android packager look for them.
- README, "Your disc": the releases (USA supported, PAL unchecked), what identify says about each, what to report, and the shared save folder (same title ID; whether another release takes USA saves depends on its signature key).
- Groundwork for the PAL release: `build.hpp` describes Road Rage's releases (the USA build pinned by its SHA-256, PAL unchecked, known by its certificate), picked by hash, then title ID, region and timestamp. `qilin lift` runs XbSymbolDatabase's scan itself (now vendored in `third_party/xbsymboldatabase`) instead of reading the committed `xdk_symbols.inc`, finds every code address `game.hpp` records by its XDK symbol or a byte pattern (`recomp/src/anchors.inc`, made by the new `qilin anchors`), derives `.text`'s regions and the libraries' ranges from them, and writes what it found into `gen/build.cpp`, from which the runtime takes its XDK symbols, D3D's device pointer and state tables, and the addresses it hooks. On the USA build every finding is checked against the recorded value (the lift output is byte-identical); an unchecked build stops with what wasn't found and what the runtime still knows only by the USA addresses. `qilin xdk-symbols <game>` prints the scan. The other games' lifts write their own scan into `gen/build.cpp` too.
- Tests no longer fail only because other builds are loading the computer: qilin_gfx_tests_threaded waits up to 30 s for the render thread's visibility result instead of 100,000 yields.
- The intro movies keep their own 4:3 shape on a wide window, with bars at the sides, instead of being stretched across it; races and menus are still widened as before.
- The window opens at three quarters of the screen's usable area each way (it opened at 90%: about 2985x1289 on a 3440x1440 screen, nearly all of it).
- `qilin identify` names what a wrong choice is: a disc image chosen where the folder is asked for (Road Rage on Linux and macOS), or lying in the folder chosen, is read for its default.xbe (another game or release named, the right one told to be extracted), and another game's message says whether it is an extracted disc or an image, with its version; another release's gives its ID. The README's new "Your disc" section lists the supported discs, what to choose and what the check says
- Read roadrage.ini's section names, setting names and words in any case (`[Display]`, `Scaling = Fit`), as hand edits may write them
- Stop Alt+Enter from also pressing Start (Enter) in the game when it switches full screen
- Keep saves and settings in the folder `QILIN_SAVE_DIR` names, instead of one beside it named roadrage
- Stop with a message when the game's window can't be opened, instead of running unseen with sound and no way to close it
- Save the settings menu's changes when the window is closed while the menu is open
- Stop a one-off `--fullscreen` start from being saved as the full-screen setting
- "Back to the defaults" cancels a key or button binding still waiting for a press, and binding a key moves it from other controls whatever its case in roadrage.ini
- Say when qilin_run is given two game paths (usually a path with spaces, unquoted), and list every option in its usage
- Open the disc's root correctly when the disc folder or `--data-dir` is given as a relative path
- Log a missing sound device once, not every second while it is retried
- Stop the game's ordinary streaming reads from filling the error log as slow reads; only reads slower than the disk's usual speed are listed
- From the source on Windows, check the disc folder with `qilin identify` before building (another game or release, or a copy missing its art, movies or sound folders, is named straight away instead of after the build), and ask for the folder again when the remembered one has moved; a relative `-Disc` folder or a drive's root now reaches the game whole
- List the controller-button rebinding, rumble strength, stick dead zone and sound device in the Windows download's README, and say in README.md that the Windows launcher takes a disc image (.iso, .xiso) as well as an extracted folder
- With FSR 3 upscaling (Quality, Balanced, Performance), decals and projected shadows sit on their surfaces as at native resolution: their depth offset no longer grows by the upscale factor
- Keep the game's texture LOD bias within what the graphics device supports
- The log lists every Vulkan device (its number for `--gpu`, kind and Vulkan version) and which one draws; a wrong `--gpu` number lists the ones there are, and a driver older than Vulkan 1.3 is named with a hint to update it
- When the game asks for a disc file the folder lacks, the log says to extract the whole disc again (every file and folder, not only default.xbe)
- Say in a sentence when default.xbe is another release than the supported one, and refuse a `--game-dir` that isn't a folder at once instead of showing the game's disc error
- On wide screens, the pause menu's Sound Settings keep the volume bar's right arrow on the board beside the bar instead of out at the screen's right
- On wide screens, the GAME OVER bar's red light stays on its stand instead of being drawn off to one side
- A second copy of the game started on the same data folder (a second double-click, a shortcut while the launcher's copy runs) says the game is already running and stops, instead of running alongside and writing over the first one's saves and settings
- Stop the launcher losing a step's result when a build it queued fails at once (its notice, such as "Looking for discs...", stayed on screen)
- Linux and macOS launcher: stop reporting a dropped download as GitHub limiting requests because "403" or "429" appeared somewhere in the error text
- macOS launcher: stop the Xcode, App Store and help buttons leaving a stopped process behind for each click
- The launcher: a build that fails because the drive filled up says so, naming the drive and its free space (it said only "failed (exit code 1)", with "No space left on device" in build.log), and its text wraps only between words (a file type such as `.wbfs` was split as "(." and "wbfs").
- Windows: the data folder's `.lock` file is no longer left behind after the game closes. It is deleted when it is let go, by the game or by Windows however the game ends, as in Billy Hatcher; a player took the one left there for a sign the game hadn't closed properly.
- Android: every release now has an APK (`-android.apk`) that builds the game on the phone from your own disc, with no PC needed. It's signed with the same key every release, so updates install over it; the earlier preview APK must be uninstalled first. The game is now linked without OpenGL ES (it draws with Vulkan), which the phone's build was missing and couldn't finish without. CI builds the APK and runs its on-device toolchain (the recompiler, zig's compiler and the link with the runtime) in an Android emulator before each release.

## [0.6.6] - 2026-12-16

- Rebind each control's controller button, stick direction or trigger on the settings menu's Controls page, next to its keys (saved as `pad_` lines in roadrage.ini)
- The build's version and platform are now the first line of every log and crash report
- Take controller and keyboard input in the settings menu every time it is opened, not only the first time
- Stop F3 from being bound to a game control, since it always toggles the frame-time overlay
- Keep controller rumble running for as long as the game asks, instead of stopping after 250 ms
- Find a disc or project folder whose name contains [ or ]; on Linux and macOS, keep a disc path with spaces in one piece, show the exact reason a disc is not accepted, reject mistyped build options, name a missing cmake, and fall back to the bundled SDL when the system's SDL3 is older than 3.4
- Name fatal graphics errors and say what the player can do, instead of showing a bare number
- Accept on/off values in roadrage.ini in any case (True, OFF, Yes)
- Start Play sooner: the launcher remembers fingerprints of the game's files instead of reading them all again on every start
- Keep Windows builds going when an antivirus or the search indexer briefly holds a file, and start correctly from frontends that pass `\\?\` paths or extra arguments of their own
- Clear away folders left by an interrupted update at the next start, and replace the unpacked copy of a changed disc image instead of keeping both

## [0.6.5] - 2026-12-15

- Include the runtime and player-kit fixes integrated on main since the last release candidate.

## [0.6.3] - 2026-12-14

- Fix Windows launchers reporting a complete player kit as incomplete
- Handle long Windows launcher input and tool paths
- Fix Windows launcher reopening player kit files
- Keep the active Android game intact until its replacement is ready
- Recover Android on-device builds and serialize game imports
- Keep settings navigation in focus and consume picture preview presses
- Route Escape to active settings widgets and reset menu state between visits
- Track settings shortcuts in event order and honor binding deadlines
- Keep settings menus usable after resizing, reopening and controller changes
- Allocate enough sampled-image descriptors for the Vulkan settings menu
- Cancel queued texture dumps when their destination changes
- Preserve PNGs through failed replacement and report blocked texture dumps
- Bound texture dump memory while PNG writes are pending
- Keep texture-pack workers running after load or mip allocation failures
- Avoid a duplicate surface when loading RGBA textures
- Protect existing texture dumps and validate replacement PNGs
- Read saved disc paths consistently across launcher modes
- Validate RecompLauncher options and route disc inputs
- Preserve current launcher files during legacy cleanup
- Verify object cache files and compiler inputs
- Validate and preserve shared disc extraction caches
- Validate installed games against the actual input bytes
- Preserve installed games when launcher publication fails
- Handle long save names, invalid paths and temporary Windows locks
- Harden controller input and reduce frame timing overhead

## [0.6.2] - 2026-12-14

### Fixed

- Fixed Windows launchers reporting a complete player kit as incomplete when opening the icon object or another file with an extended-length path. [Issue #4](https://github.com/Qilin1066/SimsponsRoadRage--QilinRecomp/issues/4)

## [0.6.1] - 2026-12-13

### Added

- **AMD FSR 3** (FidelityFX Super Resolution 3.1.6, from AMD's FidelityFX SDK v2.4.0, MIT): temporal anti-aliasing and upscaling of the 3D scene, the HUD drawn whole after it (`antialiasing = fsr3`, `fsr3_mode = native | quality | balanced | performance`, and the settings menu's Anti-aliasing list; off by default), and frame generation (`fsr3_frame_generation = on`, in a window: a frame made between each two). The scene is drawn with AMD's sub-pixel jitter, and smaller in the upscaling modes (1.5, 1.7 or 2 times). Motion vectors come from Direct3D's own transforms: the depth buffer is reprojected by the fixed-function pipeline's view and projection (which also give the lens), and each 3D draw whose position constants (its world × view × projection) differ from last frame's at the same draw is drawn again into the motion image with both frames' (`host/scene_motion.hpp`, `nv2a::motion_vertex_program`, `gfx/fsr3/`). The shaders are AMD's HLSL compiled once with DXC by `tools/fsr3_sdk.py` (pinned files and SHA-256s; the `.inc` files are committed). See `docs/graphics.md`, "FSR 3".
- Crash reports, from ApbArcade--QilinRecomp (Toy Commander's and Metropolis Street Racer's) and Ridge Racer 7: a crash in native code (not a fault in guest memory, which already stops the run naming the guest address) leaves a line on stderr, the launcher's `run.log`, before the system ends the program as it would have. On Windows it gives the exception's code, the module and the offset in it (`qilin_run.exe+0x…`, which the build's PDB turns into a function), the address an access violation read or wrote, and the thread; elsewhere the signal and the address. An exception nobody caught prints its message (a `std::terminate` handler). Every guest thread keeps 64 KB of its stack for that line, so a stack overflow is reported too: before, it ended the program with nothing said (`recomp/runtime/host/crash.cpp`).
- `QILIN_DRAW_STATS=1` also prints the game thread's CPU time per frame (its work, not its waits) every 300 frames, as GBTGhoulies has it.

### Changed

- A draw's state is translated again only when something it is made from has changed, as GBTGhoulies' cbac697 has it: the vertex program chosen, the fixed-function program, the register combiners and their uniforms, blending, depth, stencil, culling and the scissor are the draw before's when the render states, the texture-stage table, the device's shader, viewport and flags words, which stages have a texture, the lights, the program, the primitive and the vertex inputs are all as they were, and the textures sampled have the same dimensions (`translate_state`, `StateInputs` in `recomp/runtime/host/d3d.cpp`). Unlike Ghoulies' a texture's format isn't compared, only what the translation takes from it: the race's draws change between textures of different formats with all else the same, and with formats compared 16.8% of draws were kept, without 42.7%. On the race script under `--virtual-time` (6,000 frames, three runs each, interleaved) the translation's time fell from 0.77 to 0.60 ms a frame in the race (892 draws a frame), and the game thread's work from 4.11 to 3.88 ms a frame; the frames and the sound are the same, byte for byte. `QILIN_CHECK_STATE_CACHE=1` translates every such draw afresh too and reports any difference: none in 1.2 million. `QILIN_DRAW_STATS=1` prints the share.

### Fixed

- A run in a window that ends itself (`--frames`, a test run's `quit`) is ended on the host's first thread, which owns the window: torn down from the game's thread, destroying the swapchain and the window waited on that thread, parked for the guest's processor, and the run could hang there, not responding (`d3d.cpp`, `stop_run`).
- A lost Vulkan device ends the run at once with its message, rather than hanging in exit's destructors (which wait on the render thread and the GPU).

## [0.6.0] - 2026-12-10

### Added

- Sound and controls options, as BillyHatcher--QilinRecomp has them: mute while another window has the focus (`mute_unfocused` in `[sound]`; the Game page), the rumble's strength (0–100%, `rumble_strength`) and a round dead zone for the sticks (0–50%, `stick_deadzone`; the rest of the travel stretched to the full range, 0 the default: the game's own only) on the Controls page. `qilin_platform_tests` checks the dead zone and the strength on a virtual pad, the settings tests the file.
- Road Rage: F1 → Display → HUD placement (Original or Custom, with horizontal and vertical insets of 0–25%), as Hit & Run has it. Custom moves the race HUD's corners, each corner's pieces and the map together, to the insets asked for from the screen's edges (0: against them), at their own shape; messages in the middle third stay where the game puts them, and the front end keeps its composition. It works at every aspect ratio and with the HUD at the edges, in the middle 4:3 or stretched (`hud::corner_placement`). Checked headless at 64:27 with 10% insets: the timer, the score under it and the map move in at their size, the front end's frames are unchanged.

- F9 captures also hold the program's output so far (the files stdout and stderr go to, the last 16 MB of each) and `roadrage.ini` as it was (from BarbieWildHorseRescue); F9 is a reserved key (the settings file and the menu can't bind it).
- `QILIN_GPU_STATS=1` also gives the GPU's own time a frame, and the present pass's within it, by timestamps (from GBTGhoulies).
- `QILIN_PROFILE=1` (Windows): a sampling profiler of the game thread (or the render thread), whose report at exit says where the slowest 1% of frames spent their time against the rest (from GBTGhoulies; `docs/runtime.md`).
- `tools/check/check_xbe.sh`: the whole local check (tests, CFG, decoder cross-check, difftest), from GBTGhoulies. `difftest.py --cxx` takes a command with arguments (`"zig c++"`), and its work folder defaults to the system's temporary one.
- The player kits' READMEs say how to restore a save from the save history.

### Changed

- From GBTGhoulies and BarbieWildHorseRescue (the sister projects' general improvements, adapted to this runtime; the race script's 14 dumped frames and its sound under `--virtual-time` are byte-identical before and after):
  - The lifter keeps MMX registers in locals across a function (as it does the XMM ones; Bink's decoder), and forward `repne scasb` and `repe cmpsb` run natively (`rt::rep_scan8`, `rt::rep_compare8`: 16 bytes at a time; about 175 sites). A lift is needed to take them up. difftest over the 68 changed functions: no mismatch.
  - Swizzled texture decoding by tables, ARGB channel swaps in pairs and palettes expanded once (BarbieWildHorseRescue's), with its tests.
  - Even frame pacing (GBTGhoulies'): the game's thread waits for a frame's start in the scheduler (`pace_until`, `yield_until`, giving the processor to any guest thread that's ready) and the last 2.5 ms by a precise wait (`host/precise_wait.cpp`). Under `--virtual-time` all of it is the plain wait it was.
  - The files the game wrote are closed on a thread of their own, their bytes flushed first (on Windows a close waits for the antivirus); the save history reads the save at once, renames the older copies down and writes `1.bin` there too. Partition folders are made once a run, a missing file on Windows isn't looked for by scanning its folder, and an open file's size is asked through its handle.
  - The vertex arena is sized by a discrete GPU's memory (1,048,576 vertices from 4 GB, 2,097,152 from 8 GB; 524,288 otherwise), each submission slot has 262,144 vertices for draws' own, and a run is let into the arena only when it's drawn in a second frame (`run_candidates`; QILIN_DRAW_STATS counts them).
  - Render and depth targets given back are kept for the next of their shape (the last eight), and a CPU write to an enlarged target or frame buffer goes up at the game's size and is enlarged by a nearest blit on the GPU (the row-by-row CPU path where blits aren't supported).
  - Render-target textures are compared with guest memory only after a write event over them, as other textures are; the kernel's RAM windows are tracked as RAM, and a CPU frame handed back to guest memory is a write event. Colour bytes become floats by a table.
- From GBTGhoulies 0.51.0 and its unreleased draw-path work, adapted to this renderer:
  - **A render thread** (Windows and Linux; `QILIN_RENDER_THREAD=0` turns it off): the renderer's Vulkan work (recording, submitting, waiting for the GPU, presenting) runs on a thread of its own, the game's thread translating its Direct3D calls and going on with the next frame, at most one ahead (`gfx::make_threaded`, `docs/graphics.md`, "The render thread"). This renderer's own calls are queued too (the packed back buffer's resolve and rotation, copies to the front buffer, flushes, the visibility tests' Begin and End, whose results the render thread posts when done); reads, `finish`, frame-buffer copies and reconfiguration wait for it. The game's `BlockUntilIdle` after every Swap no longer holds up the game's thread through it (`Renderer::block_until_idle`: what's recorded is handed on; anything that reads the renderer's results waits for the render thread itself): with the wait the game's thread waited for the render thread at 4,199 of 4,200 frames of the race script, without it only for the frame dumps. The render thread itself then waits for the GPU to finish all but the newest submission (`flush_one_behind`), so a GPU-bound frame is one frame behind the render thread, not the three its submission slots allow. The race script's dumped frames (`--virtual-time`, every 300th to 4200) are byte-identical with and without the render thread. The menu's overlay draws a copy of each frame's ImGui draw lists. The renderer tests run again through it (`qilin_gfx_tests_threaded`).
  - Three submissions in flight to the GPU by default, not two (`QILIN_GPU_SLOTS=2` for two): with two the GPU idled between submits (Ghoulies: uncapped frame times swung, 597 against 645 fps).
  - The process runs at above-normal priority on Windows (`QILIN_PRIORITY=normal` keeps it normal), the render thread above that, so a busy machine's other programs don't hold up the game's threads.
  - Calls into the runtime's replacements find theirs through a small direct-mapped cache before the hash map (`call_unlifted`).
  - Packed SSE arithmetic (`addps`, `subps`, `mulps`, `divps`, `minps`, `maxps`) is lifted to one host vector instruction on x86-64, where it was four scalar operations each tested for a NaN; a NaN lane still takes the scalar path, so every result's bits are as before (`qilin_tests` checks the two against each other over 200,000 operand sets with NaNs, infinities and denormals). A lift is needed to take it up.
  - Colours become floats by a table (the same values); an indexed draw's lowest and highest index are found eight at a time (SSE2, NEON); the render thread's batch takes a draw's combiner uniforms once for a run of draws with the same, and copies only the vertex constants the draw's program reads.
- Launcher 16 (`tools/player-kit/launcher/`): the shared launcher of every sister project replaces Road Rage's own copy. Its title profiles are now "several games in one download" (`games` in game.txt, `kit/games/roadrage.txt` beside the other four), so the window lists the five games, each with its own disc, build, shortcut and Remove; each game's data folder is its own `qilin/<game>`, and Road Rage's build moves to `work/roadrage` (built again once). Xbox image extraction, shader preparation, the disc library scan and "Save crash report" are the launcher's `extract_disc_images`, `prepare_shaders`, `library_scan` and `crash_report`/`crash_captures` keys, written by `games.sh`; "Play on iPad" stays Road Rage's alone (`ios = 0` on the others).

### Fixed

- From GBTGhoulies: `MmFreeContiguousMemory` of an address that isn't an allocation's base is said once and left alone (a checked build, `QILIN_CHECKED_MEMORY`, still stops); a write to the XBE's read-only data stops naming it as such; `RtlNtStatusToDosError` knows STATUS_ACCESS_VIOLATION (998) and STATUS_SEMAPHORE_LIMIT_EXCEEDED (298); a delete-on-close open or a delete disposition needs DELETE access, as on the console; a raw transfer past what the host's streams can seek to is refused. BUMPENVMAT's states are read in the XDK's order (00, 01, 11, 10); unmodelled fill modes, logic ops, colour keys and signed channels are said once.
- Vertex-arena sweeps under allocation pressure are bounded to one a frame (from GBTGhoulies 0.50.2): with the arena full, every draw that needed space scanned the whole cache, so a frame cost grew with the square of its draws. Freed space still waits for the GPU before reuse; draws without room use their normal fallback. `qilin_d3d_vertex_cache_tests` drives the real cache.

## [0.5.2] - 2026-12-08

### Fixed

- Add Hit & Run F1 → Display → HUD placement: Original or Custom horizontal/vertical insets (0–25%), with saved settings and Reset to original.
- Apply Hit & Run's saved controls, audio and display settings, and handle F1/Esc and F3 through the settings menu. Use the selected game's name in the menu.
- Add Hit & Run uncapped presentation and Hor+ ultrawide camera/culling support. Preserve HUD and minimap proportions. Aspect changes apply on restart.

- Harden XBE section/header/certificate validation and bound executable reads across identification, loading and disc images. Reject overlapping XISO records, duplicate/control-character names and directory cycles; bound expanded directory entries and validate public read/copy ranges. Empty-directory extraction succeeds.
- Validate tool options before reading game data; fix image-output option ordering and reject ambiguous lift selections. Validate runtime numeric arguments, missing values and unknown switches; support `--` before game paths and create frame capture directories before startup.
- Launcher 9 rejects malformed UTF-8, duplicate JSON keys, out-of-range numbers, malformed versions and invalid release assets. JSON decimal parsing is locale-independent, command templates reject embedded NULs and accept multiline whitespace, and extension lists handle duplicates and CRLF.

- Identifying a bare relative `default.xbe` now checks sibling disc folders in the current directory.
- Reject XBE header and section ranges whose exclusive end wraps at 4 GiB, before allocating or copying the guest image.

- Accept the clean PAL Hit & Run executable in the launcher, disc library, recompiler and runner, and bind its physical-DVD verification to the host-mounted disc after executable validation. The original profile accidentally recorded a one-byte media-patched copy; that exact copy remains accepted for existing installs. USA/Japan shares the title ID but remains unsupported.

- Keep compiler cache entries separate when source paths, compiler arguments, or environment overrides differ.
- Preserve complete launcher records during concurrent writes. Keep both streams when child output and errors share a log.
- Validate update names and sizes, honor cancellation before unpacking, and preserve files when a new launcher name is already in use.

## [0.5.1] - 2026-12-07

### Added

- Four more isolated Road Rage map routes for Springfield Dam, Nuclear Power Plant, Downtown, and Springfield Mountains. Each reaches frame 4,200 with Bart and zero clock warnings using the documented guest-RAM unlock fixture.
- Two-process route support verifies named save files and independently records reload frames and audio with guest-RAM pokes cleared. The Road Rage fixture saves through the stock menus, reloads `A.SAV`, and drives in the restored Entertainment District.
- A fresh-disk two-controller Head to Head route with Homer and Marge driving separate paths in Evergreen Terrace through frame 4,950, with zero clock warnings.
- A Dark Summit First Cut route through frame 6,400 with matching final images and complete stereo audio dumps across fresh-disk replays.

### Fixed

- Guest thread exit abandons its owned mutexes, including recursive ownership, so waiters can acquire them with the existing abandoned-wait status instead of blocking indefinitely.
- Read-only disc `FILE_OPEN_IF` requests can open existing files, directories, and device objects while creation, overwrite, and data-write requests remain refused.
- Alternate texture headers preserve GPU-written color surfaces and the active draw attachment. Rebinding a target with a new format, size, or pitch starts from the latest pixels unless the guest has overwritten them.
- Translated shader-cache saves clear their dirty state only after successful persistence, preserve new entries during a save, and serialize replacements. Unchanged caches avoid redundant writes, and loading another path drops the previous in-memory cache.
- Read-only file opens on writable Xbox drives no longer require host write access. Delete-only handles cannot write file data, append-only handles preserve existing bytes regardless of the supplied offset, and file resizing requires positional write permission.
- Dispatcher event and mutant calls reject wrong-type handles before modifying guest objects. Failed event or mutant allocation preserves the caller's output and leaves no stale named object.
- Render-target readback marks its guest pages changed, preventing stale sampled texture views under both exact and fallback tracking.
- Audio voices reuse unchanged filter-frequency conversions across mix blocks while applying changed frequencies, gain, and Q immediately.
- Route regression failures name the differing baseline fields and save their actual hash manifest beside the run logs, avoiding another replay just to identify a mismatch.
- Exited guest threads release their stack and TLS memory after the guest routine returns or unwinds, while their thread handles remain waitable.
- Long audio catch-ups discard stale speaker output and play the newest 60 ms instead of filling the queue with obsolete samples. WAV captures retain every mixed frame.
- Fallback texture tracking notices known writes within the same frame, preventing stale pixels after locks and copies when exact resource tracking is unavailable.
- Overlapping frame-to-texture copy rectangles have explicit GPU write ordering in both direct-copy and expanded-blit paths.
- Interleaved RCF payloads can reuse both adjacent or overlapping read-ahead windows before returning to disk.
- Crash lifts the retail `XNetGetTitleXnAddr` entry and both local query paths, removing its unresolved query stub while preserving the library's address and status behavior.
- Sound buffers retain their parent device across public interface releases in all five profiles. Final teardown reclaims guest object, listener, 3D, and spare sample memory; recreation wakes the existing mixer and preserves an ongoing audio capture. Failed buffer construction rolls back its allocations.
- Dark Summit's later First Cut draws can enable two-sided lighting without writing back-face colors; the renderer uses its existing vertex-result defaults instead of stopping. The extended descent now completes 12,000 frames with zero clock warnings.
- Pitched offscreen color and depth surfaces track all pixel rows without hashing padding, validate their complete address span, and invalidate cached views when the pitch changes.
- `DrawVerticesUP` uses the caller's buffer and stride for every declared attribute, independently of buffered-stream indices and override state.
- Fixed-function draws support untransformed one-component texture coordinates, full-matrix `COUNT4` on three- or four-component input, and plain UV-set remapping between texture stages. Identity routing keeps its existing shader key.
- Crash and Scarface resource-destruction events use their verified retail call sites so freed buffers receive the appropriate cache-tracking state.
- Release uploads use the workflow's scoped token with `contents: write`, avoiding an optional restricted personal token that rejected the 0.5.0 package uploads.
- Gain ramps continue across short mix blocks and retarget from their current level instead of dropping the rest of the fade.
- Rewritten ADPCM buffers invalidate stale decoded samples without discarding unchanged cached blocks. Stream flushes and restarts clear stale interpolation and decode history.
- Native-rate audio reads the current source frame directly, avoiding unused interpolation-window staging and lookahead decoding. Buffer and stream voices cache their quantized step until the effective pitch changes.
- Virtual-time GPU busy and visibility-result polling wait for completion without charging guest time. Dark Summit's GPU polling loop can no longer vary its sound updates and thread yields with host GPU load; its First Cut route now matches all 5,402,932 stereo audio frames across runs.
- Scarface lifts three additional retail script callbacks for data-field updates, aiming, and dance-volume entry. All 830 audited script and wrapper registrations resolve in the generated dispatch table.
- `SetBufferData` supports library-owned sample-memory allocation and replacement, including SDK-specific clearing and retail out-of-memory state. The shared sound-buffer allocator reuses sufficient cached capacity and releases unused allocations under pressure before reporting failure.
- Hit & Run and Crash accept the retail XDK's synchronized playback flag with the existing 29-slot queue limit and paused status. Spare sample-buffer reuse stays within the requested page footprint.

### Changed

- Updated the project code and documentation notices to all rights reserved.

## [0.5.0] - 2026-12-06

### Added

- Multi-game Xbox profiles and runners for Crash Tag Team Racing, Dark Summit, The Simpsons: Hit & Run, and Scarface, introduced in `049b4f5`.
- Local startup shader preparation, embedded shared renderer shaders, and a persistent translated SPIR-V cache, included with the multi-game runtime updates in `1027f6c`.
- Portable guest fiber implementations for Linux glibc and macOS, plus desktop packaging and link checks for the four additional runners. Native execution verification on Linux and macOS remains pending.
- A local route regression tool that checks successful completion, clock warnings, final-frame hashes, and audio hashes. Verified routes cover Homer's Evergreen Terrace race, Bart's Sunday Drive, the PAL Hit & Run title screen, and a separate debug fixture for Bart in Entertainment District.
- A CI check that recompiles and runs the synthetic file-I/O program with checked guest memory accesses.
- A local crash-report action in the launcher that archives recent logs, the runner fingerprint, and the latest available F9 capture.

### Fixed

- Directory, disk-control, and volume-dismount operations complete optional events and queue user APC callbacks for the next alertable wait.
- The differential-test driver supplies matching incoming arithmetic flags to Road Rage's Bink MMX probe without masking output bytes. A fresh current-library float-heavy sweep completed 196,931 trials over 12,322 selected functions with zero mismatches. Of those functions, 8,642 had at least one ordinary completed match and 3,680 had none in this run.
- Stale Road Rage lift counts and graphics support claims in the README and technical documentation.
- PAL Hit & Run push-buffer recording reservations preserve the guest cursor and segment byte count.
- File metadata queries report access masks, mode, alignment, and empty extended attributes. Raw-device I/O supports completion APCs.
- Linear RGB565 movie transfers use specialized row conversion, and ordinary framebuffer uploads convert directly into the renderer's mapped submission buffer.
- Shared runner initialization selects the verified build and its runtime bindings from profile tables.
- Dark Summit delivers swap and vertical-blank callback payloads using the emulated refresh clock.
- Back-buffer textures used by disjoint offscreen passes can sample the existing GPU image directly, retaining snapshots for feedback draws.

## [0.4.0] - 2026-12-05

### Added
- **The iPad (and iPhone), from a Mac: "Play on iPad" in the macOS download's app**, as Barbie Horse Adventures and GBTGhoulies have it (Toy Commander's). The app now carries an iOS kit (`Contents/Resources/ios-kit`: the runtime built for iPadOS and iOS 16 or later with SDL3 and MoltenVK v1.4.2 linked in statically, the runtime's headers, the flags for the lifted code, and the kit's Xcode project), and with it the launcher offers to build the game for an iPad from the player's disc folder with Apple's Xcode, sign it with their Apple ID, install it and copy the disc folder into the app's Documents. The runtime's iPadOS side is all behind `QILIN_IOS`, the desktops unchanged: SDL's `main` and the game on a 16 MB stack of its own, guest threads on 16 MB stacks; MoltenVK given to volk (compiled with `VOLK_NAMESPACE`: volk and the Vulkan headers at `vulkan-sdk-1.4.363.0` are fetched for this build only) and a surface from SDL's Metal view; guest RAM as one Mach memory entry mapped at each of its views, since an app has no shared memory object to map; the disc folder found in Documents, with a plain message when none or more than one is there; the data folder and the log in `Documents/qilin/roadrage`, which the Files app shows; the game parked in the background (no GPU work is allowed there), its sound paused and the time away taken off its clocks, the drawing thread's pauses there the guest's kind, as under the settings menu; a stop shown in a message, at the next start where it happened on a thread that can't show one; the settings menu inside the safe area, without the full-screen switch. A controller is needed (no touch controls). CI's new `ios-kit` job builds the kit for a device and for the Simulator, builds the app from each with the kit's Xcode project, and runs it in an iPad Simulator in its self test (`QILIN_IOS_SELFTEST`: the no-game-data message, the guest's memory mapped, MoltenVK's device made by the game's renderer, 60 frames presented); `check-macos.sh` checks the kit inside the app. `docs/platforms.md`, "The iPad".

## [0.3.0] - 2026-12-04

Findings of the cross-project audit applied: things the sister projects have that this one's ports skipped.

### Added
- **Texture packs**, as Ridge Racer 7 has them (its `texture_packs.*` class; Billy Hatcher's name hash): PNG files named `<width>x<height>_<hash>.png` in `textures/load` in the data folder (or folders in it) are drawn in their textures' place, at any size, mipmapped where the original is; `dump_textures` saves every texture drawn, so named, to `textures/dump`, once. The hash is of the texels, the texture's Format and Size words and its palette, a file format that stays the same everywhere. PNG files are read and written on a thread of their own, so a frame never waits for them (the original shows until its replacement is ready); Reload in the menu reads the folder again. 2D textures only, not cube, volume or linear ones, nor the game's render targets; a texture that keeps changing (a movie) isn't dumped frame by frame; a bad file is said in the log, never fatal. `roadrage.ini`'s `texture_packs` (on) and `dump_textures` (off), on the menu's Display page (`docs/graphics.md`).
- A scripted test run for a player's computer: a `selftest.txt` in the data folder is played when the game starts (keys held at given times, F9 captures, quit), once (the file is renamed `selftest.ran`), on a hard disk of its own (`selftest-disk`, emptied each time), so a build can be tried on a player's graphics card without a command line and without touching their saves. From GBTGhoulies 0.44.
- Reads of the game's files that take over 3 ms are logged (the first 300), and the long-frame log says how much of a frame went on reading files, what frames usually take, and also reports a frame over 10 ms that took two and a half times the usual (a dropped frame at a high refresh rate). From GBTGhoulies.

### Changed
- **The players' launcher is launcher 6** (copied from Toy Commander's): Play on iPad builds an app that asks for entitlements again without them when a free team can't sign them, and says what that may cost; this project has no iPad build, so nothing changes for it.
- MMX operations (the Bink decoder's) run as the host's vector instructions, SSE2 on x86-64 and NEON on ARM64, one instruction where each was a loop over the lanes; the lane-by-lane versions stay as the definition (and as what any other processor runs), and `qilin_host_tests` checks every vector form against them. From GBTGhoulies 0.43.0, which measured Bink three times as fast with this and MMX registers in locals; the registers are still read from and written to the context here, and the game's code changes when it is next built.
- Virtual-memory pages the game decommits are kept (up to 64 MB, with no access, so a stray read still faults) and given out again when it next commits them, instead of going back to the host and coming back as fresh pages, each a fault and a zeroing in the frame that loads a scene. From GBTGhoulies 0.43.0, which measured 50 ms of that in one frame.
- CI and the download workflows are bounded and don't pile up: every job has a time limit (a hung download or test held a runner for six hours), a newer push to a branch replaces the run under way for it (never on `main` or a release tag, whose runs each have a group of their own, so none waiting is dropped), `ci.yml`'s token is read-only, and the LLVM-MinGW, MoltenVK and licence downloads are tried three times.
- CI fails if a file the repository ignores (game data, lifted code, build output) is tracked (BillyHatcher--QilinRecomp's check). A release tag that disagrees with CMake's version stops the three download workflows (the launcher's updater compares the two; ApbArcade--QilinRecomp's check), and the Windows zip's `game.txt` is checked for the release keys the updater reads (MarioKartDD-QilinRecomp's).
- CMake refuses a 32-bit host with a sentence, and `qilin_powershell_syntax_test` parses `tools/build-roadrage.ps1` and `tools/analyse-game.ps1` wherever PowerShell exists, so a syntax error in a script a player double-clicks is found by CI (MarioKartDD-QilinRecomp's test).
- With a window, the disc's files are read through once in the background as the game starts (standing aside whenever the game itself reads), so the system has them in memory and the game's own reads, made on the thread that draws, don't wait for the disk. From GBTGhoulies 0.43.0, which measured 15 to 22 ms reads on a hard disk gone.

### Fixed
- **The settings menu, once opened, could not be closed, nor the window** (found by reading the code, in Barbie Horse Adventures' iPad port): the window's events are read by the host's first thread, which needs the guest's processor to run, and this game draws from another (the title's main thread), whose loop under the menu waited with host sleeps and so kept the processor, so no key, button or close reached the menu again. Its pauses are now the guest's kind (`guest_pause` in `d3d.cpp`), which hand the processor to the events' thread. The game's other threads run meanwhile, as they do between frames; its clocks are still paused while the menu is open.
- `pmaddwd`'s sum overflowed a signed integer when both products were 0x8000 x 0x8000 (undefined behaviour in C++, though compilers wrapped it): the two products are added unsigned, as the CPU wraps. From GBTGhoulies.
- The differential test's reference follows Intel where Unicorn doesn't for SSE add, subtract, multiply and divide with a NaN in both operands (the first operand's NaN, quietened, as the lifted code returns), and an 80-bit value beyond a double's range reads as an infinity instead of stopping the test with `OverflowError`. From GBTGhoulies.
- The x87 check scripts (`tools/check/x87/rounding.py`, `transcendental.py`) take a compiler command with options ("zig c++") and run on Windows (the driver is an `.exe` there): GBTGhoulies' copies.
- The back buffer is drawn with the depth surface the game set with it: none when it set none, or another surface's. It always got the device's depth buffer before, so a null or replaced depth surface with the back buffer was ignored (the renderer already took one; `apply_target` never passed it). From GBTGhoulies 0.49.0.
- A pixel shader with no final combiner of its own gets the one Direct3D's fog flush sets for it (fog, and the specular colour added with `D3DRS_SPECULARENABLE`), as drawing without a pixel shader already did; such a shader's pixels had neither. Checked in this build's flush (`0x161980`). From GBTGhoulies 0.49.0.
- `D3DVSDT_FLOAT2H` vertex data (three floats read as x, y, 0, w) was read as four floats 28 bytes long. From GBTGhoulies 0.49.0.
- The window survives what the display does to it: a lost surface (the display driver restarting, the window moved to a screen another adapter drives) stopped the game with `VkResult -1000000000`; the surface and its swapchain are now made again from the window, giving up only after five losses in a row. Waiting for a window image is bounded at a quarter of a second (it waited for ever, so a compositor that handed none back hung the game with nothing in the log): the frame goes unshown and the game carries on. A swapchain that stays "suboptimal" is made again three times, then used as it is, where it was made again before every frame, each time waiting for the GPU to idle. The idea and the limits are MarioKartDD-QilinRecomp's (its commit 3825915), as GBTGhoulies re-made them for this renderer.
- Full screen switched with F11 or Alt+Enter is remembered for the next start (it was saved only if the settings menu was closed afterwards). From MarioKartDD-QilinRecomp (47cbaba), as GBTGhoulies took it.
- Controllers are the game's only while its window has the focus: with another window in front the pads read as idle and their motors rest, so a controller used in another program no longer plays (and rumbles) this game too. The keyboard was already so; a run without a window, and scripted presses, are unaffected. As the GameCube, Wii and Dreamcast projects do (PunchOutWii-QilinRecomp's 8103309).

## [0.2.5] - 2026-12-03

Faster everywhere from one build: the lifted code about 7–8% cheaper and a fifth smaller on ARM, cheaper draws and mixing, lighter GPU work (textures packed exactly, a present pass per setting), and the same sound sample for sample on every platform; the race's frames are unchanged.

### Added
- `QILIN_GPU_STATS=1` prints the GPU's work per frame: passes, bytes loaded and stored, why passes end, uploads, packable textures.

### Changed
- Lifted x87 code skips tests on operands proven narrow, converts float memory operands on the host and rounds through a float conversion: about 7–8% fewer game-thread cycles in the race, the lifted code 21% smaller on AArch64 (the largest file compiles in half the time, 659 MB peak), frames identical.
- Memory accesses with a small positive displacement fold it into the address; one that passes 4 GB wraps exactly as on the x86, on every platform (guest RAM's first 64 KB is mapped again just past 4 GB).
- Each indirect call site caches its last target (the dispatch table's share of the game thread 2.2% → 0.2%); fsincos computes sine and cosine from one argument reduction.
- Faster Direct3D draws: each draw copies only the vertex constants its shader reads (the renderer keeps and compares only those too), reads the render states once, and finds index bounds with vector instructions.
- Faster sound mixing: each voice decodes its samples once per block and allocates nothing while mixing.
- Textures that are grey, grey with alpha, alpha alone, or red and green alone are kept in 1 or 2 channels (a quarter or half the memory and texture bandwidth, the same pixels); SMAA's edges image is two channels.
- The present pass is built for the picture's settings: half the per-pixel shader work for a sharp, plain picture, a fifth for smooth.
- Texture decoding is 2 to 9 times faster, the same bytes.
- The pipeline cache is saved off the game thread (no first-run hitch); disc reads no longer ask the host for the file's size on every read.

### Fixed
- Clang builds for x86-64 could zero a register's upper bits in `mov al, [eax...]` (an LLVM X86FixupBWInsts miscompile, present in v0.2.4): worked around in the generated code, and the pass is turned off (`-mllvm -fixup-byte-word-insts=false`) for Clang x86-64 in this repository's builds and in the code the Windows, Linux x64 and Intel-Mac downloads compile.
- The mixer no longer uses the platform's maths library (`exp`, `pow`, `log2`, `cos`): its own, from plain IEEE arithmetic (`audio_math.cpp`), so the sound is the same sample for sample on Windows, Linux and macOS, x86-64 and ARM64 (the audio test's hash failed on macOS and under MinGW before). The reverb flushes its tail to zero below -289 dB, so processors that flush subnormals sound the same.
- On ARM, sound is now sample-for-sample the same as on x86-64 (the compiler had fused the mixer's multiplies and adds); the audio library is built without fused multiply-adds on every compiler.
- Integer scaling draws twice 640x480 1280 pixels wide, not 1279 (one column in each run of texels was blended).

## [0.2.4] - 2026-12-02

What the game's code can reach, audited without running it (a stop in the file cache on the utility drive fixed), a smaller vertex arena for the Raspberry Pi's memory, and smaller lifted floating-point code; the race's frames are unchanged.

### Changed
- Lifted code keeps the x87 tag word relative to TOP, so calls and returns in floating-point code no longer rotate it by a run-time amount, and TOP and the tags are written back only when a push, a pop or a tag change happened since the last call. After a direct call to a function whose effect on the stack pointer is proven (4,654 functions), esp is computed instead of read back. The game's code is 3.6% smaller on x64 and 3.5% on AArch64; no measurable speed change; frames identical.
- The vertex arena holds 524,288 vertices (10 MB planes: 60 MB in a race instead of 108 MB), for the Raspberry Pi's memory; the race's frames are identical.
- `docs/code-analysis.md` lists everything lifted code can reach outside itself (the 69 stubs, every kernel import and the values passed to it, the XDK libraries, Direct3D's shaders and states in the disc's data), each proven native, lifted, implemented or unreachable.

### Fixed
- A session could stop when the game reopened a file kept in its cache on the utility drive: the kernel answers FileInternalInformation (GetFileInformationByHandle's file index).
- Every status the kernel returns has an error code in RtlNtStatusToDosError, instead of stopping in XAPI's error path.

## [0.2.3] - 2026-12-02

Reliability, from GBTGhoulies--QilinRecomp 0.48–0.49: guest file names kept inside their folders, safer saves with a five-version history, memory and timer fixes, and an orderly shutdown on every exit.

### Fixed
- Guest file names can no longer reach outside the disc or the data folder (`..`, separators, drive specs, NUL and Windows device names refused); a mask that matches nothing gives STATUS_NO_SUCH_FILE, as XAPI's FindFirstFile expects.
- Saves are safer: writes, closes and offsets are checked, and the last five versions of each saved file are kept in `save-history`. Settings, the pipeline cache and copies are replaced whole through a synced temporary, and settings that can't be read are no longer overwritten with the defaults.
- Virtual memory: fixed-base reservations cover the whole range, failed commits are rolled back, decommits report what they freed.
- Timers: absolute due times on the right clock, saturating timeouts, missed periodic expirations merged into one.
- Orderly shutdown on every exit: rumble stopped, the mixer joined, the Direct3D device destroyed (workers joined, GPU idle, pipeline cache saved once), frame writes finished and an F9 capture closed. The settings menu stops rumble.
- Debugging environment paths are read as UTF-8 on Windows.

## [0.2.2] - 2026-12-02

Cheaper binding on every Vulkan 1.3 device (texture sets kept across frames, vertex planes, topology at the draw) and two renderer fixes: indexed draws that could run with no index buffer bound, and a 2D draw's extent read from the previous draw.

### Changed
- Renderer: vertex attributes live in per-attribute planes at a shared vertex index, so draws keep their vertex-buffer bindings: vertex-buffer binds fell from 99% to 3% of the race's draws, and the renderer's share of the game thread from 16.3% to 13.8% on a GTX 1080 Ti. Only core Vulkan 1.3 minimums are used. The planes take about 108 MB in the race (the arena was 64 MB).
- Renderer: the last pipeline and each stage's last sampler are found without a map or list search.
- `QILIN_DRAW_STATS=1` prints draw and bind counts every 300 frames.
- Renderer: texture descriptor sets are kept from frame to frame and uniforms have a set of their own, so a draw allocates and writes no descriptor sets. Uniforms are rebound on 38% of the race's draws instead of every draw, and the 3 KB vertex block is copied only when a constant its program reads changes (62% fewer copies). Only guaranteed Vulkan 1.3 limits are used: one path on every device, the Raspberry Pi included (`docs/graphics.md`, "Binding", has the devices' limits).
- Renderer: the primitive topology is set at the draw (core Vulkan 1.3), so strips and lists share pipelines: 16% fewer pipeline binds in the race and fewer pipelines to compile. Constant vertex attributes go into the ring only when they change.

### Fixed
- Indexed draws are no longer recorded with no index buffer bound after a command buffer's first draw was non-indexed (the validation layer flagged it during the race's loading; frames unchanged).
- A flat (2D) draw's extent is read from its own vertices when they are in the arena, not from the previous draw's (race frames 1800, 2100 and 3000 change to what was meant).

## [0.2.1] - 2026-12-02

Speed and correctness: cheaper drawing (write tracking from the game's own locks, 16-bit indices, repeated per-draw work skipped) and mixing, pipelines built off the game's thread, render resolution and anisotropic filtering checked on this game, and the recompiler's registers kept in locals; the race's frames are unchanged.

### Changed
- Lift: small leaf functions (12 instructions or fewer, no calls, no x87) run inline in their callers, at 4,071 call sites, with the return address still checked; `qilin lift --inline n` sets the size. No measurable speed change in the race.
- Difftest: fnstsw is compared without the sticky exception bits, an infinity in fsin/fcos/fsincos is modelled as the hardware does, and worker errors are reported: 8 mismatches in 2 known-harmless functions (was 17 in 7).
- Faster drawing: indexed draws use the game's 16-bit indices as they are, and per-draw work that repeats the previous draw's is skipped (combiner hashing, map lookups, buffer moves). The race's drawing costs about 17% less CPU time; frames identical.
- Audio mixing: saturation and the limiter are cheaper (no look-ahead work when nothing is near full scale), output identical sample for sample.
- Lifted code keeps registers in locals across calls: stored only if written since the last call, loaded only if read next; a direct call whose callee can't touch a register (or the x87 stack) no longer syncs it (`qilin lift` summarises what each function can touch). The code is 4% smaller on AArch64 and 10% smaller on x64; the race's speed is unchanged within measurement noise.
- Branches on several flags (jbe/ja, jl/jge, jle/jg and their setcc/cmovcc) compute their condition where the flags are made.
- Difftest: x87 arguments are counted through direct callees; all of its previously unexplained mismatches are explained (`docs/recompiler-core.md`).
- Textures and vertex streams are compared with the game's memory only after the game locked, destroyed or copied into them, not every frame: the tracking is read from this game's own Direct3D use and works the same on every platform. The race's game thread uses about 10% fewer cycles; frames byte-identical. `QILIN_CHECK_TRACKING=1` checks it, `QILIN_TRACE_LOCKS=1` logs the locks.
- Pipelines no draw has needed before are built on a thread of their own while the game runs on; the draws are recorded in order once they are ready, so pictures are unchanged (`QILIN_SYNC_PIPELINES=1` builds them on the draw).

### Fixed
- x87: fsin/fcos/fsincos/fptan treat a NaN or an infinity as in range (an invalid operation that pushes NaN results); only a finite |x| of 2^63 or more sets C2.
- Render resolution: a CopyRects into part of the frame writes only its rectangle, so the rest keeps its full-resolution detail (it was re-written at the game's size).
- fsincos and fptan on a NaN or an infinity push their NaN results as the hardware does (they left the x87 stack one short), and fsin/fcos return the NaN.
- The Vulkan pipeline cache is also saved when the game exits, and a damaged cache file is replaced instead of leaving the run without a cache.
- Render resolution (1x–4x) checked on this game: every target, clear, scissor, copy and line is drawn at the larger size, the HUD and map placed as at 1x.
- Anisotropic filtering applies to the 3D world's textures only; the GUI, HUD and map keep the console's filtering.
- 2D and 3D are told apart from the transform each draw is placed by (orthographic, pre-transformed, or a perspective built for the 4:3 screen that no camera has), and an unclassifiable projection stops the run. 2D drawn from a stable vertex buffer is now placed too.

## [0.2.0] - 2026-12-02

The first release with downloads: the game plays from start-up through the menus into a race, with pictures and sound.

### Added
- **The game plays**: it boots through the Bink movies, the title screen and the front end's menus into a race, with pictures and sound (`docs/runtime.md` has a press script that reaches a race headless).
- **Direct3D** ported to this game's D3D8 (XDK 4034): state setters, resources and the device's set-up lifted from the game's own library; the device, draws, clears, copies, Swap and the GPU waits native. CopyRects into the game's multisampled (quincunx) frame buffers, packed normals, lights on vertices without normals.
- **Sound**: DirectSound replaced natively for this game's DSOUND 3936 (mix-bin masks, its cursors, `Lock` and defaults); its 3D calculation, HRTF lookup and `XAudioCalculatePitch` are lifted from the game. The crosstalk bins go to this build's speakers (6 left front, 7 left back, 8 right front, 9 right back). `docs/audio.md` describes the game's sound.
- **Widescreen**: Hor+ by widening the cameras' field of view at SetFOV (projection and culling together); the race HUD and the front end keep their composition at wide shapes.
- **The analysis of this game's executable** (`docs/xbe-analysis.md`, `docs/code-analysis.md`): `.text` mapped into eight regions with evidence (the game, XAPI, Radical's libraries, the C runtime, Pure3D's Direct3D layer, the exception-handling funclets, the static initializers); Bink and XGraphics lifted by reach. The C runtime's hand-written assembly is recorded as conventions; OutputDebugStringA, Bink's MMX probe and Pure3D's debug break are native. Every function lifts (12,319), with no unknown byte in a lifted region and every jump table in lifted code proven.
- **F9 captures**, as in GBTGhoulies: the next 12 frames, the draws in them and the render targets they sample, packed into `captures/<date-time>.tar` in the data folder; a banner says where for a few seconds and the F1 help names F9. `QILIN_CAPTURE=N` makes one from frame N in runs without a window. PNG frames and captures are compressed, and can be written on a thread of their own.
- The settings' sound device (`[sound] device`, "Sound device" in the settings menu), from Ghoulies; a device that fails or goes away is retried each second.
- The settings' language sets the game's own language index (on the US disc only the loading screen's caption differs).
- `QILIN_DUMP_SHOWN=WxH` dumps frames through the settings' SMAA and FSR, so both can be checked headless; `--dump-every N` writes every Nth frame.
- The game's clock (time-stamp counter and tick count) stands still under the settings menu.
- Kernel: the performance counter, system memory, ANSI-to-Unicode strings and the return to the dashboard, as this game's XAPI 4034 reaches them; FileFsVolumeInformation; MmFreeContiguousMemory through the kernel windows; the scheduler gives the Xbox's priority boost when a wait is satisfied (loading had run one read per quantum). Start-up runs through XAPI as on the console (`docs/runtime.md`).
- The controller library checked against XDK 4034 (the game's `XInitDevices` jump at `0x1B0F7C`).
- The lifter handles `bt`/`bts`/`btr`/`btc` (the C runtime's `strpbrk`); function discovery finds one- and two-instruction functions in vtables and treats `int3; ret` debug breaks as function entries.
- `qilin identify` recognises EA-019, built 27 October 2001, and asks for the `art`, `movies` and `sound` folders.
- The WAV capture reports failures, writes past 2 GB and stops at 4 GB (from Ghoulies).

### Changed
- The renderer binds the index buffer once per command buffer, binds descriptor sets only when they change, and copies the combiners' uniform block only when it changes; textures' memory comes from shared 16 MB blocks; frame read-back uses cached memory. The fixed-function vertex program is built once per configuration, not for every draw (7% of the race's game thread before).
- Pure3D's projection type 1 is identified as the GUI's normalised 2D layer (sprites, HUD icons, the race map, start-up screens): placed by the HUD setting, not widened.
- `QILIN_TRACE_DETAIL` prints the projection matrix and no longer stops at a vertex program's draw with a packed normal.
- The game's GetTickCount reads an up-to-date millisecond, so its frame steps are even at high frame rates; `QILIN_FPS` shows the spread of those steps.
- Read-only data sections (`.rdata`, `DOLBY`) are mapped read-only, so a write there stops the run instead of putting memory out of step with the constants folded at lift time.
- `SetRenderState_EdgeAntiAlias` and `_CIfmod` are lifted, no longer native; the runtime's indirect calls use the generated hash table.
- Function discovery: declared entry points (start-up roots, lifted library functions) are always functions, and `qilin lift` fails loudly on one that is really a label; pointer tables into unaligned library code (fmod's `_trandisp`) seed functions and secondary entries.
- The lifter sends indirect calls through a generated hash table (`gen::dispatch`, about 1.3 probes a lookup) instead of a binary search, and replaces x87 operands in read-only sections by their values at lift time (5,023 operands; AArch64 code 1.4% smaller).
- The differential test derives its settings from `gen/conventions.json` (`tools/difftest/settings.py`) and runs on Windows with zig; `verify_decoder.py` runs on Windows (all 494,978 reachable instructions agree with LLVM).
- `QILIN_MSVC_MP` caps how many lifted files MSVC compiles at once (default 6).
- The downloads' `compile_memory_mb` is this game's own, 800 (Barbie's 1300 before): its largest lifted file compiles in 573 MB with zig's Clang and 169 MB with LLVM-MinGW's.
- The documents, the downloads' READMEs and `.recomp.json` describe a game that runs.

### Fixed
- Widescreen: every 3D camera now follows the aspect setting. That includes cameras from the game's own art (the front end's road and driver-select car, the loading screen's Bart), the start-up screens' camera and two players side by side, which were all still 4:3. Any other unexpected camera state stops the runtime and names it.
- Widescreen: changing the shape in the settings menu now resets the art's cameras too (`tVectorCamera`'s vtable corrected).
- The race's map keeps its shape at wide pictures.
- The renderer (GBTGhoulies' fixes since the seed): swapchain acquire semaphores are no longer reused while a wait on them is still queued (Ghoulies 0.42.2); dynamic-rendering passes are ordered with a barrier even when the layout stays the same; descriptor-pool rollover no longer puts a draw's data in the other slot's ring; the back buffer uses the depth attachment asked for; final-combiner arithmetic (signed V1R0_SUM, unclamped inputs, alpha 0 for V1R0_SUM/EF_PROD); vertex-program LOG of 0 and infinity, and LIT specular when N·H ≤ 0; D3DTSS_MAXMIPLEVEL and D3DTSS_ALPHAKILL honoured.
- Rumble stops at once when turned off, and a waiting controller takes a freed port.

### Tests
- Ghoulies' pixel regressions, PNG writer, capture archive and alpha-kill checks; a compressed-texture tolerance of 4 that NVIDIA cards need (`qilin_gfx_tests` now passes on a GTX 1080 Ti).

## [0.1.0] - 2026-12-01

### Added
- The project, seeded from BarbieWildHorseRescue--QilinRecomp 0.17.1 (the newest original-Xbox sister, itself from GBTGhoulies--QilinRecomp): the recompiler (`qilin`: XISO, XBE, function discovery, the x86 lifter), the runtime (kernel, scheduler, the Vulkan 1.3 renderer, the mixer, SDL3 platform layer, the F1 settings menu), the player kit and its launcher, the tests and CI. Renamed for The Simpsons: Road Rage; nothing about the other game is kept: `recomp/src/game.hpp`'s tables, the code regions, the game's hooks and native functions are empty, and the native Direct3D and DirectSound still carry the other game's XDK internals until they are ported to this build (XDK 4034; DirectSound 3936).
- The supported build recorded: the USA release (EA-019, title ID 45410013, built 2001-10-27), SHA-256 `ffd49eb8…9410`.
- `xdk_symbols.inc` (315 XDK functions named by XbSymbolDatabase) and `xdk_ret_bytes.inc` (271) generated from this game's `default.xbe`.
- The documents, scripts, player kit, CI and `.recomp.json` describe this game (Radical Entertainment / Electronic Arts / Fox Interactive, 2001) and this project's state: early, the game not yet running, no download released. Barbie's validation record is gone.
