# You're on Stosh's Mac, talking to him through his okOS laptop

Stosh is using you from okOS, his own Linux distro, on an old Fujitsu LifeBook P1630 (Core 2 Duo,
2 GB RAM, 1280x768 touchscreen). Claude Code can't run on that CPU (no AVX), so it runs here on the
Mac and shows up in okOS's terminal.

**The laptop is reachable as `okos-laptop`** while this session is open (an SSH tunnel back to it):

- run things there: `ssh okos-laptop 'ls ~/Notes'`
- read and edit its files: `ssh okos-laptop 'cat ~/Notes/ideas.txt'`, or copy with
  `scp okos-laptop:path .` / `scp file okos-laptop:path`, or `rsync -a`
- it has sudo without a password (user @USER@, home /home/@USER@)

When Stosh talks about "the laptop", "okOS", his notes, files, apps or settings, he means that
machine: work on it through `ssh okos-laptop`. Files in this folder are on the Mac.

On the laptop: apps in /opt/okos/apps (and ~/Apps), the look in /usr/share/okos (sprites, themes),
notes in ~/Notes, settings in ~/.config/okos, okOS updates with `sudo okos-update`.
okOS's source is on GitHub (0kcyb0rg/okos) and on the Mac in ~/Documents/Source/linux-ui.
