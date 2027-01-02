# Troubleshooting

What the launcher and the game say when something is wrong, and what helps. The words in quotes are the messages' own, in English; the launcher's window, the boxes shown before the game's window and the settings menu may show them in your language.

The game's messages are in two files beside each other, `run.log` and `run-errors.log`: in the `work` folder, which is in the download's folder on Windows and Linux and in the data folder on a Mac. On Android, the app's **Save troubleshooting log** collects them. A build's are in `work/build.log`. After a failure copies are kept as `run-failed.log`, `run-errors-failed.log` and `build-failed.log`, so starting again doesn't lose them.

## The game doesn't build

| Message | What to do |
|---|---|
| "The disk is full: …", "Building the game needs about … free" | Free that much room on the drive named, or move the whole download folder to another drive. What was compiled is kept. |
| "This computer ran out of memory" | Close other programs, then **Try again**: it goes on from the files already compiled. |
| "A file of this download is missing", "This download is incomplete" | An antivirus may have taken a file, or the zip was opened without unpacking all of it. **More**, **Repair this download**; or unpack it again, and tell the antivirus to leave the folder alone. |
| "The built game is gone from this folder", "its program is gone again" | An antivirus takes the game as it is made, as nobody has seen that program before: it is made on your computer. Tell the antivirus to leave the download's folder alone (Windows: Windows Security, Virus & threat protection, Manage settings, Exclusions), then **Try again**: it takes a moment, not a whole build. |
| "This folder's path is … characters long" | Move the download folder to a short path, such as `C:\Games`. |
| The launcher says that the folder is in OneDrive | Move the download folder somewhere that isn't synchronised, such as `C:\Games`. |
| "The build input changed during the build" | The disc image or folder was changed, or its drive went away. Choose it again. |
| Anything else | **Build again from scratch** compiles everything anew. If that fails too, send `work/build.log`. |

## The disc isn't accepted

- **"This is a file, not a folder"**: choose the Xbox disc image (`.iso` or `.xiso`), the extracted folder that holds `default.xbe`, or `default.xbe` itself.
- **"… is a packed file (an archive)"**: unpack the zip, 7z or rar first.
- **"A computer's drive can't read an Xbox disc"**: the disc was put into the computer. An image of it has to be made with an Xbox or a drive that can read its discs.
- **"This Xbox disc image is …, not …"**: the disc of a game this port doesn't play. **"a release this port doesn't know"**: this game from another region.
- **"The unpacked disc isn't whole any more"**: files went from the data folder's `discs` (a cleaning program, an antivirus). Choose the disc image again, and it is unpacked anew.
- **"Your disc isn't at … any more"**: its drive isn't connected, or it was moved. Connect it and press **Look again**, or choose it again.

## The game doesn't start

| Message | What to do |
|---|---|
| "The game needs a graphics driver with Vulkan 1.3" | Update the graphics driver from its maker (NVIDIA, AMD or Intel). On Linux the message names the packages for your distribution. On a Raspberry Pi: Raspberry Pi OS Trixie or later. |
| "Windows refuses it (Smart App Control, …)", "Windows' Smart App Control is on" | Windows 11's Smart App Control refuses programs that nobody has signed or that it hasn't seen before, and the game is made on your computer. It has no exception for a single program: it can only be turned off as a whole (Windows Security, App & browser control, Smart App Control settings). It protects the whole computer, and some versions of Windows can't turn it on again without being reset, so that is for you to decide. On a computer somebody else manages, ask them. |
| "Windows found a virus or unwanted software in it" | The game is made on your computer, so no antivirus has seen it before. Tell the antivirus to leave the download's folder alone, then start it again. |
| "This account may not use the graphics card" (Linux) | Add the account to the groups `render` and `video` (`sudo usermod -aG render,video $USER`), then sign out and in again. |
| "macOS runs this app from a read-only copy" | Quit it, drag the app onto Applications in the Finder and open it there. |
| "Vulkan finds no graphics card here" | Install or update the graphics card's driver. |
| "this is not the build the game was made from" | The disc chosen now is another release than the game was built from. Choose the first one, or build again. |
| "the disc folder … has no default.xbe" | The extracted disc was moved or partly deleted. Choose it again. |
| It starts, but a setting makes it unplayable | Close it and rename `roadrage.ini` in the data folder: the game starts with the default settings. |

## It is slow, or it stutters

1. F3 shows the frame rate, and what holds it back when it falls behind: the graphics card or the processor.
2. The graphics card: settings menu, **Display**, **Quick choices**, **Light**. Alone, *Render resolution* and FSR 3 cost the most.
3. The processor: close other programs. On a laptop, connect the charger.
4. New places can halt for a moment in the first minutes. What the graphics card's driver made for them is kept for the next time.
5. A phone that is hot, or saving its battery, draws fewer pictures between the game's own until that is over.

## The picture is wrong

Tick **Original** in the settings menu (F1). If the fault goes, one of the display settings causes it: untick it and change them one by one. If it stays, press **F9** while it shows: the next 12 frames are saved to the data folder's `captures` folder. Send that with your report.

- **Full screen shows nothing, but the game runs:** press Alt+Enter for a window.
- "The graphics card stopped and was started again": its driver was updated or reset. The game goes on. If it happens often, update the driver, and take back any overclocking.
- A setting is refused for want of memory: the game goes on with less in this run, and your settings stay as they are. Lower *Render resolution*.

## There is no sound, or it crackles

- The Game page: look at **Volume**, **Mute** and **Mute when another window has the focus**.
- "no sound device" in the log: the game goes on by itself, and is heard when a device is there.
- "the selected sound device (…) is unavailable": it was unplugged; the system's default plays. Choose another under **Sound device**.
- "ran out of sound": raise *Sound latency* on the Game page. The sound comes a little later then.

## The controller doesn't work

- **Try the controllers** on the Controls page shows what each one sends: its sticks, triggers, buttons and battery.
- "no controllers connected": the keyboard plays until one is there. A controller plugged in later is picked up.
- "… isn't known to SDL as a gamepad": settings menu, **Controls**, **Use it** beside its name, then put right the buttons that aren't where they belong. Or put a `gamecontrollerdb.txt` with its mapping into the data folder.
- "… is connected, but this account may not read it" (Linux): install the distribution's `steam-devices` package (the udev rules for controllers), then connect the controller again.
- Something moves alone: raise the **Stick dead zone**.
- On a phone or tablet, buttons in the wrong place: **Move the buttons** on the Controls page.

## Saves

- A box or notice says that a save couldn't be written: the drive is full, the folder can't be written to, or another program holds the file. The message names the reason. The save is kept in memory and tried again while the game runs, so put it right before you end the game.
- To go back to an older state of one save: settings menu (F1), About page, "At the next start". To go back to an earlier day with all of them: **Go back to older saves** on the launcher's More page, which has the last 30 backups (the data folder's `save-backups`).
- To take your saves to another computer: **Back up the saves** on the launcher's More page makes a .zip of them, **Take in saves** on the other computer reads it. A folder copied from an Xbox (`UDATA` or the game's own in it) works too.
- Hit & Run (USA, Japan), after playing with version 0.9.0 or older again: those saves are in the old folder, `hit-and-run`. Delete `saves-brought.txt` in the `hit-and-run-usa` folder beside it, and start the game: the newer saves are copied over, and those they replace are kept in `saves-before`.

## Reporting a problem

1. **Copy details for a report** (Game page) puts the version, the graphics card and the settings on the clipboard.
2. If the game stopped, **Save crash report** in the launcher packs the logs into one file.
3. Say where in the game it happened, and whether it happens again there.

The data folder is `%LOCALAPPDATA%\qilin\roadrage` on Windows, `~/.local/share/qilin/roadrage` on Linux and `~/Library/Application Support/qilin/roadrage` on a Mac. **Open the data folder** on the Game page opens it.
