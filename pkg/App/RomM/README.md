# RomM for RedOnion

Browse your [RomM](https://github.com/rommapp/romm) server on the Miyoo Mini
Plus with covers and descriptions, search for games, and download them
straight into `Roms/`, and keep your in-game saves the same as RomM's.
Needs WiFi.

## First start

1. Open **Apps > RomM**. The settings page opens.
2. **Server address**: the address of your RomM, as in the browser, for
   example `http://192.168.1.10:8080`.
3. **Pair this device**: the Miyoo shows a page of your RomM and a code.
   Open the page in a browser where you are signed in to RomM, enter the
   code and confirm. The Miyoo is then a device in RomM ("Miyoo Mini Plus").
   Or enter **Username** and **Password** instead (stored in `romm.cfg`);
   the Miyoo then registers itself as a device.
4. **Test connection** checks both. Press B to see your platforms.

## Sending games from RomM

In RomM's web page, choose a game and install it on the Miyoo. While the
RomM app is open on the Miyoo, it asks RomM for such games when it starts
and then every 30 seconds, downloads them, and tells RomM how it went
(installed, already there, or failed with the reason). Games sent while the
app is closed wait on the server until it is opened again.

The panel beside "Search all games..." shows the state: *Ready for games*,
*Server not reached* (asked again later, less often, without messages),
*Sending is off* (enable installing on devices in RomM), or *Not paired*.

Sending must be enabled on the server (RomM's device install setting).

## Saves

The in-game saves of your games (RetroArch's `.srm` files in
`Saves/CurrentProfile/saves/<core>/`) are synced with RomM each time the app
opens, and with **Sync saves** in the list (A). Only while the app is open:
nothing runs in the background.

- A save that changed on the Miyoo is sent to RomM; one that changed in
  RomM (played elsewhere) is taken from it. RomM keeps them in its
  `autosave` slot, with the core as the emulator.
- Changed on both sides: you choose, **A** keeps the Miyoo's, **Y** takes
  RomM's, **B** leaves both (asked again at the next sync).
- A save taken from RomM goes into the folder of the core Onion starts the
  game with (its own core in the game's options, else the console's). The
  game's resume point (its auto save state) is put aside, otherwise it would
  bring the old save back when the game starts.
- Nothing is deleted: every replaced save and resume point is moved to
  `App/RomM/save-backup/<core>/` with the date.
- A save is matched to its game by name (the save is named after the game
  file, as in RomM). A game named otherwise on the card is found by its
  contents (MD5 of the file, for files up to 64 MB, if RomM has computed
  its hashes). Games in a folder (multi-disc) are only found by name.
  Saves of games RomM does not have are left alone.
- Which file is which game in RomM is kept in `App/RomM/games.cfg`, for one
  server: after changing the server address it is learnt again.
- Save states are not synced, only the in-game saves.

Pairing must allow writing saves: a device paired with an older version of
this app is refused, so pair it again (Settings > Pair this device).
**Settings > Sync saves when opened** turns the sync on start off.

## Buttons

| Where      | Button       | Does                                        |
|------------|--------------|---------------------------------------------|
| everywhere | D-pad        | move (left/right: a page)                   |
|            | L1 / R1      | a page up / down                            |
|            | Y            | search (in a platform: only its games)      |
|            | START        | settings                                    |
|            | MENU         | exit                                        |
| games      | A            | details                                     |
|            | X            | download                                    |
| details    | A            | download                                    |
|            | up / down    | scroll the description                      |
|            | left / right | previous / next game                        |
| keyboard   | A / B / Y    | type / delete / space                       |
|            | SELECT       | capitals and symbols                        |
|            | START        | done                                        |

## Where games go

Each RomM platform goes to its Onion folder (`gba` to `Roms/GBA`, `snes`
to `Roms/SFC`, `psx` to `Roms/PS`, ...). For a platform without a known
folder you choose one at its first download; the choice is kept in
`platforms.cfg` (`slug=FOLDER`, one per line), which you can also edit.

A game made of several files (multi-disc games, for example) comes as a zip
from RomM and is unpacked into a folder with the game's name.

The game list of the console is refreshed after a download, and the cover is
saved as its box art in `Roms/<folder>/Imgs` (Settings > Save covers to Imgs).

## Files

- `romm.cfg`: settings (server, token or login, `insecure=1` for a
  self-signed HTTPS certificate)
- `platforms.cfg`: folders chosen for platforms
- `games.cfg`: which game in RomM each game on the SD card is (for saves)
- `save-backup/`: saves and resume points replaced by a sync
- `cache/`: covers already downloaded (Settings > Clear cover cache)
- `log.txt`: messages of the last run
