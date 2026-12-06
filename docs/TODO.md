# RomM client: later

- **Activity in RomM** (`POST /api/activity/heartbeat` with `rom_id` and
  `device_id`, `DELETE` at the end): RomM shows which game is being played on
  the Miyoo. Needs a hook in Onion's game launch, not only in this app, and
  the WiFi up while playing. Left out for now: battery life comes first,
  the console is mostly played on the go without a network. If done, only
  when WiFi is already connected, never turning it on for this.
- Install requests carry `file_ids` (a part of a game): the whole game is
  downloaded for now.
- Save states (`/api/states`): not part of RomM's sync negotiation, and
  tied to the core version. Only in-game saves (.srm) are synced.
- Saves of standalone emulators (Drastic for NDS, ...): only RetroArch's.
- Play sessions: `POST /api/sync/sessions/{id}/complete` takes
  `play_sessions`, from Onion's play time records.
