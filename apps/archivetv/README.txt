ARCHIVETV for the Miyoo Mini family - Onion OS
Browse Internet Archive videos, watch them while they download, keep them on the card.

DEVICES (one build for all of them)
  Miyoo Mini v1-v3, Mini Plus   640x480
  Miyoo Mini v4, Mini Flip      752x560 (uses the full screen thanks to the "full_resolution" file)
  Wi-Fi models (Mini Plus, Mini Flip) can browse and download.
  Models without Wi-Fi play videos you copy into App/ArchiveTV/videos from a computer.
  If the picture is upside down on your model, set ROTATE=0 in launch.sh.

INSTALL
  Copy the App folder from this package to the root of the SD card (merge folders).
  It ends up as /mnt/SDCARD/App/ArchiveTV.

HOME TABS (L1 / R1 to switch)
  (gear)  - Settings: music, menu sounds, scanlines, theme, About
  Search  - search videos or collections; recent searches are kept
  Guide   - hand-picked collections by category (edit guide.txt)
  Saved   - your bookmarks: shows, collections and searches (Y anywhere saves)
  Lists   - your playlists
  Files   - the download queue, paused downloads, then the videos on your card

ANYWHERE
  D-pad move   LEFT/RIGHT page   A open / menu   B back   Y save   SELECT change theme
  X twice      delete / remove (asks for a second press)
  START        do it now: play a video, run a search, open a saved show
  Themes: Night, Cute, Game Boy, Plain.  Footer "DL 45%" = a download in progress.

INSIDE A COLLECTION
  X cycles the order: most popular / newest / A to Z.
  Rows marked "coll." are collections inside the collection.

A VIDEO (press A on a file)
  Watch now            starts playing after a few MB, keeps downloading as you watch
  Add to download queue  downloads in the background while you browse (Files tab)
  Add to playlist...   pick a playlist or make a new one
  Green = recommended (480p or lower MP4). Yellow = HD, may stutter.

DOWNLOADS
  Downloads use Onion's curl, so a dropped Wi-Fi connection resumes where it stopped.
  Stopped or failed downloads stay in Files as "paused": A > Resume download, or Delete.

PLAYLISTS
  A plays from that video on, with "Up next" between videos (B stops).
  Y queues every video in the list for download.

PLAYING
  A / START pause        LEFT/RIGHT -/+10 s     L1/R1 or DOWN/UP -/+1 min
  L2/R2 -/+5 min         SELECT start over       Y show/hide time bar
  X screen off/on        B / MENU stop          It remembers where you stopped.

FILES
  videos/       downloaded videos       playlists/   one .txt per playlist
  channels.txt  your saved things       guide.txt    the Guide tab
  queue.txt     the download queue      settings.txt theme and last tab
  overlays/     screen effects (made from Onion's RetroArch overlays)
  music/        menu music (raw 44.1 kHz stereo + loop points)
  sfx/          menu sounds
  log.txt       what happened (send this when something breaks)

HOW IT WORKS
  archivetv - the app (SDL 1.2 + the FFmpeg 2.4 libraries in libs/)
  relay     - small local HTTPS proxy; the bundled FFmpeg has no TLS
  src/      - source; src/build.sh cross-compiles with clang + lld (no SDK needed)

CREDITS
  Made by @0kCyb0rg - okcyborg.com
  Music: "Select a Level" by @0kCyb0rg (music/music.raw loops from 1:13 to 2:27)
  Font: m5x7 by Daniel Linssen (managore.itch.io/m5x7)
  Scanlines: from Onion OS's RetroArch overlays
  Videos: Internet Archive - please donate at archive.org/donate
