# Changelog

All notable changes are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.4.1] - 2026-12-03

### Fixed

- The launcher, colibri folder and port typed on Settings are no longer lost when the
  page is left or the window is closed. They are read into the settings and written
  out on either, like the GPU and idle-lock switches, instead of waiting for **Save**.
- **Save** reads *Save changes* (in the accent colour) for as long as one of those three
  fields differs from what is stored, so a pending edit is visible from across the page.
- A port outside 1-65535 now puts the kept port back in the field with the reason in the
  line below, so the page and `settings.ini` cannot disagree about which one is in use.

## [1.4.0] - 2026-12-03

### Added

- Ctrl+A selects everything in a text field and Ctrl+C copies the selection (or the
  whole value when nothing is selected), so a prefilled path no longer has to be
  cleared with Home and Delete. A selection is replaced by typing, paste or Backspace
  and collapses with the arrow keys.
- A path a list row or a text field had to ellipsize is shown in full as a tooltip.
  A password field never gets one.

### Changed

- A button that acts on the selected row is disabled while there is no such row -
  Move, Use, Delete, Reveal and Check on Models, Download on Catalog, Remove and Doctor
  on Settings, Launch on Agents and the sub-agent buttons - instead of accepting the
  press and writing "select a model first" in the line at the bottom. Tab skips a
  disabled button.
- Questions are asked with the console's own card instead of a stock Yes/No message
  box: Delete, Remove, Repair, Download, Import, Reset, Quit and the sub-agent delete
  all use it, the button that goes ahead is named after the action ("Delete model",
  "Quit"), the destructive ones are painted in the danger colour, and Cancel is where
  the keyboard starts.

## [1.3.2] - 2026-12-03

### Fixed

- **Delete** on the Agents page asks before it deletes a sub-agent. The button
  sits beside **New agent** and used to remove the agent and its transcript at
  once, with no question and no undo; the prompt now names the agent and how many
  turns it holds, says the transcript goes with it, and defaults to *No*.

## [1.3.1] - 2026-12-03

### Fixed

- The console opens inside the screen's work area. At 150% scaling it asked for
  1185 points of height, more than a 1080p work area has, and its minimum of
  980x640 at that scale did not fit a 1366x768 screen at all, which put the footer
  - the version link and the update check - under the taskbar. A first window is
  now the design size clamped to the work area and centred on it, a saved
  placement is pulled back onto the screen it lands on, and the minimum stays the
  design 980x640 capped to the work area, so the footer is reachable on a small
  laptop as well.

## [1.3.0] - 2026-12-03

### Added

- Downloads run side by side. Up to three models are fetched at once, each with
  its own bar and its own **Cancel** on the job strip, instead of one download
  waiting for the previous one to finish. A fourth click waits for a slot and
  starts by itself, clicking a model that is already on its way is refused rather
  than started twice, a repair takes a row of its own, and the strip says
  `and N more` when more are in flight than it has rows.

### Changed

- A download's progress is measured on the folder it writes into, against the
  catalog's size estimate, instead of the engine's `install-state.json`: that
  file is one per machine, so it could only ever describe one download at a time.

## [1.2.0] - 2026-12-01

### Changed

- The idle lock is off by default. The console no longer covers itself with a
  password card when it is left alone, so a long job stays visible; *Lock the
  console when idle* on Settings turns it on for this PC (`idlelock=1` in
  `settings.ini`). `KOPAC_IDLE_LOCK` still overrides the timeout, and is now also
  the way the UI check turns the lock on without touching the setting.

## [1.1.0] - 2026-11-29

### Added

- *Remember me on this PC* on the sign-in card. The address is kept in
  `%LOCALAPPDATA%\KOPAC colibry\remembered.txt` (most recently used first, at
  most eight) and the password in Windows Credential Manager under
  `KOPAC colibry/Account/<address>`, encrypted for the Windows account that
  saved it. Neither the file nor the store holds a readable password.
- The sign-in card offers the remembered addresses, fills the saved password of
  the most recent one, and signs it in with one Enter press. Choosing another
  address fills its password too. Clearing the box and signing in forgets the
  account, and a remembered address whose account is gone drops off the list.
- *Sign in with Microsoft*, beside Google. It follows Notepad's own gate:
  Microsoft's v2.0 `consumers` endpoint in the system browser, so the account is
  a personal Microsoft account and its address becomes the account name. The
  desktop client is public, so no secret is compiled in, stored or sent, and no
  token is kept after the sign-in.
- *Sign-in setup...* holds both clients in one card: Google's Desktop app ID and
  secret, and the Microsoft Application (client) ID from an Azure app
  registration with the *Mobile and desktop applications* platform. Each is
  saved on its own, in Windows Credential Manager, and saving the client that
  opened the card continues straight into its sign-in.

### Changed

- Microsoft accounts are recorded as their own kind
  (`microsoft|<address>|<first sign-in>|<last sign-in>`), so a Google address and
  a Microsoft address never overwrite each other. The sidebar and the Settings
  account card name the provider instead of assuming Google.
- Removing an account forgets its saved sign-in, and changing a password
  refreshes the password held for it.
- The single remembered address of 1.0.0 (`remember.dat`) is migrated into
  `remembered.txt` once, on first start, and then removed.
- The sign-in window is taller (694 px) to hold the second provider button, the
  remember box and the setup link without crowding.

## [1.0.0] - 2026-11-26

### Added

- The console: one native window that lists the models on this machine, adds,
  moves, links, deletes and downloads them, starts and stops the engine,
  switches the model it serves, and launches a coding agent already pointed at
  the gateway.
- Local accounts behind a sign-in gate: an email address and a password kept on
  this PC, stored as PBKDF2-HMAC-SHA256 hashes (210 000 iterations, per-account
  salt) in a DPAPI-sealed `accounts.txt` with an owner-only ACL.
- Failure throttling per address that survives a restart, one sentence for a
  missing address and a wrong password alike, and a sign-in that survives an
  idle lock.
- The model library, the catalog, the server page with its log, the agents page,
  sub-agents and their transcripts, and the settings page with export/import.
- A per-user installer (`dist\`) and the window checks under `tools\`.
