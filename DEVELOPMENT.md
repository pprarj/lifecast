# Building Lifecast

This repository holds source only. Building it produces the files a release
archive carries; it does not produce an installed mod on its own.

## The SKSE plugin (C++)

`plugin-skse/` builds `Lifecast.dll`, which goes to `Data/SKSE/Plugins/`.

Requirements:

| | |
|---|---|
| Compiler | MSVC, C++23. Visual Studio 2022 with the "Desktop development with C++" workload |
| CMake | 3.21 or newer |
| vcpkg | in manifest mode; `VCPKG_ROOT` must point at your clone |
| Submodule | `plugin-skse/extern/commonlibsse-ng` - CommonLibSSE-NG (`alandtse/CommonLibVR`, branch `ng`), pinned to **v6.7.1** |

```
git submodule update --init plugin-skse/extern/commonlibsse-ng
cmake --preset vs2022-windows -S plugin-skse
cmake --build plugin-skse/build --config Release
```

Always build `Release`. A `Debug` build links the debug CRT, which players do
not have installed, and SKSE then refuses to load the DLL with error `0000007E`
(`ERROR_MOD_NOT_FOUND`). The build prints which configuration it just deployed
for exactly this reason.

**The Skyrim VR DLL is a separate build.** The `vs2022-windows` preset above is
the SE/AE DLL, with `ENABLE_SKYRIM_VR` forced `OFF`. The `vs2022-windows-vr`
preset sets `LIFECAST_VR=ON`, builds CommonLibSSE-NG for Skyrim VR alone, and
writes its own tree, `plugin-skse/build-vr`. It needs CommonLibSSE-NG's nested
`openvr` submodule, and it never copies the DLL anywhere unless
`LIFECAST_OUTPUT_FOLDER` is given:

```
git -C plugin-skse/extern/commonlibsse-ng submodule update --init extern/openvr
cmake --preset vs2022-windows-vr -S plugin-skse
cmake --build plugin-skse/build-vr --config Release
```

The Skyrim VR DLL is built from the same source and ships as its own download.

After a successful build, CMake copies the DLL next to the repository, into
`../../SKSE/Plugins/`. Override that with `-DLIFECAST_OUTPUT_FOLDER=<path>`, or
pass an empty string to skip the copy.

### Vendored third-party headers

`plugin-skse/extern/` carries headers this project did not write and does not
modify. Each folder has an `ORIGEM.md` saying where its contents came from,
when, under which licence, and how to verify the copy is unchanged.

| Folder | What |
|---|---|
| `commonlibsse-ng/` | git submodule, GPL-3.0-or-later. This is what makes Lifecast's own source GPL-3.0-or-later |
| `MeridianUIAPI/` | Meridian UI's public API headers, MIT (`LICENSE-MIT` included) |
| `MagelightUI/` | Magelight UI public API header, MIT (licence included) |
| `PrismaUI/` | Prisma UI public API header, with its licence |
| `skee-modderresource/` | RaceMenu's SKEE modder resource header. No licence is declared upstream - see its `ORIGEM.md` |

Prisma UI, Magelight UI, Meridian UI and RaceMenu themselves are **not** redistributed. They are
required dependencies the player installs.

## The panel

`panel/` is the page Lifecast draws over the character editor. It has no
build step: the files are written by hand, and installing them is a copy.

The same files work with each web UI framework the DLL can talk to. Copy the
**contents** of `panel/` to the folder of the framework you want, so that
`index.html` ends up directly inside it:

| Framework | Folder under `Data/` |
|---|---|
| Prisma UI | `PrismaUI/views/Lifecast/` |
| Magelight UI | `Magelight/Lifecast/views/` |
| Meridian UI | `MeridianUI/Lifecast/` (no release carries it since 1.5) |

The folder has to be called exactly `Lifecast` (Prisma and Meridian address the
page by that name; Magelight reads the view from the `Lifecast` mod folder).

**Which framework draws the panel is decided by which of those folders is
present.** With more than one present, the `backend` key of
`Data/SKSE/Plugins/Lifecast/settings.json` (`"auto"`, `"prisma"`, `"magelight"`
or `"meridian"`) picks one; `"auto"` takes the first of the DLL's own table that
has a page and answers. A forced backend whose page is missing does not fall
back to another one. A release archive therefore carries one folder, and the
DLL it ships is the same in every archive.

A copy does not delete: a file removed from `panel/` stays in the destination
until you remove it there too.

### The SKSE Menu Framework view

SKSE Menu Framework (`"smf"` in the `backend` key) is the one framework with no
web page. The DLL draws the interface itself with the Dear ImGui that the
framework exposes, so there is nothing to copy from `panel/` for it. The code
lives in `plugin-skse/src/Panel/SmfBackend.cpp` (the backend: window, focus,
the exit chord) and `plugin-skse/src/Panel/Smf/` (the view: theme, sections,
presets, history, character control). It talks to the same editing code as the
web panel, through the same message protocol.

Because there is no page to look for, the backend is identified by a marker
file, `Data/SKSE/Plugins/Lifecast/smf-package.txt`. With `"auto"`, the DLL picks
the first backend of its table that is present and available, and the marker
counts as the presence of this one. To run it from a source build, create that
file (any text) or set `"backend": "smf"` in `settings.json`. A forced `"smf"`
without the framework installed does not fall back to another backend.

The view's typeface is not part of this repository. SKSE Menu Framework loads
every TTF in `Data/SKSE/Plugins/Fonts/` at startup, and the view uses the one
named `lifecast-sans.ttf` when it is there; the release ships the Selawik font
(Microsoft, SIL Open Font License 1.1) under that name, with its license beside
it. Without it the view draws with the framework's own font. With either, the
text is sized by the font's capital height, aiming at the web panel's letters.

The framework's header is vendored under `plugin-skse/extern/SKSEMenuFramework/`
with its license and an `ORIGEM.md`.

## What the original development tree does differently, and why you do not need it

Development happens inside a Mod Organizer 2 instance, where this repository
sits inside the mod folder and the build copies the DLL up into it, so the
game loads a build immediately. That arrangement is convenient and entirely
optional: it is one way of pointing `LIFECAST_OUTPUT_FOLDER`, and nothing in
the source depends on it.
