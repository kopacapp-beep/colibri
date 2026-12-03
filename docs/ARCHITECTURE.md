# Architecture

## Layers

```
main.cpp                  DPI v2, GDI+, COM, theme, sign-in gate, message loop
  login.cpp               sign-in, create-account and reset cards
    auth.cpp              accounts, PBKDF2, sealed store, throttle, session
    oauth.cpp             Google and Microsoft: browser, loopback, PKCE
    account_dialog.cpp    change password, remove account
main_window.cpp           the console: navigation, six pages, jobs, idle lock
  ui.cpp                  CustomControl, the theme, painting tools, app icon
  a11y.cpp                UI Automation provider for every control
  core.cpp                strings, paths, files, processes, HTTP, settings, jobs
  colibri.cpp             the `coli` boundary: catalog, serve, logs, downloads
  library.cpp             the model folders on this disk
  placement.cpp           this machine's memory, and what a model fits in
  subagent.cpp            a named worker: plan, registry, transcripts, a turn
  json.cpp                the reader for `--json` output
tests/regression.cpp      every decision above, asserted without a window
```

The window never talks to colibri directly: it calls `colibri.cpp`, which owns
the process and HTTP shapes, so the pages only display what a module returned.
The sign-in modules know nothing about `MainWindow`, and `account_dialog.cpp`
knows only about `auth.cpp`.

## Pages

`Page` in `main_window.h` fixes the order: Dashboard, Models, Catalog, Server,
Agents, Settings. `SetPage` shows and lays out the controls of the current page
and hides the rest; `Paint` draws the page's text. A page's controls are built
once in `BuildControls` and reused, never recreated on navigation.

## The sign-in gate

`wWinMain` runs `RunLogin` before any console window exists. A successful
sign-in yields an `Account` (local, Google or Microsoft) that becomes the
window's account line and the author of everything the session does. Signing out
in Settings closes the console and returns to the sign-in card, which is why the
message loop sits in a `for (;;)` around the window.

`login.cpp` draws its own card. The provider round trip blocks on a browser, so
it runs on a worker: the worker holds the provider state, posts
`WM_PROVIDERDONE` (`WM_APP + 60`) and the card reads the answer on the UI
thread. Closing the card sets a cancel flag the loopback listener polls, so a
dismissed sign-in leaves no thread behind.

## The engine boundary

`Settings::ColiPath()` names the launcher inside the colibri checkout. Every
action is a process or a request, never a linked call:

| Action | Shape |
| --- | --- |
| catalog, status, doctor | `coli setup --list --json`, `coli status --json`, `coli doctor` |
| start / stop | `coli serve --model <path> --port <n> [--gpu]`, then poll `/health`; `coli stop` |
| download, import | `coli setup --model <id> --yes --no-start`, `coli import <file> --out <dir>` |
| gateway | HTTP on `127.0.0.1`: `/health`, `/v1/models`, `/v1/chat/completions` |
| agents | `colibri-main/ui/agents.py` reports what is installed and launches it |

The console writes the engine's log itself (`LogPath`) because `coli logs` only
knows a server started outside the window. Each start prepends a header line
(`ServeLogStartLine`) so a line in the file can be traced to the run it belongs
to; the file is appended to across runs.

## Jobs and threads

The UI is single-threaded apartment. Work that can block is a job:

- `StartJob` runs `fn(Job&)` on a worker and posts `WM_KOPAC_JOB` (`WM_APP + 21`)
  when it is done. The job's mutex-guarded mailbox (`title`, `message`,
  `progress`, `ok`, `cancel`) is the only thing the worker and the window share.
- `JobQueue` serialises requests: the engine runs one job at a time, but a
  queue means a second click waits instead of being refused, and the strip says
  what is waiting.
- `DownloadSet` is the exception to one job at a time. `coli setup --no-start`
  never starts the engine, so up to `kParallel` (3) downloads run at once, each
  with its own `Job` and its own cancel flag; the rest wait for a slot and start
  in arrival order, and a finished or cancelled one hands its slot on. Each row's
  progress is the size of the folder that download writes into, not
  `install-state.json`, which is one file per machine. A worker keeps the set
  alive through a `shared_ptr` and posts `WM_KOPAC_DOWNLOAD` (`WM_APP + 22`).
- A periodic refresh runs a probe and a library scan on its own worker, writes
  `MainWindow::Work` and posts `WM_KOPAC_REFRESHED` (`WM_APP + 33`). A catalog
  read posts `WM_KOPAC_CATALOG` (`WM_APP + 32`).
- A sub-agent turn holds `MainWindow::SubTurn` and posts `WM_KOPAC_SUBTURN`
  (`WM_APP + 34`) with the turns it recorded.

A worker never touches an `HWND` or a `MainWindow` member. Every mailbox carries
a `closing` flag or a `shared_ptr`, so a reply that arrives after the window is
gone finds nobody to tell instead of a dangling window.

## Data on disk

`%LOCALAPPDATA%\KOPAC colibry\` holds everything the console remembers about
this Windows account:

| File | Holds | Protected by |
| --- | --- | --- |
| `settings.ini` | python, colibri root, library folders, port, serve flags, placement | plain text, by design |
| `accounts.txt` | `kind\|address\|salt\|hash\|created\|last` | DPAPI blob + owner-only ACL |
| `attempts.txt` | failures per address and the wait they earned | plain text; deleting it is the documented way out |
| `remembered.txt` | addresses of *Remember me* accounts, newest first, at most 8 | owner-only ACL; no password |
| `session.dat` | the account and the moment the kept session ends | DPAPI blob |
| `subagents.txt` | one line per sub-agent | plain text |
| `subagents\<id>.log` | that agent's last 40 turns | plain text |

Passwords live only as PBKDF2-HMAC-SHA256 (210 000 iterations, 16-byte salt) in
`accounts.txt`, and a remembered password only in Windows Credential Manager,
under `KOPAC colibry/Account/<address>`. OAuth client registrations are in
Credential Manager too (`KOPAC colibry/GoogleOAuth`, `KOPAC colibry/MicrosoftOAuth`),
never in a file, a log or the repository.

`ResetAppData` removes the files above — settings, remembered sign-in, session
and account store — and nothing else: library folders and the models in them are
not app data.

## Invariants

- The console is reachable only through a successful sign-in.
- One job runs at a time; the queue preserves arrival order.
- No worker thread touches a window or a window member.
- `settings.ini` is written when a setting changes, never on the way out of a
  reset (`m_resetting`), so a reset is not undone by the close that follows it.
- A model delete is a rename into `<root>\.kopac-trash`, never an erase, until
  the window is gone.
- The version in `VERSION`, `version.h` and `app.rc` is one number; `verify`
  compares the first two.
