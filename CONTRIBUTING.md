# Contributing

## Ground rules

1. Read [docs/CONVENTIONS.md](docs/CONVENTIONS.md) before touching a source file.
2. Edit only this tree. `..\Stable` is written by `tools\kopac.cmd`, which
   overwrites it.
3. Build `Release|x64` and `Debug|x64` and run `tools\kopac.cmd test` before
   calling a change done.
4. One logical change per commit. Describe why, not only what.
5. Nothing that can be decided without a window belongs in `main_window.cpp`:
   put it in a module and add a check to `tests/regression.cpp`.

## Layout rules

- One public header plus one implementation file per module; a module with more
  files gets its own directory.
- Header first (`#pragma once`), then the standard headers, then the module
  header.
- Register new `.cpp` and `.h` files in `KOPAC-colibry-gui.vcxproj`.
- Link system libraries through the project settings, never with
  `#pragma comment(lib, ...)`.
- `res/` holds binary assets; `tools/` holds window checks; neither is compiled.

## Versioning

- `VERSION` holds the released version and `version.h` holds the same number in
  the four fields the resource block and the window use. They must match;
  `tools\kopac.cmd verify` fails when they do not.
- `CHANGELOG.md` gets a section per release, in Keep a Changelog form.
- Bump all three in the same commit that changes behaviour.

## Commits

```
area: short imperative summary

Why the change was needed, and what it affects.
```

## Definition of done

From the workspace root, one level above this tree:

```bat
..\tools\kopac.cmd sync
```

Exit code 0 means both configurations compiled, the regression suite passed,
`Stable` is byte-identical to this tree, and the change is committed (or there
is no git repository yet).
