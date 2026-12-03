# KOPAC Win32 C++ conventions

KOPAC colibry follows the same KOPAC GALLERY Win32 reference as KOPAC PAD: one
native Win32 API per concern, no UI framework, no wrapper library, no hidden
runtime. Every control is a real window, every custom surface is painted with
GDI+, and the only libraries linked are the ones the project file names.

A pattern from the gallery is a starting point, never a finished control: it
still needs its headers, DPI handling, lifetime management and error checking
before it belongs in this project.

## Source layout

- One public header plus one implementation file per module: `auth.h` +
  `auth.cpp`. A module that grows a second pair gets its own directory; today
  none has, so the tree is flat on purpose.
- File names are lower case (`main_window.cpp`), matching the Windows SDK's own
  naming; types and functions inside are `PascalCase`.
- `tests/regression.cpp` holds the headless suite. Anything that can be decided
  without a window — parsing, planning, formatting, settings, account rules —
  gets a check there.
- `tools/*.ps1` drive a window and photograph it. They are development tools,
  not part of the product.
- `res/` holds the icon, the manifest and the brand artwork.
- `docs/` holds this file and `ARCHITECTURE.md`; the module map is kept current
  there.
- Register a new source in `KOPAC-colibry-gui.vcxproj`. `tools\kopac.cmd verify`
  fails when a source on disk is not in it.

## Naming

| Kind | Rule | Example |
| --- | --- | --- |
| Namespace | `kopac` | `kopac::MainWindow` |
| Types | `PascalCase` | `ModelInfo`, `SubAgentPlan` |
| Functions, methods | `PascalCase` | `ScanModels`, `SetAccount` |
| Parameters, locals | `camelCase` | `basePort`, `modelPath` |
| Members | `m_` prefix | `m_hwnd`, `m_page` |
| File statics | `s_` prefix | `s_fontCache` |
| Process globals | `g_` prefix | `g_set`, `g_job`, `g_scale` |
| Named constants | `k` prefix | `kTranscriptMessages` |
| Window messages | `WM_KOPAC_` prefix | `WM_KOPAC_JOB` |
| Win32 ids | `ID*` / `IDD_*` | `IDI_APP` |

`WM_APP + n` offsets are declared once, in the header of the module that owns
them, and never spelled as bare numbers at the call site.

## Win32 rules

1. **Unicode only.** `W`-suffixed APIs, UTF-16 strings, `std::wstring`. No `A`
   variants, no `TCHAR`, no `_T()`.
2. **DPI.** Every layout number is a 96-DPI design value converted with `S(x)`
   for integers and `SF(x)` for floats. Gun barrels and hard-coded pixels that
   do not scale are bugs: the window is per-monitor DPI aware v2.
3. **Ownership.** Every handle is owned or borrowed, and the comment or the
   member says which. A class that owns an `HICON`, `HBITMAP` or `HANDLE`
   destroys it in its destructor; a borrowed handle is never destroyed. Worker
   threads own their own data and a `shared_ptr` to a mailbox, never a window.
4. **GDI+ discipline.** `PAINT_BEGIN` opens the double-buffered `Graphics& g`
   and `PAINT_END` closes it; a paint function only draws. Pens, brushes, fonts
   and paths are created and destroyed inside the paint call — nothing is cached
   across a theme change.
5. **Theming.** All colours come from the palette `c` (`ui.h`). No `RGB()`
   outside the two tables in `ui.cpp`. Read `c.*` at paint time so a live theme
   change needs no other work.
6. **Controls.** A visual is a `CustomControl` subclass with the static
   `WndProc`, overriding `OnPaint` plus the events it answers. Keys it does not
   own are handed to the parent as `WM_KOPAC_TAB`, `WM_KOPAC_ENTER`,
   `WM_KOPAC_ESCAPE` or `WM_KOPAC_REFRESHKEY`; the window owns tab order,
   submitting, cancelling and refresh.
7. **Messages.** Handle the message the control owns and return 0; otherwise
   fall through to `DefWindowProcW`. Never swallow a message the default
   procedure needs.
8. **Dialogs and prompts.** Parent every `MessageBoxW`, `PickFile`, `PickFolder`
   and account dialog to the window that owns the action, never to `nullptr`.
9. **Errors.** Validate at the public boundary. A function that can fail returns
   `bool` and writes the sentence a person should read into `std::wstring*`.
   Errors are not exceptions, not silent, and not a Win32 code shown raw: the
   page says what happened and what to do.
10. **Text in the UI.** Anything a person reads is a whole sentence, built where
    it is known to be true (`AuthStatusMessage`, `AgentState`, `IncompleteDownload`),
    so a page and a headless test cannot disagree. Do not concatenate fragments
    at the paint site.

## Painting and layout

- A paint function computes rects from `W`, `H` and `S()`, then draws. It does
  not measure the same text twice; `Ms` and `Fit` exist for the places that
  must.
- Text goes through `DT` (left, wrapping where asked) or `DTC` (centred), and is
  cut with `Fit` rather than clipped mid-glyph.
- Hover and press states are drawn from `hovered` / `pressed`, not from a
  timer. Focus is drawn with `DrawFocusRing`, and only when it came from the
  keyboard (`focusFromPointer == false`).
- Meaning is never carried by colour alone: a state also has a word or a shape.

## Threads

The UI is single-threaded apartment: every window call comes from the thread
that created the window. Work that can block — a process, an HTTP request, a
download, a disk walk, the browser round trip of a sign-in — runs on a worker
that:

- holds only its own data plus a `shared_ptr` mailbox (`MainWindow::Work`,
  `MainWindow::SubTurn`, `LoginWindow`'s provider state);
- writes the result into that mailbox under its mutex;
- posts one message (`WM_KOPAC_JOB`, `WM_KOPAC_WORK`, `WM_PROVIDERDONE`) and
  never touches the `HWND` or the window object.

One job at a time is the engine's contract, so requests go through `JobQueue`
and start in arrival order. A second click is queued, not refused. Downloads are
the one exception: `coli setup --no-start` never starts the engine, so
`DownloadSet` runs three of them at once, each with its own `Job` and its own
`Cancel`.

## Comments

Write comments for public contracts, ownership and lifetime, units, and
non-obvious Win32 behaviour. Do not narrate each statement.

```cpp
// EM_SETBKGNDCOLOR takes the colour in lParam; wParam must be zero.
SendMessageW(edit, EM_SETBKGNDCOLOR, 0, colour);
```

Never write:

```cpp
} // Close the current block.
return TRUE; // Report success.
```

Use `///` above public types and functions that other modules call, and
`// ---- Section ----` headings in a long implementation file. No `// =====`
banners.

## Accessibility

Every custom control overrides `Describe()` with its name, role, value and the
pattern it supports; `a11y.cpp` turns that into a UI Automation provider. A new
control without a `Describe()` is an unnamed box to Narrator, so it is part of
the definition of done, not a later polish. Keep the tab order meaningful and
never trap focus.

## Adding a module

1. `module.h` — the public contract: types, `///`-documented declarations, and
   nothing that another module should not see.
2. `module.cpp` — the header, then `// ---- Name ----` sections.
3. Keep it free of dependencies on `main_window.h`; convert types at the
   boundary instead. Everything that can be decided without a window stays out
   of `main_window.cpp`, so `tests/regression.cpp` can assert it.
4. Register both files in `KOPAC-colibry-gui.vcxproj`.
5. Add the checks it deserves to `tests/regression.cpp`.
6. Document it in `docs/ARCHITECTURE.md` and add a `CHANGELOG.md` line when the
   behaviour is visible.

## Build integration

- Compile with `/utf-8` (already set), `stdcpp17`, `ConformanceMode` on and
  `Level3` warnings.
- Link through the project settings only: `AdditionalDependencies` in the
  `.vcxproj`. **Never** `#pragma comment(lib, ...)`; the library list has one
  home, and `verify` rejects the pragma.
- Declare per-monitor DPI v2 in `res/app.manifest`, not with a call at runtime
  (the fallback in `main.cpp` is for Windows versions without the API).
- Do not add a dependency. The product is the Windows SDK plus the GDI+/COM
  libraries Windows ships. `colibri-main` is a separate program invoked as a
  process, never linked.

## Review checklist

- [ ] Builds `Release|x64` and `Debug|x64` with no errors.
- [ ] `tools\kopac.cmd test` passes.
- [ ] No `RGB()` outside `ui.cpp`; no `#pragma comment(lib, ...)`.
- [ ] Every owned handle is destroyed on every exit path.
- [ ] Every new control has `Describe()` and sits in the tab order.
- [ ] Layout correct at 100 %, 150 % and 200 % scaling; light and dark tables
      both readable.
- [ ] No worker thread touches a window or a `MainWindow` member.
- [ ] `VERSION`, `version.h` and `CHANGELOG.md` agree.
- [ ] No build output, screenshot or scratch file in the published tree.
