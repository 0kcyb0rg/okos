# okOS (linux-ui)

A tiny Linux where the whole interface is ArchiveTV's UI: the same windows, pixel font, button hints, TV mascot, sounds and four themes (Cute, Night, Game Boy, Plain). It's built for the Fujitsu LifeBook P1630 (1280×768) but runs on most x86-64 PCs.

`okOS` is a working name. To change it, edit `OS_NAME` in `shell/home.c` and `VERSION`/os-release in `build_iso.sh`.

## Try it

1. Write `okos-0.1.iso` to a USB stick (balenaEtcher, Rufus in "DD image" mode, or `dd if=okos-0.1.iso of=/dev/sdX bs=4M`).
2. On the P1630, press **F12** at the Fujitsu logo and pick the USB stick.
3. The boot menu starts okOS after 3 seconds. You land on the hello screen, then the home screen.

It's a live system: nothing is installed, and anything you download goes to RAM and is gone after a restart.

## Controls

Every app gets the Miyoo's buttons from the keyboard, and on the laptop the hint bar at the bottom names the actual keys ("Enter Open", "Esc Back", "Tab Next tab"). Taps on the touchscreen press the button that a row, tab or footer hint stands for.

| Button | Keys |
|---|---|
| D-pad | Arrow keys |
| A | Enter, Space, A |
| B | Esc, Backspace, B |
| X | X, Delete |
| Y | Y, Insert |
| L / R (tabs) | Shift+Tab / Tab, PgUp / PgDn, Q / W |
| L2 / R2 | Home / End |
| START | Ctrl+Enter, F5 |
| SELECT (theme) | F1, \` |
| MENU (power) | F10, Menu key, power button |
| Home screen (app keeps running) | Windows key, Ctrl+Esc |
| Switch to running app 1, 2, 3… | Windows key + 1, 2, 3… |
| Next running app | Windows key + Tab, Alt+Tab |
| An SD card or USB stick's menu | Windows key + its number |

**Gamepads** work everywhere too: plug one in and the d-pad (or left stick) moves, and the buttons go by position (bottom = A, right = B, left = X, top = Y), plus shoulders, Start and Select. The pad's home/guide button is the Windows key. As soon as you press something on the pad, the hint bar switches to button names; typing switches it back. Old SNES/PlayStation-style USB pads that number their buttons get the usual layout.

- In search boxes and password fields a real keyboard types directly.
- Touch: tap = press, long press = Y (save), swipe up/down = scroll, swipe left/right = page or seek. Tapping the TV in the corner goes back.
- Volume and brightness keys work everywhere. Ctrl+Q quits an app.
- **PrtSc or F12 takes a screenshot** in any okOS app: the screen flashes, a little camera shows in the corner, and the picture lands in `~/Pictures/Screenshots` (open it in Files). It works in the Terminal too.

## Apps

- **ArchiveTV**: Internet Archive videos.
- **Radio**: internet radio.
  - Tabs: ★ Favorites, Stations (your `stations.m3u`) and Browse.
  - Browse searches radio-browser.info by name, genre or country.
  - Now Playing shows the song title when the station sends one, plus level bars in the theme's colours. Y saves a favorite, X turns the screen off.
  - It's also the music player for Files: `radio <app> <data> --play list.m3u [index]` plays a list of files, shows each song's tags and length, and moves on by itself.
- **Files**: your folders and USB sticks.
  - Tabs: Files (starts in your home folder) and Drives (Home, Trash, Whole computer and any USB stick or SD card). A on a stick opens it; X on it ejects it safely.
  - A opens: folders go in, pictures open in a viewer (L/R for the next one; small pixel art is zoomed crisp), text files open in a reader, music plays in Radio's music player (the whole folder, in order; L/R skips), and videos play in ArchiveTV.
  - X is the actions menu: Copy, Move, Paste here, Rename, Delete, New folder, Show hidden files, Info. Delete goes to the trash (the standard Linux one, `~/.local/share/Trash`), where "Put back" returns it. A USB stick has no trash, so deleting there asks first.
  - B goes up a folder. Each file kind has an icon (`file-folder`, `file-music`… sprites), so Pixel can redraw those too.
- **Notes**: little text notes in `~/Notes`, typed on the laptop's keyboard.
  - The list shows each note by its first line, newest first. A opens, X deletes (to the trash), and the top row starts a new note.
  - In a note: type away. Arrows move, Home/End go to the line's start/end, PgUp/PgDn page, Ctrl+S saves, Esc saves and goes back. F10 opens a menu with an on-screen keyboard (for typing by touch), Delete and Theme. Notes also save by themselves every few seconds.
  - Files can open any text file in Notes ("Edit in Notes" in the X menu). Notes are plain UTF-8 `.txt` files; the font only has Western European letters, so other scripts show as `?`.
- **Terminal**: a shell in an okOS window (`okos-term`): the same header, frame and colours as every other app, the m5x7 font, box drawing for text interfaces, and DejaVu Sans Mono for symbols m5x7 doesn't have. Ctrl+= / Ctrl+- change the text size (remembered), Shift+PgUp / PgDn scroll back, and `exit` goes back home. It's a real terminal (xterm-256color, true colour), built on libvterm.
- **Claude**: opens the okOS terminal and starts Claude Code; press the Windows key and it keeps working while you do something else.
  - Claude Code's program needs a processor with AVX (about 2011 or newer). The P1630's Core 2 Duo doesn't have it, so on computers like that the Claude app runs Claude Code **on your Mac over SSH** and shows it here. On the Mac, turn on System Settings → General → Sharing → Remote Login, and install Claude Code there. The first time, the app asks for the Mac's name and your user name there, makes a key, and asks for your Mac password once (`ssh-copy-id`). The choice is kept in `~/.config/okos/claude-remote`; delete it to set up again.
  - **Claude on the Mac can work on the laptop too.** While the Claude app is open, okOS starts a private SSH server on the laptop (127.0.0.1:22630, key-only, just your user) and tunnels it back to the Mac, where it's `ssh okos-laptop`. Setup adds that `Host okos-laptop` entry to the Mac's `~/.ssh/config` and writes `~/okos-laptop/CLAUDE.md`, which tells Claude how to read, edit and copy files on the laptop (`ssh`, `scp`, `rsync`, `sudo`). Claude starts in `~/okos-laptop`. The tunnel closes when you leave the app.
  - On a computer with AVX, the app installs Claude Code with the official installer (`curl -fsSL https://claude.ai/install.sh | bash`), which needs Wi-Fi and a Pro/Max/Team/Enterprise or Console account. Claude Code wants 4 GB+ RAM, so the installed system gets 2 GB of swap to help.
- **Books**: an ebook reader. It lists the `.epub`, `.txt` and `.html` books in `~/Books` (any folders inside) and the `.epub` files in `~/Downloads` (so books downloaded in Web show up), most recently read first, with how far you got.
  - Pages are set in a real book font (Liberation Serif; or "Clean", Liberation Sans; or "Pixel", the okOS pixel font at sizes that stay crisp), two pages side by side on the wide screen, with chapters starting on a new page and headings, italics, bold, lists, quotes and scene breaks kept. Hebrew reads right to left.
  - Right, Down, R1, A or Space turn the page; Left, Up or L1 go back; Home/End (L2/R2) jump a chapter; X lists the chapters; Y shows the page full screen; SELECT changes the theme. Tapping the left third of the page goes back, the rest goes on. MENU has text size, font, one or two pages, even right edges, the page-turn sound, and Home screen / Quit.
  - It remembers where you are in every book (`~/.local/share/okos/books.txt`); settings are in `~/.config/okos/books.conf`. A on an `.epub` in Files opens it in Books. Project Gutenberg `.txt` files lose their licence header and footer, and their "CHAPTER" lines become chapters. No DRM'd books, PDFs or pictures (yet).
- **Games**: PlayStation, PSP and Linux games in one list, with filter tabs (All, PS1, PSP, Linux). Pick one and it plays; there's no emulator to choose or set up.
  - Put games in `~/Games` (any folders inside), or in a `Games`, `roms` or `psx` folder on a USB stick. PlayStation games are `.cue`, `.chd`, `.pbp` or `.m3u` files (and `.bin`, `.iso`, `.img`, `.exe` inside a folder called `psx`, `ps1` or `playstation`). The `.bin` tracks a `.cue` names, and the discs an `.m3u` lists, are hidden so each game shows once. A in Files on a `.cue`, `.chd` or `.pbp` plays it too.
  - **Copying games off a card.** Plug in an SD card or USB stick with games on it (an Onion/Miyoo card's `Roms/PS` works as it is) and Games opens it, finds them and asks: Copy all, Choose (pick which, with the total size), or Not now. Copying shows progress (B stops; games already copied stay), puts each game in `~/Games/psx` (games made of several files get their own folder, with their `.bin` tracks or discs), takes a PlayStation BIOS from the card's `BIOS` folder if this computer has none, and offers to eject the card at the end. Until then, the card's games are in the list too (marked "SD card" or "USB stick") and play straight off it, with a "Copy N games from…" row at the top; X on one of them copies just that game. A game that's already here (same file name) shows once. Resume points carry over to the copy.
  - Linux games: a folder in `~/Games` with a `launch.sh` in it, or any installed program whose `.desktop` file says it's a game. They run full screen in cage (with Xwayland for X11 games); quitting the game comes back to the list.
  - The emulator is built in: Games loads the PCSX ReARMed libretro core straight into itself (`cores/`, built for the Core 2 with the Lightrec recompiler), with no RetroArch.
  - **It carries on where you left off.** Leaving a game (Save and quit, the Windows key, or okOS stopping it) saves a resume point, and next time the game picks up from there. "Start over" in the game's menu, or "Play from the start" in the list's X menu, begins again. Memory cards are kept too. Both live in `~/Games/saves/psx`.
  - In a game: Esc (or Select+Start on a pad) opens the menu: Resume, Start over, Change disc (for multi-disc `.m3u` games), Controls, Home screen, Save and quit. Keyboard: arrows, Z/Space = Cross, X = Circle, A = Square, S = Triangle, Q/W = L1/R1, E/R = L2/R2, Enter = Start, Right Shift or Backspace = Select. The Windows key pauses the game and goes home; Win+number comes back.
  - A PlayStation BIOS is optional: games start with the built-in HLE BIOS, and putting a real one (`scph5501.bin` etc.) in `~/Games/bios` makes more of them work. Core settings can be changed in `~/.config/okos/games/pcsx_rearmed.opt` (`key = value`). By default it skips drawing a frame now and then if the laptop falls behind, so the sound stays smooth.
  - **PSP (experimental).** PSP games (`.iso`, `.cso`, `.pbp`, `.chd`, or anything in a `psp` folder) play through the PPSSPP libretro core, also built into Games (`cores/ppsspp_libretro.so`, with the PSP fonts and files it needs in `cores/PPSSPP`). Games tells PSP and PS1 `.pbp`/`.iso` files apart by looking inside them. Copying from a card puts them in `~/Games/psp`; saves and resume points live in `~/Games/saves/psp`. It draws in software at the PSP's own 480×272 with frame skipping on, because the P1630's GMA 4500 is too old for PPSSPP's OpenGL renderer: 2D games and light 3D ones should be fine, heavy 3D ones will be slow. Settings: `~/.config/okos/games/ppsspp.opt`.
  - "okOS Pad Test" comes with it: a tiny PlayStation program (source in `apps/games/demo`) that moves a square with the d-pad, colours it by button, lights a box for each button and beeps while Cross is held, for checking a pad and the sound.
- **Web**: a small browser in okOS's style (`apps/browser`, `okos-browser`) on WebKit, the engine behind Safari, from Ubuntu (WebKitGTK 2.52, kept patched by System updates). It runs full screen under cage and stays light: two tabs at most, a **Pics** switch that stops pictures loading (Ctrl+I), a **Phone** switch that asks sites for their phone-sized pages (Ctrl+M), zoom (Ctrl+= / Ctrl+-, 125% to start; it's remembered), no GPU work, small caches, and video only when you tap it. Each tab gets WebKit's bubblewrap sandbox.
  - Keys: Ctrl+L address (words search DuckDuckGo's HTML version), Ctrl+T / Ctrl+W open and close the second tab, Ctrl+Tab / Ctrl+1 / Ctrl+2 switch, Alt+Left/Right back and forward, F5 reload, Esc stop. The touchscreen, touchpad and mice work as usual. The **Windows key** goes back to the home screen; Web closes, and its tabs come back next time (`~/.config/okos/web-session`).
  - Cookies and site data are kept in `~/.local/share/okos/web`; downloads go to `~/Downloads`. The start page has a few light sites (Wikipedia, DuckDuckGo, NPR text, CNN Lite, Hacker News).
  - The older terminal browser is still there as the command `okos-web` ([Carbonyl](https://github.com/fathyb/carbonyl), downloaded the first time, about 80 MB). Programs in okos-term that ask for the mouse (Carbonyl, htop, mc…) get touchscreen taps, touchpads and mice as terminal mouse events (`plat_pointer_mode`).
- **Pixel**: edits okOS's pixel art, meaning the laptop mascot (every mood and frame), ArchiveTV's TV, and the gear and star icons.
  - Each pixel is a colour role (outline, pink, screen, feet…), not a fixed colour, so one drawing works in all four themes. The right side previews the frame in Cute, Night, Game Boy and Plain at once.
  - Keys: A paints (hold A and move to draw), X erases, B picks the colour under the cursor, Y undoes. L/R change colour and L2/R2 change frame. SELECT paints on all frames at once, which is handy for the body or the feet. START saves. Tapping a pixel or a swatch works too.
  - Saving writes `~/.config/okos/sprites/<name>.spr`, and every okOS app picks it up within a second. "Back to the original" in MENU undoes it.
- **Store**: installs okOS apps from a catalog, like Mixtape. A installs or updates, X removes, and Y refreshes the list. Installed apps land in `~/Apps` and appear on the home screen; a store copy replaces the built-in one.

## Home screen

- **Apps**: ArchiveTV, any app in `~/Apps`, and the Console. The Console is a real text terminal on tty2, in the m5x7 font and the current theme's colours. Alt+F1 brings you back.
- **Wi-Fi**: networks via NetworkManager. A joins (the on-screen keyboard asks for the password), X rescans, and the top row turns Wi-Fi on and off.
- **⚙ Settings**: theme, menu sounds, volume, brightness, time zone, battery saver, what closing the lid does, Remote login, System updates, About, and power (off, restart, sleep).
  - **Time zone:** pick a region, then a city (type a letter to jump). The clock sets itself over Wi-Fi.
  - **Battery saver:** Off, On battery (the default) or Always. When it's on, the CPU runs slower and the screen dims to 40% at most; the old brightness comes back when it turns off. The row turns green while it's active.
  - **Closing the lid:** Sleeps (the default) or Keeps running, for music with the lid shut.

Each app row has a small icon. Icons are sprites named `app-<folder>` (for example `app-radio`), so you can redraw them in Pixel. An app can pick a different one with `"sprite": "name"` in its config.json; apps without one get `app-default`.

### Leaving and quitting apps

**MENU (F10) at an app's top level opens the same menu in every okOS app**: *Home screen (keep it running)*, *Quit <app>*, or *Back* (`ui_app_menu()` in plat_linux.c). B on an app's main screen still quits where it always did. In Terminal, F10 at the shell prompt opens it (full-screen programs like htop still get F10); in Web, F10 offers Home screen or Quit (Web closes either way and brings its tabs back next time).

Only one of each app runs: opening an app that's already running brings it back. On the home screen each app is listed once; a running one says **Win+N** next to it, Enter goes back to it and X quits it.

### SD cards and USB sticks

When a card or stick is plugged in, a little card (or stick) icon shows at the top right of every okOS screen, numbered after the running apps, and blinks for a few seconds when it first appears. Windows key + its number opens its menu from anywhere: **Copy games to this computer** (opens Games, which finds the games and copies them), **Open in Files**, or **Eject**. Once ejected, the icon goes away until it's plugged in again. okOS checks card readers for a card every 2 seconds (`/etc/tmpfiles.d/okos-media-poll.conf`), so readers that can't announce a card themselves still work.

### Apps that keep running

- Press the **Windows key** (or **Ctrl+Esc**) in any app to go to the home screen while the app keeps running: Radio keeps playing, Claude keeps working, a download keeps going.
- Running apps show as small numbered icons at the top right of every screen (the one you're in is highlighted), and at the top of the Apps list on the home screen. Enter brings one back (so does opening it again); X stops it.
- **Jumping between them:** Windows key + 1, 2, 3… goes straight to that app, from anywhere. Windows key + Tab (or Alt+Tab) goes to the next one, and after the last one, to the home screen.
- **Picture in picture:** leave ArchiveTV while a video plays and it keeps playing in a small window in the bottom-right corner of every screen, sound included.
- Sound from several apps mixes (ALSA dmix), so menu sounds still work while the radio plays.

### Updating okOS

The okOS version lives in `/usr/share/okos/version` (since 0.12.5; Ubuntu's base-files updates could turn `/etc/os-release` into Ubuntu's, which hid okOS updates; os-release is now diverted too). An older install that Settings says is up to date can be brought up to the newest okOS from Terminal or the Console: `curl -L raw.githubusercontent.com/0kcyb0rg/okos/updates/u | sudo sh` (keeps your files, then restarts).


okOS updates itself from this repo's [`updates` branch](https://github.com/0kcyb0rg/okos/tree/updates), separately from Ubuntu's package updates (the repo has to be public for that):

- **Settings → System updates** first looks for a newer okOS (okOS also looks by itself every few hours, and again whenever you open Settings; "okOS x.y ready" shows next to the row). If there is one, it shows the version and size, downloads it, checks it, installs it and restarts the home screen. Your files and settings stay. Then it carries on with Ubuntu's updates as before.
- The Settings row says "okOS 0.9.1 ready" on its own when one comes out (it checks every few hours while online).
- **No internet?** Put `okos-update-<version>.tar.gz` (and its `.sha256`) on a USB stick, open it in Files, press X and choose **Install this okOS update**.
- From a terminal: `okos-update check`, `sudo okos-update install` or `sudo okos-update install /path/to/okos-update-<version>.tar.gz`.

`./build_iso.sh image` makes the ISO (for new installs), the update bundle (`okos-update-<version>.tar.gz`: okOS's own files, the packages it needs and a small post-install script) and `latest.txt` (what installed systems check) in `out/`. `tools/publish_update.sh` puts the bundle and `latest.txt` on the `updates` branch, which only ever holds the newest one. ISOs are too big for git; attach them to a GitHub release by hand if you want them online.

### Sleep, battery and updates

- **Sleep screen:** after 3 minutes without a key press, the laptop dozes off and drifts around the screen with the time under it. After 10 minutes the backlight turns off. Any key wakes it, and that key does nothing else. This only happens on the home screen, not while an app is open.
- **Battery:** home warns once when the battery drops to 15% and again at 5%, while unplugged. At 10% or less, a small blinking battery appears in the top-right corner of every okOS screen, apps included.
- **System updates:** checks Ubuntu for security and bug fixes, says how many there are, and installs them with progress. If a restart is needed, it offers one. The kernel stays at the version okOS was built with, so the boot menu keeps working. On the USB stick only okOS updates are offered, and they last until you restart, since nothing there is kept.

### Installing okOS

On the USB stick, go to Settings and choose **Install okOS on this computer…**. Then:

1. Pick the disk. The USB stick okOS is running from is never offered.
2. Confirm twice, because the disk is erased.
3. Wait about 10–20 minutes. Your files from the live session come along, including downloads, favorites, Store apps and Pixel edits.

Take out the stick and restart. The installer:
- sets up BIOS boot (like the P1630) or UEFI, whichever the computer uses;
- creates 2 GB of swap;
- installs the okOS boot menu.

You can also run it by hand: `sudo okos-install --list`, then `sudo okos-install /dev/sdX`.

### Remote login (SSH)

Remote login is off by default. When you turn it on in Settings, okOS:
- makes a new random password, like `neon-mango-4821`;
- shows the laptop's address.

From a Mac on the same Wi-Fi, run `ssh okos@<address>` in Terminal. That's also how Claude Code on the Mac can work on the laptop. Turn it off again in Settings when you're done.

The theme is system-wide. If you change it in ArchiveTV (SELECT), home and the console change too.

## Adding your own apps

Apps are Onion-style folders, the same as on the Miyoo:

```
~/Apps/MyGame/
  config.json   {"label": "My Game", "description": "...", "launch": "launch.sh"}
  launch.sh     starts the program (it gets the screen, keys and sound to itself)
```

To make an app look native, build it on `libatv/`:

- `ui.c` draws the screens (lists, tabs, menus, keyboard, mascot).
- `plat_linux.c` gives the SDL 1.2 subset the Miyoo apps already use: KMS screen, evdev keys and touch, ALSA sound.
- The same `ui.c` still builds for the Miyoo, where the scale defaults to 2× and nothing changes.

The home screen passes `ATV_THEME` and `ATV_THEME_FILE` to every app.

## Pixel art files

The built-in sprites are plain text in `assets/sprites/*.spr`, one letter per pixel (see the comment at the top of each file), so you can also edit them in any text editor on the Mac. `build_iso.sh` installs them to `/usr/share/okos/sprites` and draws the boot menu from them. To make an edit from the laptop the new default, copy `~/.config/okos/sprites/<name>.spr` into `assets/sprites/`. `tools/export_sprites.c` regenerates them from the original drawings in `libatv/ui.c`.

## Publishing apps to the Store

The Store reads a plain-text catalog. The address of the catalog is in `/etc/okos/store.url` and defaults to `https://okcyborg.com/okos/catalog.txt`. Nothing is hosted there yet: until something is, the Store shows its built-in list (`store/catalog.txt`).

To publish an app:

```
tools/pack_app.sh apps/radio Radio 0.3 out/store Apps "Internet radio"
```

1. The command above writes `out/store/Radio-0.3.tar.gz` and prints a catalog entry (with size and sha256).
2. Upload the `.tar.gz` and `catalog.txt` to the same folder on your site.
3. Paste the printed entry into `catalog.txt`.

Bump the version, and the Store shows "update!" on every laptop.

## What's where

```
libatv/        shared UI + Linux platform layer (ui.c is the single source of the palettes)
apps/archivetv ArchiveTV: src/atv.c builds for both the Miyoo (src/build.sh) and okOS (src/build_linux.sh)
apps/radio     Radio (the Miyoo Radio's player, rebuilt on libatv; FFmpeg handles https and HLS)
apps/store     the Store; store/catalog.txt is its built-in catalog
apps/games     Games: src/games.c (list + a small libretro frontend), cores/*.opt (core settings), demo/ (the pad test)
shell/         okos-home, the home screen
os/            rootfs files (session, autologin, Wi-Fi, sudo, console theme), packages.txt, GRUB menu
tools/         build_cores.sh (emulator cores, pinned commits, -march=core2), pack_app.sh (Store packages), themes.py (THEMES[] -> themes.json, console palettes, fonts), render_boot.c (boot screen), make_overlay.py
build_iso.sh   builds everything into out/okos-<version>.iso (Ubuntu 24.04 host, run as root)
```

## Rebuilding

On an Ubuntu 24.04 x86-64 machine or VM:

```
sudo ./build_iso.sh          # all of it, about 20 minutes
sudo ./build_iso.sh apps     # only the programs and theme assets
```

## How it works

- The base is Ubuntu 24.04 minimal, with no desktop, no X and no Wayland.
- tty1 logs in automatically and runs `okos-session`, which keeps `okos-home` running.
- Apps draw straight to the screen with KMS dumb buffers, page-flipped on vsync. No GPU driver is needed, which suits the GMA 4500.
- The home screen gives the screen to an app and takes it back when the app exits, just like Onion.
- ArchiveTV links a small static FFmpeg 6 (only the decoders archive.org needs). `ffcompat.c` maps its FFmpeg 2.4-era calls onto FFmpeg 6, so `atv.c` is the same file on both devices.
- On 1280×768 the UI draws at 3× (a 426×256 virtual screen) with a 4× font. The Miyoo stays at 2× with a 3× font.

## Known limits (v0.6)

- **Live mode:** on the live USB, everything still lives in RAM until you install.
- **GPU apps:** OpenGL apps (raylib games) need Mesa, which isn't included yet.
- **Untested on the real P1630:** okOS has only been run in QEMU. If the touchscreen, Wi-Fi or sound don't work there, the log is `~/.config/okos/home.log`, and ArchiveTV's is `~/.local/share/ArchiveTV/log.txt`.

Made by @0kCyb0rg - okcyborg.com. Font: m5x7 by Daniel Linssen. Videos: Internet Archive.
