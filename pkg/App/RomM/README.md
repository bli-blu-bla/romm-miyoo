# RomM for RedOnion

Browse your [RomM](https://github.com/rommapp/romm) server on the Miyoo Mini
Plus with covers and descriptions, search for games, and download them
straight into `Roms/`, upload the games only on the Miyoo to RomM, and keep
your in-game saves the same as RomM's. Needs WiFi.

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

## Uploading games to RomM

Press **SELECT** on a platform (or in its game list): the games in its
folder on the Miyoo that RomM does not have are listed (compared by file
name). **A** uploads the selected one, **X** all of them. Before a game is
uploaded, RomM is asked whether it has the same file under another name
(MD5, for files up to 64 MB); then it is not uploaded again.

After the upload the app asks RomM to scan the platform, and the games show
up in RomM a moment later. If RomM does not allow it, scan the platform in
RomM's web page.

- Your RomM user must be allowed to edit the library (upload games), and
  starting the scan needs the right to run tasks. A device paired with an
  older version of this app may not do either: pair it again.
- Only single files: a game in a folder (multi-disc) is shown but not
  uploaded.
- Platforms RomM has no games of yet are listed too (shown with 0), to
  upload to; **A** on one opens its games on the Miyoo to upload.
- A Roms folder with games whose platform RomM does not have is listed as
  **new**: **A** creates the platform in RomM (its folder in RomM's library)
  and opens its games to upload. This needs the right to edit platforms:
  a device paired before 0.1.2 must be paired again.

The list of platforms: Settings > **Platforms without games here** leaves
out the platforms whose Roms folder on the Miyoo has no games (Onion makes
an empty folder for most consoles) or shows them (the default, to download
from them or upload to them). Platforms with games on the Miyoo are always
listed.
Each platform has the console icon of Onion's menu next to it (the icon
pack chosen in Onion, from `Emu/<console>/config.json`; for a console not
active in Onion, from its Package Manager's copy). The side panel notes a
console that is not active: Onion lists its games once it is turned on in
the Package Manager.

## Saves

Off by default: choose it in **Settings > Sync saves** (A switches
Off > At start > Manual). The in-game saves of your games (RetroArch's `.srm`
files in `Saves/CurrentProfile/saves/<core>/`) are then synced with RomM:

- **At start**: each time the app opens, and with **Sync saves** in the list (A).
- **Manual**: only with **Sync saves** in the list (A).
- **Off**: saves are not touched at all.

Only while the app is open: nothing runs in the background.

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
|            | SELECT       | games only on the Miyoo (upload)            |
| platforms  | SELECT       | games only on the Miyoo (upload)            |
| only on the Miyoo | A     | upload                                      |
|            | X            | upload all                                  |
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

## Updating the app

Settings > **Update app** (the version is shown next to it) asks GitHub for
the latest release. When there is a newer one, it says which and asks
first; then it downloads it, checks it and puts the new files in place. The
app starts again by itself. `romm.cfg`, `platforms.cfg`, the cache and the
saves stay. Needs WiFi; nothing is checked unless you choose it.

If it fails, the app is left as it was. You can always install a release by
hand: unzip its `RomM.zip` onto the SD card.

## Files

- `romm.cfg`: settings (server, token or login, `insecure=1` for a
  self-signed HTTPS certificate, `save_sync=1` save sync at start,
  `save_sync=2` by hand only, `0` off, `hide_platforms=1` platforms without
  games here left out)
- `platforms.cfg`: folders chosen for platforms
- `games.cfg`: which game in RomM each game on the SD card is (for saves)
- `save-backup/`: saves and resume points replaced by a sync
- `cache/`: covers already downloaded, and `names-<platform>.txt`: the games
  RomM has for a platform, so that the "only on the Miyoo" list asks RomM
  only for what changed since (Settings > Clear cache)
- `cache.json`: RomM's answers kept between starts, for this server and user:
  the platforms and whether games can be sent to devices (a day each), and
  that this device's abilities were declared. Settings > Clear cache empties
  it; a changed setting asks RomM again.
- `update.zip`, `update.new/`: an update while it is installed (removed after)
- `log.txt`: messages of the last run
