# KOPAC colibry — native Win32 console for colibri

A single native Windows window that drives [colibri](https://github.com/JustVugg/colibri): it lists the
models on this machine, adds, moves, links, deletes and downloads them, starts and
stops the engine, switches the model it serves, and launches a coding agent already
pointed at the gateway.

The GUI is a front end, not a second engine: every action shells out to `coli`
(`colibri-main/c/coli`) or to the agent launcher in `colibri-main/ui/agents.py`,
and reads their `--json` output. Nothing about model loading lives here.

Written in raw Win32 + GDI+ (no Qt, no .NET, no runtime dependencies beyond the
system DLLs) and built with the KOPAC desktop conventions: one `CustomControl`
base class with a static `WndProc`, `PAINT_BEGIN`/`PAINT_END` double-buffered
painting, `S(x)`/`SF(x)` DPI scaling, the shared palette and drawing tools
(`RR`, `Ln`, `DT`, `DTC`, `Fit`, `DrawFocusRing`).

## Screenshots

The windows as they ship, in the dark theme this PC runs.

### Sign in

<img src="docs/screenshots/login.png" alt="Sign in window" width="430">

The console stays closed until an account signs in: a local account (an email and
a password kept on this PC, PBKDF2-HMAC-SHA256 in a sealed store) or Google /
Microsoft through the browser. **Keep me signed in on this PC** puts the
password in Credential Manager, never in a file.

### Dashboard

<img src="docs/screenshots/dashboard.png" alt="Dashboard page" width="880">

Engine state, the model being served, how many models the library holds and how
much disk they use, quick actions to start the engine, open the chat UI, open the
models folder or go to the catalog — and an activity line naming what the console
last did.

### Models

<img src="docs/screenshots/models.png" alt="Models page" width="880">

Every model in the library folders: family, path and size, with **in use** on the
one the engine is serving. The buttons add a folder, move or link a model in,
move, delete or reveal it, and choose which model the engine serves.

### Catalog

<img src="docs/screenshots/catalog.png" alt="Catalog page" width="880">

`coli setup --list` for this machine: each model that fits the RAM, with its size,
an estimated speed and a **recommended** or **fits** pill. The filter narrows by
name, id or family; **Download** fetches the selected model into the folder named
at the bottom of the page.

### Server

<img src="docs/screenshots/server.png" alt="Server page" width="880">

The gateway: the model picker, the port, the GPU switch, Start / Stop and Chat UI.
While it runs the bar names the address and the OpenAI base URL, and the engine
log below is read live, filterable and copyable.

### Agents

<img src="docs/screenshots/agents.png" alt="Agents page" width="880">

On the left, the coding agents installed on this machine, as colibri's
`agents.py` reports them (ready, or **cannot connect yet**). On the right, the
sub-agents planned against the running model — model, device, capabilities and
state — with their transcript, an assignment box and a **Launch** button that
opens the agent pointed at the gateway.

### Settings

<img src="docs/screenshots/settings.png" alt="Settings page" width="880">

The account (change password, sign out, remove from this PC), the python
launcher, the colibri folder and the default port, the library folders new
downloads go into, and `Doctor`, which checks a model's files without loading it.

## Working on this tree

Build `Release|x64` and `Debug|x64` with `msbuild KOPAC-colibry-gui.sln`, as
described under [Build](#build).

Module map, threads and data on disk:
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). What changed per release:
[CHANGELOG.md](CHANGELOG.md).

## Brand and sign-in

The window is dressed in the KOPAC PAD brand: the faceted K mark (embedded from
`res/kopac-colibry.ico`, so the taskbar and Alt+Tab show it), the Sky accent
`#38BDF8`, the near-black surfaces and the neutral text ramp from the reference
`Theme/Theme.cpp`. The console title is **KOPAC colibry**;
`res/kopac-badge.bmp` and `res/kopac-logo.png` are copied from the same brand for
future about/print use.

The console opens only behind `login.exe`'s window, `login.cpp`:

- **Local accounts.** An account is an email address and a password kept on this
  PC. The password is never stored: `accounts.txt` holds PBKDF2-HMAC-SHA256
  hashes (210 000 iterations, 16-byte random salt per account) under
  `%LOCALAPPDATA%\KOPAC colibry`, written only by `auth.cpp` through CNG - and the
  file itself is a DPAPI blob with an owner-only ACL, so it is not text anyone can
  read or edit (see [What the account store protects](#what-the-account-store-protects)).
- **Email, the way modern apps treat it.** Addresses are trimmed, folded to lower
  case and stored in one canonical form, so `Ada@Example.com` and
  `ada@example.com` cannot become two accounts. Before anything is written the
  address is checked label by label (one `@`, a 64-character name part, no
  leading, trailing or doubled dots, DNS-legal labels and a real-looking suffix),
  throwaway providers are refused, and a common typo (`gmial.com`, `hotmail.co`)
  turns into a **“Did you mean …?”** link under the field that fixes it in one
  click.
- **Passwords fit for a local store.** At least 10 characters (128 at most), not
  the address itself, and not one of the passwords everyone tries first. The card
  paints a four-bar strength meter as you type, warns when Caps Lock is on, asks
  for the password twice at sign-up and marks the mismatched field, and shows
  bullets with a Show/Hide toggle. Enter submits from any field.
- **Errors beside the field, not at the bottom.** Each message sits under the
  input that caused it and turns that border red; the schedule follows the
  card, so the eye never hunts for the sentence.
- **Brute force is throttled, and the clock survives a restart.** `attempts.txt`
  counts failures per address: the first four are free, the fifth earns 30 s, then
  the wait doubles per failure up to 15 minutes. While the wait runs even the
  right password is refused, and removing `attempts.txt` is the documented way out.
- **No account oracle.** A missing address and a wrong password give one sentence
  ("That email and password do not match"), and a missing address still costs a
  full PBKDF2 derivation, so timing says nothing either.
- **The buttons say what they are doing.** The primary label becomes "Signing
  in…" while the key is derived and refuses a second press, so a slow Debug build
  cannot queue two attempts.
- **Forgot password is honest.** Local accounts have no email reset: the card says
  so, removes the account from this PC (models, folders and settings stay), then
  drops you into Create with the address filled in. That removal is a delete without
  proof on purpose - it is the same authority as deleting `accounts.txt` by hand -
  and it refuses when the store will not open, rather than wiping a file it could not
  read.
- **The account can be managed after signing in.** Settings carries an ACCOUNT
  card: change the password (current one required, new one validated), sign out
  (which returns to this window instead of quitting), and remove the account from
  this PC (password required, provider accounts only need the confirmation).
- **Remember me keeps local accounts on this PC.** With the toggle on, a local sign-in
  writes the address to `remembered.txt` (most recently used first, at most eight) and the
  password to Windows Credential Manager under `KOPAC colibry/Account/<address>`, sealed
  for this Windows user - never to a file. The next launch fills the card in: the newest
  address with its saved password, the toggle on, and the caret on **Sign in**, so a
  return visit is one Enter. Typing another remembered address fills that account's
  password too. An unchecked box forgets the account, a password change stores the new one
  (so the card never offers one that has stopped working), and removing the account takes
  its saved password with it. A provider account has no local password, so it is not
  listed.
- **Keep me signed in is the default, and it keeps the session.** Signing in (or signing
  up) with it writes `session.dat` beside the store: DPAPI-sealed for this Windows user, it
  holds the address and a fingerprint of the account record, never the password. The console
  then opens straight on that account - no card - until **Sign out**, which deletes the file
  (the address stays, so it comes back filled in). The fingerprint is over the record's own
  fields, so changing the password and removing the account each make the session stale on
  purpose: a password change refreshes it while you are still signed in, and a removal takes
  it with the account. Reset this app deletes it too, with the rest of what this PC keeps.
  Unticking the toggle signs in without one, and signs out anything already kept.
- **The console does not lock itself unless you ask it to.** The idle lock is off
  by default, so a long job left running — or a person who walks away — comes back
  to the page they left. *Lock the console when idle*, on Settings, turns it on for
  this PC. Five minutes without a click or a key in the window — and immediately
  when it is minimised — then covers the page with a centred card that asks for the
  password again. Nothing is rebuilt: the page, its selection, the activity feed and
  a running job all stay as they were, and the job keeps going behind the card (the
  card says so). A wrong password earns one red line and the same throttle as the
  sign-in card, Tab reaches Unlock, and Enter from the password field submits.
  Restoring a minimised window puts the caret straight back in the field. Provider
  accounts are not locked: there is no local password to ask for. `KOPAC_IDLE_LOCK`
  (seconds, 0 disables) overrides both the option and the timeout, which is how the
  UI check runs in seconds.
- **Sign in with Google or Microsoft** uses each provider's own mark and wording: the
  four-colour G on a white tile, or Microsoft's four squares. **Sign-in setup** holds one
  client per provider, each with its own Save so one can be set up without the other, and
  both live in Credential Manager rather than a file. Google wants a **Desktop app**
  client ID and the secret from the same client (Google Cloud console → APIs & Services →
  Credentials). Microsoft wants the Application (client) ID of an Azure app registration
  whose platform is *Mobile and desktop applications*: a desktop app is a public client,
  so there is no secret. Once a client is set, the installed-app flow runs: the system
  browser shows that provider's account chooser, the answer comes back to a one-shot
  `127.0.0.1` listener, and the code is redeemed over HTTPS with PKCE.
- **Microsoft sign-in accepts personal accounts only.** It runs on the v2.0 endpoint of
  the **consumers** tenant and checks the token's issuer, audience, address and the MSA
  tenant id, so a work account cannot slip through. The address is then recorded as a
  profile on this PC and becomes the identity the console shows.
- **The provider machinery is verified without the providers.** `KOPAC_OAUTH_AUTHORIZE`,
  `KOPAC_OAUTH_TOKEN`, `KOPAC_OAUTH_CLIENT_ID`, `KOPAC_OAUTH_CLIENT_SECRET` and
  `KOPAC_OAUTH_BROWSER_FILE` let a local OpenID provider stand in for Google, and
  `KOPAC_MSOAUTH_AUTHORIZE`, `KOPAC_MSOAUTH_TOKEN`, `KOPAC_MSOAUTH_CLIENT_ID`,
  `KOPAC_MSOAUTH_CLIENT_SECRET` and `KOPAC_MSOAUTH_BROWSER_FILE` do the same for
  Microsoft. They are honoured **only** when both endpoints are plain HTTP on
  `127.0.0.1`, so a stray environment variable cannot redirect a real sign-in. With them,
  `tools\oauth-check.ps1` drives Google's whole flow — PKCE challenge and verifier, the
  one-shot listener, the state check, the token exchange, the claim checks and the account
  record — and covers a completed sign-in, a mismatched state and a refused token. Both
  providers run through the same code flow, so only their endpoints, scopes and claim
  checks differ. What no stub can cover is a provider's own consent screen and its
  verification of the client, which still need a real registered client.

## What the account store protects

The gap between "it looks like a login" and "it is a login" is the local store, so:

- `accounts.txt` is sealed with DPAPI (`CryptProtectData`, entropy `KOPAC colibry
  accounts`) for the Windows user who created it. Another account on the same PC
  cannot read it, and a copy does not open on another PC or under another user.
  DPAPI also authenticates what it seals, so editing the file does not change a
  record: it makes the file unopenable, and the console then says the store could not
  be read and names the file to delete, instead of showing "no accounts" and letting
  someone create a fresh one over a store it failed to open. Sign-in, account
  creation and the reset path all refuse in that state.
- The file carries a DACL with one entry - the owner, full control - and inheritance
  removed, so SYSTEM, Administrators and whatever the folder would hand down are not
  on it. `remembered.txt` (the addresses offered for quick sign-in, never a password) is
  given the same ACL. The ACL is applied
  after every save; if that call fails, the seal still protects the contents and the
  file keeps whatever the folder hands down.
- A store written by a build before sealing is read as text once and rewritten sealed
  immediately, so upgrading closes the plain-text window without asking anyone to
  create accounts again.
- **What it does not do.** An administrator can take ownership and read the file; any
  process running as this Windows user can ask DPAPI to open it, or just delete it.
  The store gates the console, not the machine: whoever is already signed in as this
  user can read the account list, reset it, or start the engine without the console at
  all. The password is still only a PBKDF2 digest, so even a decrypted copy hands out
  no password. And the forgotten-password path deletes on the word of whoever is at
  the keyboard - deliberate, and stated on the card, because a local-only store has no
  honest recovery channel to offer instead.

## Pages

| Page | What it does |
| --- | --- |
| **Dashboard** | engine state, the model it serves, library size, free disk, quick actions, activity feed |
| **Models** | every model in the library folders: size, family, completeness, path, and where it would run (VRAM, RAM or disk) — and the actions below |
| **Catalog** | `coli setup --list`, i.e. what fits this machine: RAM band, speed estimate, recommended/fits pill, the folder new weights are downloaded into (chosen with **Where…**), and one-click download; several models download side by side |
| **Server** | model picker, port, GPU switch, Start / Stop / Chat UI, which models are being served and on which component, and the engine log with a filter and Copy |
| **Agents** | two columns: the coding agents `ui/agents.py` finds (pi, codex, claude, opencode, openclaw, hermes) — on the Windows PATH or in a WSL distribution, with whether each can be pointed at colibri, the folder one starts in, Launch — and the sub-agents made here from a sentence, with the model, device and connection the planner picks |
| **Settings** | python, colibri folder, default port, library folders, `coli doctor` output; Export/Import of the settings, and Reset this app |

### Agents

The list is not this window's own: it asks `colibri-main/ui/agents.py` for its `detect()`
answer and shows exactly that — which agents are installed, whether the machine keeps one
on the Windows PATH or inside a WSL distribution (or both), and whether the reference's
`launch()` can point it at colibri at all. "cannot connect yet" is the reference's own
limit, shown as its own chip, not a guess this side makes. Launch calls the same
`launch()`, so the two cannot drift apart.

The reference's rules come with it: an agent it cannot wire up is refused before anything
runs; a second window within two seconds is refused, because two clicks used to open two
agents; the working folder must exist; and the model handed over is the one the gateway
lists. The key the agent presents is the page's own field, optional, and kept in the
settings file so it does not have to be typed again; it is held to the reference's rule
(letters, digits, dot, hyphen and underscore, up to 200), and empty means the reference's
own default. While the reference has not answered yet the page says it is looking instead
of claiming there are none, and the count lives in the page's subtitle, the way the
reference keeps it in its card header. When the colibri folder or its python cannot answer, the page falls back to a PATH
scan of the same six, marked as Windows agents, so it still works while that folder is
being fixed — and says less, which is the honest way round.

### Where a model runs

The reference decides, per model, whether the weights fit the machine (`Assess` in
`ModelWeights/Catalog.cpp`: dense part in RAM, experts from the SSD, or not at all). The
console asks the same question before it starts anything, and answers it for every model in
the library:

- **the machine**, read with each scan: total and free RAM (`GlobalMemoryStatusEx`), the cpu
  and its core count, and the GPUs with their VRAM — `nvidia-smi --query-gpu=name,memory.total`
  first, and the active display adapters (name only, no VRAM) when there is no NVIDIA driver
  to ask. Free disk on the model's own volume.
- **the rule**, in this order: VRAM when the weights fit with 15 % kept back for the context
  and the KV cache; RAM when they fit in what is free; otherwise the model **streams from
  disk** — the dense part (a third) stays in RAM and the experts are read back from the SSD,
  which is what the reference's catalog calls a model that streams; and "too big" when even
  that does not fit. A folder whose size was never measured is not guessed into VRAM: it says
  the engine loads what is there.
- **the sentence**: `fits in 6.4 GB of the 8.6 GB of VRAM left on NVIDIA GeForce RTX 3060`,
  `streams the experts from disk: the 5.4 GB dense part stays in RAM`. It is built by the
  planner, not by the page, so a headless test can hold it to the numbers.

The pill on a model's row is that decision (`VRAM`, `RAM`, `disk`, `too big`) and the line
under the list spells it out for the selected model. The decision is recomputed with each
refresh, so a GPU that was just plugged in, memory another program took, or a model folder
that grew changes the answer.

**Several models at once.** One `coli serve` per model, each on its own port and each on the
component it fits: pressing **Start** for a model that is not the one already answering puts
it *beside* the running engine on the next free port (four ports from the one on the page are
watched) instead of replacing it. The first model follows the page's GPU switch; one served
beside it goes where the planner says, so a GPU model and a disk-streaming model can run
together. The Server page lists what is serving — `Serving 2 models: deepseek-v4-flash on
:8800 (VRAM) · qwen3-coder-30b on :8801 (disk)` — and **Stop** stops the port in the field,
so the second gateway can be stopped without touching the first. The configured port stays
the gateway agents and sub-agents talk to.

### Where a download goes

New weights do not have to land in the library's first folder. The Catalog page carries a
**Download to** field with a **Where…** button that picks a folder; the field can also be
typed into. The choice is saved as `download=` in `settings.ini` and travels with Export and
Import; when nothing was ever chosen the page uses the first library folder, so a console
nobody told anything behaves as it always did.

Two checks run before the download starts, and both are headless functions, not page code:

- **room** — `DownloadRoomFor` reads the free space on the volume the folder is on (its
  parent's volume when the folder does not exist yet, since the console makes it) and
  refuses with the sentence `not enough space in <folder>: 40.0 GB needed, 12.3 GB free`
  instead of failing halfway through;
- **the library** — `NeedsLibraryRoot` notices when the chosen folder is outside every
  library root, and the folder is added as one, because weights downloaded somewhere Models
  does not scan would sit on the disk and never show up. The comparison is on the path, so
  `C:\models2` is not treated as inside `C:\models`.

The line under the list says how much room is left on the destination's volume
(`278.2 GB free on C:`), and the confirm before a download names the folder again.

### Several downloads at once

A download used to wait behind whatever was already running, which on a fast line meant
watching one bar for an hour and forgetting the second model. `coli setup --no-start`
never starts the engine, so downloads do not have to take turns: `DownloadSet` in
`core.cpp` runs up to three at once, each with its own `Job` — its own message, its own
progress and its own **Cancel** on the job strip. A fourth click waits for a slot and
starts by itself; clicking a model that is already on its way is refused with a sentence
instead of starting it twice; a repair counts as a download, so it takes a row of its own.
The strip grows a row per download, keeps the footer link out of the way while it does, and
ends the last row with `and N more` when more are in flight than fit.

Each bar is measured on the folder that download writes into — its bytes against the
catalog's size estimate — because the engine's `install-state.json` is one file per machine
and two downloads sharing it would each show the other's numbers. `TestDownloadSet` holds
the set to it headlessly: three at a time, a refused second click, the queue behind a full
set, a cancel that leaves the others downloading, and a failed download that still reports
what it said.

### Sub-agents

The right-hand column is the harness' idea, brought over: a sentence becomes a worker.
`subagent.cpp` turns that sentence into a plan — which capabilities it asks for (coding,
reasoning, long context, vision, image, tools, chat), which model it runs on, which device,
and the connection it talks to — and the page shows the plan's own answer rather than
guessing:

- the model is the one the gateway is serving at that moment, so the agent starts on
  something that can answer now. With nothing served the page says `Serve <model> on the
  Server page before this sub-agent can start.` and creates nothing;
- a library with no complete model says that instead, so a half-downloaded file never
  becomes an agent;
- the device follows the Server page's GPU switch and the connection is the gateway's own
  `http://127.0.0.1:<port>`;
- an empty sentence is refused before any planning.

The registry is `%LOCALAPPDATA%\KOPAC colibry\subagents.txt`: a `kopac-subagents 1` header and
one `|`-separated line per agent (id, name, purpose, model path, model, device, state,
capabilities, created). A line without the fields is dropped and the rest of the file still
loads; a file with another header is not read at all, so a stray text file is never mistaken
for the registry; a bar inside a name is neutralised when it is written. **New agent** adds
the agent and saves, **Delete** removes it and saves, and the page's `SUB-AGENTS · N created`
caption counts them.

Selecting one shows the plan it was created from — `MODEL`, `DEVICE`, `CONNECTION`
(the gateway's `http://127.0.0.1:<port>`), `CAPABILITIES`, `STATE` and `PURPOSE` — and the
turns it has taken. **Assign task** sends the field as a task (`Task: …`, and it starts a
stopped agent again); **Message** sends it as a message that continues the conversation;
**Stop** leaves the agent down until the next task, and a turn already on its way is
dropped rather than shown. Both buttons post to the engine's own route,
`POST http://127.0.0.1:<port>/v1/chat/completions`, with the agent's model, a system
sentence built from its purpose, capabilities, model, device and endpoint, the
conversation so far, and `stream: false`; the answer is read back from
`choices[0].message.content` and kept with the agent, and a turn that fails (no gateway,
a non-200, an answer without a message) leaves the conversation exactly as it was and says
why. Each agent's turns are kept in a file of their own, `%LOCALAPPDATA%\KOPAC colibry\subagents\<id>.log`: a
`kopac-transcript 1` header and one `role|text` line per turn, a bar or a newline inside a turn
neutralised so one turn is always one line, and the last 40 turns kept so a long conversation
does not grow without limit. The file is written when a turn comes back and read back with the
registry when the page opens, so the pane shows the last conversation after a restart and the
next request carries it as context; deleting a sub-agent asks first - naming the agent and how
many turns it holds - and then deletes its file, so a new `sub-1` never inherits an old
conversation. The column's arithmetic lives in `layout.h` (`AgentsColumnLayout`), where the
headless tests check it at the size the page opens at and at the 980x640 minimum, and
`tools\agents-shot.ps1` with `tools\stub-gateway.py` photographs the page with a seeded
registry against a stand-in gateway, so the card and a real turn can be looked at without an
engine.

Model actions: **Library folder** (reveal in Explorer), **Move in** (copy a model
folder from outside into the library), **Link** (junction the model elsewhere into
the library), **Move** (move a model to another folder), **Use** (serve it),
**Delete** (only inside the library, with confirmation), **Reveal**, **Check**
(compare the files with what the download wrote). A model that fails the check puts a
**Repair** button in the footer beside the version; it asks `coli setup` for the model
again, which fetches only what is missing or the wrong size.

## Using it

- **Everything is keyboard reachable**: Tab / Shift+Tab walk the six sidebar
  pages first, then the controls of the current page, drawing a focus ring on
  whatever has focus; Enter or Space switches to the focused page, fires the
  focused button and takes the double-click action of a list, arrow keys move a
  list selection and a combo box, and a log - the engine's, the doctor's, a
  sub-agent's transcript - is a stop of its own that scrolls with the arrows,
  Page Up/Down, Home and End, Esc cancels the running job (or clears the error
  line), F5 refreshes. The window itself takes Tab (it starts with focus on the
  frame, not on a control) and hands the key to the page, so the order is entered
  without a click; the account actions at the end of the Settings page - Change
  password, Remove from this PC, Sign out - are ordinary tab stops too.
- **An action that needs a row says so by being disabled**: on Models, Catalog,
  Agents and Settings, a button that acts on the selected row - Move, Use, Delete,
  Reveal, Check, Download, Remove, Launch, and the sub-agent buttons - is greyed while
  there is no row to act on, and Tab skips it, instead of accepting the press and
  explaining in the line at the bottom of the window. A path a list row or a text field
  had to shorten is readable in full by resting the pointer on it (a tooltip), and a
  password field never gets one.
- **A question uses the console's own card**: Delete, Remove, Repair, Download, Import,
  Reset, Quit and a sub-agent delete open a small card in the same palette, where the
  button that goes ahead is named after what it does (`Delete model`, `Quit`) and
  Cancel, Esc or the close box all answer no.
- **The console remembers itself**: window position, size and maximized state, the
  page it was left on, the library roots, the launcher, the colibri folder, the port
  and the last model are kept in `settings.ini` and restored on the next start. The
  three fields on Settings are kept when the page is left and when the window closes,
  the same way the GPU and idle-lock switches save themselves, so a new python path or
  port is never typed and lost; **Save** reads *Save changes* for as long as one of
  them differs from what is stored, and a port outside 1-65535 puts the kept one back
  in the field with the reason in the line below. A placement is only kept when its
  title strip - the top of the frame, where the caption is - still lands on a monitor
  that exists: a window left behind by a display that has been unplugged is dropped
  instead of reopening where nothing can be grabbed, and it does not come back
  maximized either.
- **Light or dark follows Windows**: the palette is one struct with two tables, so the
  console reads Settings > Personalization > Colors at start and again whenever Windows
  announces the change (`WM_SETTINGCHANGE` with `ImmersiveColorSet`). Switching the
  system theme repaints the console, the sign-in card and the account dialog without a
  restart, frame included - the caption colour comes from the same table, so a light
  console never sits under a black title bar.
- **Start runs `coli serve`**: the console redirects that process into
  `%LOCALAPPDATA%\KOPAC colibry\logs\serve.log` and shows that file in ENGINE LOG — so
  what you read is what the engine printed. That file is appended to across runs, so every
  start writes a separator first — `===== 2026-11-27 14:02:31 | model qwen3-coder-30b-2 |
  port 8888 | gpu off =====` — and an older run's last complaint can never be read as the
  current one (the 4 MB roll keeps the separator at the top of the fresh file). A checkout with no compiled engine says
  `qwen36 engine is not built. Run: make -C c qwen36` - that message is colibri's own, and
  with no C toolchain on the machine the way out is the release archive rather than a build:
  unzip `colibri-<version>-windows-x86_64.zip` into the checkout so its `*.exe` and
  `shaders\` sit beside `c\coli` (the launcher looks for `<artifact>.exe` in `c\` first,
  then in `libexec\colibri\`), or run `py -3 c\coli setup`, which fetches that archive
  into `%LOCALAPPDATA%\colibri\runtime\` by itself. A port Windows has reserved
  (Hyper-V, Docker, WSL) is reported as that, not as a Python traceback. The file is
  appended to rather than overwritten and rolls over at 4 MB, so a restart does not
  throw the interesting part away; the box above ENGINE LOG narrows it to the lines
  that match (case does not matter) and **Copy** puts exactly what the screen shows on
  the clipboard.
- **A model remembers how it was served**: Start writes the port and the GPU switch
  under the model's name in `settings.ini`, and picking that model on the Server page
  puts them back, so the next visit does not have to guess which port it used.
- **A port somebody else holds is named**: Start on a port that is already listening
  says who has it - `port 18123 is held by python.exe (pid 30260), which is not this
  console's gateway: stop that program, or use another port` - instead of queueing a
  serve that dies on a bind error. A bind error that slips through anyway is translated
  the same way.
- **A folder the download never finished does not start.** Start reads the folder before
  it runs anything: a leftover `.part` file, or a manifest that says `complete: false`, and
  it refuses with the folder's own evidence - `qwen3-coder-30b cannot serve yet - the download
  stopped partway (model-00028.safetensors.part is still a .part file): Check on the Models
  page says what is short, and Repair fetches it`. Without that sentence the engine dies on
  the first shard it cannot read and `coli` reaches the window as `the engine exited`, which
  says nothing about what to do. The check is `IncompleteDownload` in `library.cpp`, so a
  headless test holds it to a `.part` file, an unfinished manifest and a finished folder.
- **Switching the model asks first**: pressing Use or Start on a different model
  while the engine serves another one offers to stop it and start the new one; on
  the same model it just tells you where it is already answering.
- **The catalog has a filter**: the box beside Reload narrows by name, id, family
  or summary — handy with a catalog of a dozen entries and growing.
- **Everything reflows with the window**: pages are laid out from the current
  client rect on every `WM_SIZE`, lists and the log take the height that is left,
  resized lists clamp their scroll so there is no stale offset, and row text is
  shortened to whatever the figure and the pill leave. The window refuses to shrink
  below 980×640 of client area (scaled by the current DPI, so the layout is the same
  at every resolution and a placement saved on a smaller display is grown to fit).
  DPI awareness is per-monitor v2, declared in `res\app.manifest` (so the frame is the
  right size for its monitor before the first window is created) and set again through
  `SetProcessDpiAwarenessContext`; `WM_DPICHANGED` re-lays out the page, re-cuts the
  fonts and window icons at the new scale, and keeps the window at least as large as the
  design needs at that scale.
- **Nothing blocks the window**: the health probe, the library scan and the PATH
  scan run on a worker thread (a 30 GB library or a port that stops answering no
  longer freezes the UI), the selection survives a rescan, and Refresh is refused,
  not queued, while a job is running. Quitting during a job asks first and cancels
  it cleanly.
- **Deleting a model is a move, not a shredder**: Delete renames the folder into
  `<library root>\.kopac-trash` (same volume, so it is instant however large the model
  is) and an **Undo delete** button appears in the footer beside the version. Pressing
  it puts the folder back; if something else has taken the old path, the console says
  so instead of overwriting. One delete is undoable at a time - deleting again discards
  the previous one for good - and nothing empties the trash behind your back, so a
  model can always be recovered by hand from that folder.
- **A model is checked against what the download left behind**: `coli setup` writes
  `.colibri-download.json` into the model folder - every file with its size and hash -
  and **Check** on the Models page compares the folder with it. A half-finished fetch
  is named exactly (`model.gguf is 4.1 GB of 6.0 GB`), and a manifest that still says
  `complete: false` counts as unfinished. The check is by size, not by re-hashing 10 GB
  on every press: the hash is what `coli setup` itself verifies for the bytes it
  re-fetches, which is why the button beside a failed check is **Repair** - it re-runs
  the download for that catalog entry and checks the result again before reporting
  success. A model somebody moved in by hand has no manifest, so there the check says
  what it could compare (the descriptor parses, the weights are there and not empty)
  and says so, instead of implying a hash was compared. Repair is only offered when one
  catalog entry clearly owns the folder: a folder two entries could both own is left
  alone rather than repaired into the wrong model.
- **No 10 GB fetch starts on a disk that cannot hold it**: the catalog download checks
  free space in the download folder against the entry's size plus 2% before the
  confirmation appears, and says how much is short if it does not fit. A move between
  two volumes is a copy, so it gets the same preflight against the destination; a move
  inside one volume is a rename and skips it. **Repair** checks the room as well,
  because a broken model is often a disk that ran out.
- **A second request waits its turn**: the engine takes one job at a time, so asking
  for a download and then a Doctor, a model move or Start/Stop no longer answers
  "another operation is running". Whatever is pressed while a job runs joins a queue,
  the strip says who is waiting (`running coli doctor - 2 queued: doctor, move`), and
  each request starts by itself as the one before it finishes. Cancel or Esc stops
  the running job and drops what was waiting behind it; so does quitting.

## Accessibility

The controls are custom-drawn child windows, so each one answers `WM_GETOBJECT`
itself (`a11y.h` / `a11y.cpp`): one provider object per control, created on demand,
implements `IRawElementProviderSimple` and `IRawElementProviderFragment` plus the
patterns that match its role, and every call reads the control afresh - there is no
cached tree to go stale after a page switch or a list reload.

| Control | Role a reader sees | Name comes from | Patterns |
| --- | --- | --- | --- |
| Button | Button | its caption, or `a11yName` where the caption is a glyph | Invoke |
| NavItem | TabItem | the page name, with its selection state | SelectionItem, Invoke |
| Toggle | CheckBox | its label | Toggle |
| TextField | Edit (password fields report `IsPassword`) | the label beside it (`a11yName`) | Value |
| ComboBox | ComboBox | `a11yName` | Value, ExpandCollapse |
| ProgressBar | ProgressBar | `a11yName` | RangeValue |
| ListView | List | `a11yName`; rows are their text | SelectionItem on rows |
| LogView | Document | `a11yName` | Text, Scroll |

Both top-level windows carry a title for the reader ("KOPAC colibry" on the card,
"KOPAC colibry - model console" on the console with a middle dot in between), and a
control that takes focus raises `UIA_AutomationFocusChangedEventId`, so Narrator
announces the field as you Tab through it. Typing into the sign-in card, walking the
sidebar, filtering the catalog, picking a model, starting and stopping the engine,
Doctor, Save, Add folder, switching pages on the sidebar and the three account
actions can all be done with Tab, Shift+Tab, arrows, Space, Enter and Esc; nothing is
click-only. Text fields
support Home/End/arrows, Backspace/Delete, Ctrl+A to select all, Ctrl+C to copy the
selection (or the whole value when nothing is selected) and Ctrl+V to paste, so a
prefilled address is replaced by selecting it all and typing over it.

`tools\a11y-check.ps1` is the proof: 54 checks that read the UIA tree of both
windows (window name, role, name and pattern of the controls a reader has to reach,
every element named), then drive the console with real keystrokes only - Tab to the
footer's Check for updates link and to a sidebar page, Space away from Settings and
back; on the Agents page the two lists are reached with Tab and the buttons that send are
checked to be named, present and disabled while no agent is selected; then Tab to Change password, Space, Esc;
Tab to Remove from this PC, Space, Esc; Tab to Sign out, Space - and sign back in from
the keyboard.
It found the gap it exists for: Tab did nothing while focus sat on the window
frame, so a keyboard-only user could not reach any control without clicking one first.

## What it runs

| Action | Command |
| --- | --- |
| catalog | `python <colibri>/c/coli setup --list --json` |
| download | `python coli setup --model ID --yes --no-start --no-browser --dir DIR --json` |
| engine | `python coli serve --model PATH --host 127.0.0.1 --port N --no-browser [--gpu none]` |
| stop | `python coli stop --port N`, then the recorded PID |
| health | `GET http://127.0.0.1:N/health` over WinHTTP |
| chat UI | `python coli ui --backend … --port N --no-browser` |
| doctor | `python coli doctor --model PATH` |
| agent list | `python -c "import agents; agents.detect()"` in `colibri-main/ui`, read as JSON: installed, where (Windows/WSL), path, wired |
| agent | `python -c …` calling `colibri-main/ui/agents.py` with `KOPAC_AGENT`, `KOPAC_MODEL`, `KOPAC_FOLDER`, `KOPAC_BACKEND` |
| sub-agent registry | `%LOCALAPPDATA%\KOPAC colibry\subagents.txt`, written and read by `subagent.cpp` (header `kopac-subagents 1`, `\|` between fields) |
| sub-agent transcript | `%LOCALAPPDATA%\KOPAC colibry\subagents\<id>.log`, written by `AppendTranscript` and read by `LoadTranscript` (header `kopac-transcript 1`, `role\|text` per turn, last 40 kept) |
| sub-agent turn | `POST http://127.0.0.1:N/v1/chat/completions` over WinHTTP, JSON body: model, system sentence, the conversation so far, the task or message, `stream: false` |

Long actions run on one background `Job` at a time; the strip above the status
line shows its progress and a Cancel button, and a finished job posts
`WM_KOPAC_JOB` so the window can refresh.

## Build

MSBuild (what `bin/Release/KOPAC-colibry-gui.exe` is built with here):

```bat
msbuild KOPAC-colibry-gui.sln /p:Configuration=Release /p:Platform=x64
```

Needs the Windows 10/11 SDK (GDI+, WinHTTP, DWM, comctl32). Requires Python 3.10+
on PATH for the launcher, and a `colibri-main` checkout — the exe looks for
`colibri-main/c/coli` upward from its own folder, and Settings lets you point it
anywhere.

The Release and Debug x64 configurations link the C/C++ runtime statically
(`/MT`, `/MTd`), so the single `KOPAC-colibry-gui.exe` depends on nothing but
Windows itself: no Visual C++ redistributable to install on the target PC. The version
lives in `version.h`: `app.rc` builds the VERSIONINFO block from those numbers, and
the console prints the same string in its footer, so Explorer, Apps & Features, the
installer and the window cannot disagree about which build this is. Bump all four
numbers and the string together when you ship.

## Install

The console is per-user: no administrator prompt, no service, no driver. Build the
bundle and hand someone the zip:

```bat
powershell -ExecutionPolicy Bypass -File tools\build-installer.ps1
```

That writes `dist\KOPAC-colibry-<version>\` (the exe, `Setup.cmd`, `install.ps1`,
`uninstall.ps1`) and `dist\KOPAC-colibry-<version>.zip`. The user unpacks it and
runs **Setup.cmd**; it installs and starts the console.

- Program: `%LOCALAPPDATA%\Programs\KOPAC colibry\KOPAC-colibry-gui.exe`
- Shortcut: Start menu → `KOPAC colibry` (`-DesktopShortcut` adds one to the desktop)
- Uninstall: Settings → Apps → Installed apps → **KOPAC colibry**, which runs the
  copied `uninstall.ps1`; it removes the program, shortcut and registry entry
- Your data (`%LOCALAPPDATA%\KOPAC colibry`: accounts, `settings.ini`, logs,
  `remembered.txt`) is never touched by an install or an upgrade, and an uninstall
  asks before deleting it (`-RemoveUserData` deletes it, `-KeepUserData` keeps it,
  `-Yes` skips the questions)

Running `install.ps1` again upgrades in place and keeps the data; it refuses while
a console is running from the install folder, because Windows would not let it
replace a running exe. `Setup.cmd` passes `-Launch`; `install.ps1 -NoShortcut`
installs without a shortcut, for scripts and tests.

## Signing and updates

A fresh `Setup.cmd` from an unsigned build runs fine, but Windows marks the download
and the exe as "unknown publisher", and SmartScreen hides Setup until someone clicks
through. Only a code-signing certificate changes that:

- buy a **code signing** certificate (not TLS/SSL) from a CA that issues them to
  individuals or companies. An OV certificate still warns until the file has been
  downloaded often enough to earn reputation; an EV certificate (hardware token) is
  trusted at once. Keep it where `signtool` can see it: the user's certificate store,
  or a `.pfx` you unlock at build time.
- `toolsuild-installer.ps1` signs the exe that ships, verifies the signature, and
  only then zips it:

```bat
powershell -ExecutionPolicy Bypass -File toolsuild-installer.ps1 -Thumbprint <thumbprint>
powershell -ExecutionPolicy Bypass -File toolsuild-installer.ps1 -PfxPath my.pfx -PfxPassword ...
```

Set `KOPAC_SIGN_THUMBPRINT`, `KOPAC_SIGN_PFX` and `KOPAC_SIGN_PFX_PASSWORD` instead to
do the same from the environment. Timestamping is on (`http://timestamp.digicert.com`;
`-TimestampUrl` changes it), so signatures outlive the certificate. With no
certificate configured the script builds the unsigned bundle and says so - it never
claims a file is signed when it is not.

The console has a **Check for updates** link in its footer, beside the version it
belongs to. It opens `update_url` from `settings.ini` in the default browser, so an
owner who distributes the console sets that one line to their download page in the
copy they hand out. With no address set the link says so instead of opening a dead
page, which is the honest default for a build nobody published. The link is an
ordinary tab stop and a named button, so a screen reader reaches it like any other
control.

## Headless regression tests

`tests/` builds a console program from the same `core`, `json`, `library` and
`colibri` sources the window uses — no window, no screen, no clicks:

```bat
powershell -ExecutionPolicy Bypass -File tools\regression.ps1
powershell -ExecutionPolicy Bypass -File tools\regression.ps1 -Configuration Debug
powershell -ExecutionPolicy Bypass -File tools\regression.ps1 -Configuration Debug -Sanitize
```

`regression` is also a project in `KOPAC-colibry-gui.sln`, so a normal solution
build compiles it beside the GUI. The script builds into `bin\tests\` (Release,
`regression.exe`) or `bin\tests\Debug\` (Debug, `regression.exe`), runs it, and
exits with its status (0 = all passed). The Debug run is the one that catches
iterator and uninitialised-memory mistakes: it links the checked STL
(`_ITERATOR_DEBUG_LEVEL=2`) and compiles with `/RTC1`, and `-Sanitize` adds
AddressSanitizer on top (the script puts the ASan runtime DLL on `PATH` for the
run). 344 checks cover: string/path/size helpers and UTF-8 ↔ UTF-16 round trips
(including Cyrillic paths); the JSON reader against malformed input and against the
real `coli setup --list --json` shape; `DirSize`/`CopyTree`/`MoveTree`/`DeleteTree`
with progress and cancel; the library in `%TEMP%` — marker detection, the trash (a delete moves the folder into
`.kopac-trash`, the scan stops listing it, Undo puts it back and the scan lists it
again, a restore onto an occupied path is refused), model integrity (a folder that
matches its manifest, a shortened file, a missing file, a manifest that says
`complete: false`, a hand-made model passing on structure, a descriptor that is not
JSON, an empty weights file, a folder that is gone), the disk-room preflight (a rename
needs no room, another drive is a copy, more than the disk has does not fit) and which
catalog entry a folder belongs to (by name, by id, not guessed when two could own it),
`ScanModels`
(including the root snapshot the worker thread scans), junction links, move in/out
and delete refusing paths outside a root; the settings file end to end (window
placement, page, ports, Cyrillic paths, defaults, junk lines, a placement that lands
on no monitor); `RunProcess` with stdout capture, environment overrides, timeouts
and cancel, plus detached `StartProcess` logging (and a second start appending to the same
file rather than truncating it); the log filter (empty, folded case, a filter that
matches nothing); the per-model serve flags through a save and a reload; the
process that holds a listening port; the app-theme decision (light, dark and no
value at all) against the registry it is read from; a placement whose title strip is
off the desktop, dropped instead of restored; WinHTTP against a closed port;
the agent list as the reference reports it (Windows, WSL, both, not installed, a junk
answer, and a stand-in `ui/agents.py` proving the window lists what it answers); what the
window hands `launch()` — agent, model, working folder, key, gateway port and chat UI —
through a stand-in that records it and answers, so the launch path is checked without an
agent installed and without a window; the page's own wording for "looking", "none found"
and the ready count; the key rule and its place in the settings file; the sub-agent planner
(which capability a sentence asks for, the name it earns, the model, device and connection it
plans, and every reason it declines to plan); its registry (a round trip, a name holding a
bar, a dropped line, a file with another header, a file saved with a UTF-8 byte order mark, a
line written before endpoints and turns existed); and a turn through a transport that records what it was handed instead of sending
it — the route, the model, the system sentence, `Task:` on an assignment, the conversation
carried into the next turn, quotes and newlines escaped into valid JSON, the answer read back,
a 503 and a missing gateway both leaving the conversation alone, and the refusals (empty
field, stopped agent, no model) reaching nothing at all; and the values the details pane paints
— model, device, connection, capabilities, purpose and the state with its turn count — read
back off the agent, including a nine-field line showing `not planned yet` and `0 turns`; the
transcript file (a round trip, an append that keeps what was already there, a bar and a newline
flattened to one line, a foreign header refused, a line without a role dropped, the 40-turn cap
keeping the newest, and a restart that loads the registry and then each agent's own file); the
email and password rules (normalisation, every rejection
reason, typo correction) and the local account store in a scratch `KOPAC_AUTH_DIR`
— create, duplicate, wrong password, unknown account, sign in, a record that holds
a hash and no password, and the remembered accounts with their Credential Manager
passwords; the failure throttle
(delay table, five failures, refusal of the right password, recovery by deleting
`attempts.txt`), changing a password, removing an account, and the
no-password reset; the job queue (order, summary, pop, clear, and that the summary
does not consume anything); the account store as a file - sealed rather than text,
no address or record line readable in it, a protected one-entry DACL naming the owner,
a plain-text store from an older build sealed on its first read, and a store that will
not open reported as a storage error by sign-in, account creation and reset instead of
being mistaken for "no accounts"; and a live `coli status --json` / catalog / doctor round trip
when a checkout is found (those three are reported as skipped when there is none).
The account tests use `KOPAC_AUTH_DIR` for a scratch store and `KOPAC_AUTH_ITER` to
lower the work factor, so the group finishes in a second instead of minutes.

`tools\verify-ui.ps1` drives the built window for the parts a headless test cannot
see: it moves and resizes the console, closes it, relaunches and checks the geometry
came back, walks the tab order with `WM_KOPAC_TAB` and reports which control got
focus, then filters the catalog and saves a screenshot of each step.

`tools\engine-check.ps1` starts the engine from the Server page, watches the health
endpoint and the serve log, visits the other pages, then stops it again and checks the
port went quiet. On a machine where the C engine is not built it can run against
`tools\stub-engine` (a stand-in `coli` that serves `/health` and `/v1/models`): point the
colibri folder in Settings at that directory for the run.

`tools\engine-flow-check.ps1` takes that further and runs the whole engine chain with
no engine and no model on the machine. The stand-in answers `setup --list --json` with
a small catalog (one recommended, one too big, one already installed), writes
`install-state.json` progress for a download and then creates the model folder, prints
a `doctor` report, serves `/health` and `/v1/models`, and answers `ui` on 8790. The
script builds a scratch checkout in `%TEMP%`, signs up, picks the recommended model in
Catalog, confirms the download, waits for the folder to appear in Models, starts the
engine with Use, runs Doctor, reads the console's own serve log, stops the engine and
checks the port is quiet again (`screenshots\engine-flow-*.png`). On the Server page it
types a filter that matches nothing, presses **Copy** and asserts the clipboard says
`no line matches "..."`, then clears the filter, copies again and finds the engine in
the clipboard (`-14-log-filter.png`, `-15-log-copy.png`). After stopping it takes the
port with a plain listener and presses Start: no `serve` reaches the stub and the
footer names the program holding the port (`-16-port-clash.png`). It also asks for
Doctor twice while Doctor is running: both finish, in turn, without a refusal
(`screenshots\engine-flow-6b-queued.png` shows the strip counting the wait). At the
end it deletes the model it downloaded, checks the folder landed in `.kopac-trash` and
is gone from the library, then presses **Undo delete** and waits for the folder to come
back (`screenshots\engine-flow-9-deleted.png`, `-10-restored.png`). Then
**Check** on the whole model, a weights file cut in half behind its back, a second
**Check** that fails and offers **Repair**, Repair itself (a second `setup --model`
call, the file whole again) and no Repair button afterwards
(`screenshots\engine-flow-11-checked.png`, `-12-broken.png`, `-13-repaired.png`).
The stub appends every call to `$KOPAC_STUB_LOG`, so each step asserts what the console actually asked
for (`serve --model … --port …`, `doctor --model …`, `stop --port …`) rather than what
a screenshot looks like. `settings.ini` and `remembered.txt` are backed up and restored,
and the account store is a scratch `KOPAC_AUTH_DIR`. It found two real defects on its
first runs: the job strip's message and the catalog's footnotes were drawn in the same
band, and the progress label was centred on a point so its top half fell outside its
control.

`tools\placement-shot.ps1` seeds two model folders (their sizes set with `SetLength`, so
nothing is written to disk) and a download folder of its own, signs up in a scratch profile,
presses **Refresh** and captures the Models page — `VRAM` on the 6.4 GB model, `disk` on the
16.1 GB one — the Catalog page with `DOWNLOAD TO` filled in (`screenshots\download-folder.png`),
then stands two `stub-gateway.py` instances on 8800 and 8801 with the pidfile `coli serve`
writes and captures the Server page listing both, each against the component it fits
(`screenshots\placement-models.png`, `placement-server.png`).

`tools\session-check.ps1` is the one that proves "signed in until signed out": it signs up
in a scratch profile, kills the console and starts it again (it must open with no card),
presses Settings -> Sign out (the card must return and `session.dat` must be gone), then
restarts once more and checks the card is what comes up (`9 passed`).

`tools\a11y-check.ps1` reads the app the way a screen reader does (see
[Accessibility](#accessibility)) and then does the account work with nothing but
Tab, Space and typing.

`tools\login-check.ps1` drives the sign-in window with real keystrokes against a
scratch account folder: it captures the card, types a mistyped mailbox to show the
correction link, opens the Google popup, creates an account, and captures the
console that opens behind it (`screenshots\login-*.png`).

`tools\oauth-check.ps1` stands a local identity provider in for Google and plays
the browser, so the sign-in round trip really runs: one completed sign-in, one
answer with the wrong state, one retry that succeeds, and a token endpoint that
refuses (`screenshots\oauth-*.png`). No Google account or client ID is needed; the
Microsoft path shares the same code flow and is set up the same way with the
`KOPAC_MSOAUTH_*` variables.

`tools\lock-check.ps1` exercises the idle lock with real input: it signs up on the
Models page, waits out `KOPAC_IDLE_LOCK`, refuses a wrong password, unlocks with
the right one and captures the page that came back, then minimises, restores and
unlocks a second time (`screenshots\lock-*.png`).

`tools\remove-check.ps1` is the destructive one: it signs up, presses Settings →
Remove from this PC, tries a wrong password (which must be refused and must leave
the account in place), then the right one, and proves the account is gone — the
store no longer has it and the old password cannot sign in. It also checks that a
too-short password on the sign-up card reports in its own slot rather than on top
of the confirm field.

`tools\account-check.ps1` walks the signed-in account flow with real input: it
signs up, clicks Settings → Change password, fills the dialog, signs out with the
real button, and signs back in with the new password, capturing the account card,
the dialog and the sign-in window (`screenshots\account-*.png`).

`tools\resize-check.ps1` resizes the window down to the minimum and back up and
shoots every page; `tools\scale-check.ps1 -Scale 1.5` does the same after setting
`KOPAC_SCALE`, which lays the window out at another DPI density than the display has.
`KOPAC_THEME=light` (or `dark`) starts the console with the other palette without
touching the Windows setting - that is how `screenshots\light-*.png` and
`screenshots\dark-*.png` were taken.

## Smoke suite

`tools\smoke.ps1` is the one command before a release, and the one
`tools\build-installer.ps1` runs against the fresh build unless it is given `-SkipSmoke`:

```bat
powershell -ExecutionPolicy Bypass -File tools\smoke.ps1
powershell ... -UpdateBaselines      # accept today's pictures as the baseline
powershell ... -Only login,lock      # just those two
```

It runs `login-check`, `account-check`, `remove-check`, `lock-check` and `reset-check` in turn, keeps each
one's output in `screenshots\smoke-<check>.log`, and fails on a non-zero exit from any of
them. Then it compares the 24 screenshots they take with `screenshots\baseline\`: a
picture that changed by more than 0.06% of its pixels fails the run and gets a diff picture
in `screenshots\diff\`, magenta where the window changed. The budget is measured, not
guessed - two runs of an unchanged build differ by 0.02% at most (the footer's clock, the
free disk on Settings), while a button nudged ten pixels is already 0.08%. Move one and the
suite names the picture and draws the button twice.

Exit code 0 only when every check passed and every picture matched, so it can gate a
release. The list of pictures is spelled out rather than globbed: a check that quietly
stops taking a screenshot fails too. Baselines are this machine's - the same DPI and the
same fonts - so regenerate them after a deliberate visual change, and look at the new
pictures before you do; that look is the review.

Half of this item was making the checks deterministic enough to compare, which they were
not: every picture now parks the pointer first (a control under it draws its hover colour),
the shared stray-window killer waits until the windows it killed are really gone, the
checks bring the window they are driving to the front before typing and say so when it will
not come, a window that closed before its shot fails with that sentence instead of a bitmap
constructor error, and `remove-check` waits for the refusal message rather than sleeping a
fixed time and photographing a card that has not answered yet. Before that, one run in
three failed somewhere - always the same way, a keystroke going to whatever window had the
foreground - which is the same class of problem the baselines exist to catch.

## Settings and state

`%LOCALAPPDATA%\KOPAC colibry\settings.ini`: python, colibri folder, port, GPU
switch, serve PID, last model, agent folder, library roots, and `update_url` - the page
the footer's Check for updates link opens. Each model that has been served also has a
line of its own, `serve.<model>=gpu=1;port=8000`, which is what the Server page restores
when that model is picked. Models themselves stay
wherever they already are — a library root is just a folder scanned for
`config.json` / `gguf.json` / `model_index.json`.

Each library root can hold a `.kopac-trash` folder with the models deleted from it; the
scan skips dot-folders, so a deleted model never reappears as a library entry.

`%LOCALAPPDATA%\KOPAC colibry\accounts.txt` is a DPAPI-sealed blob holding the local
accounts (hashes only) with an owner-only ACL, and `remembered.txt` the addresses
remembered for quick sign-in. Both are per Windows user; a scratch folder can be substituted with
`KOPAC_AUTH_DIR` for tests, and `KOPAC_DATA_DIR` puts `settings.ini` there as well, so a
check run leaves the settings of the person running it alone. What the store buys and what
it does not is spelled out in [What the account store protects](#what-the-account-store-protects).

### Settings that travel

Settings › LAUNCHER › **Export** writes one file with the launcher, the library folders and
each model's serve flags in it; **Import** takes them back. It is the same `settings.ini`
the app keeps, so importing is the same loader that already reads it at launch - there is
no second format to keep in step. Export takes what the page currently shows, so pressing
Save first is not a requirement.

The file carries settings, not identity: the account, the remembered accounts and the
per-machine bits (serve PID) are not part of what it means to be portable, and the models
are not in it either - they stay wherever their folders are. Windows positions and the
last page ride along and are dropped on load when the monitor is not there, which is the
same rule the app already applies to its own placement. A file with no key this app writes
is refused rather than loaded as defaults, so picking a text file by mistake says so.

### Starting over

Settings › ACCOUNT › **Reset this app** is the inverse of first run: it removes
`settings.ini`, `remembered.txt`, `session.dat` and `accounts.txt`, closes the console and
reopens the sign-in card, which is then empty - no remembered account, no account, default
port. The
library folders and the models in them are not touched, and the engine log is kept: it is
evidence, not state. It refuses while a job is running or the engine is serving, and if a
file will not go it says which one instead of pretending. The window skips its usual
save-on-close during a reset, because writing the settings back on the way out is the one
thing a reset must not do.

This is the answer to "the app is in a strange state and I want it new again" that does
not involve opening `%LOCALAPPDATA%` by hand, and it is why nothing else has to offer a
"safe mode".

## Reusing it as a module

The GUI is plain files, so another project can take it whole:

- `ui.h/.cpp` — framework only (theme, palette, `CustomControl`, Button, NavItem,
  Toggle, ProgressBar, TextField, ComboBox, ListView, LogView). No colibri
  knowledge; drop it into any Win32 project.
- `core.h/.cpp` — processes (`RunProcess`/`StartProcess`), WinHTTP GET, file
  helpers, folder picker, `Job`, settings.
- `json.h/.cpp` — small dependency-free JSON reader.
- `auth.h/.cpp` — local accounts, the email and password rules, the remembered accounts
  and their Credential Manager passwords, Microsoft/Google profile records; no UI.
- `oauth.h/.cpp` — Google and Microsoft installed-app OAuth with PKCE, one shared
  authorization-code flow and loopback listener, both clients in Credential Manager; no UI.
- `login.h/.cpp` — the sign-in window, the Sign-in setup card and the provider cards, built
  from `ui.*`.
- `colibri.h/.cpp`, `library.h/.cpp` — the colibri-specific layer: catalog, probe,
  serve, download, agents, model scanning and folder operations.
- `main_window.h/.cpp` — pages and wiring; `main.cpp` — DPI awareness, GDI+, loop.

To embed it in a larger app, keep `ui.*`, `core.*` and `json.*`, and either call
the exposed functions in `colibri.*`/`library.*` directly or replace them with
your own backend — the page code only talks to those two headers.

## License

The console is Copyright 2026 Vincenzo Fornaro and licensed under the Apache
License 2.0 — see [LICENSE](LICENSE) and [NOTICE](NOTICE). It contains no colibri
code; the engine it drives is a separate program with its own license, and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) says what else is involved.
