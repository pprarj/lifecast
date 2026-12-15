# Lifecast

**A Modern Interface for RaceMenu**

Lifecast is a modern interface for RaceMenu's character editor. It draws its panel with Prisma UI, with Magelight UI, or with SKSE Menu Framework, and ships one download for each, plus one for Skyrim VR (Magelight UI).

**Status: 1.8.1** (Prisma UI and Magelight UI downloads; the SKSE Menu Framework and Skyrim VR downloads stay at 1.8.0). Version 1.4.0, the last one built on Meridian UI, stays on
[Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/193940) as an old file. Bug reports
go to the Bugs tab there, or to this repository's issues.

With a controller connected the game turns the mouse off, in menus and in RaceMenu itself. If you want the mouse back while a controller is connected, [Auto Input Switch](https://www.nexusmods.com/skyrimspecialedition/mods/54309) does that; it is a recommendation, not a requirement.

## Requirements

Every Skyrim Special Edition download needs SKSE, Address Library for SKSE Plugins and RaceMenu. On top of that, pick **one** download and install what it names:

| Download | Also requires |
|---|---|
| Lifecast - Prisma UI | Prisma UI and Media Keys Fix |
| Lifecast - Magelight UI | Magelight UI and Media Keys Fix |
| Lifecast - SKSE Menu Framework | SKSE Menu Framework (Media Keys Fix is optional) |

The Skyrim VR download has its own list: SKSEVR 2.0.12, VR Address Library for SKSEVR, RaceMenu VR 2 (with what its page asks for, RaceMenu 0.4.20.0 and SkyUI - VR included) and Magelight UI.

The three Special Edition downloads carry the same `Lifecast.dll`; the Skyrim VR download carries a DLL of its own, built for VR only, and the Magelight UI panel. The Prisma UI and Magelight UI downloads also carry the same web panel and differ in where it is placed; the folder that is present is what picks the framework in game. The SKSE Menu Framework download has no web panel: the DLL draws the interface itself, and a small marker file in the download tells it which framework this install is for. Do not install more than one.

Media Keys Fix matters for the first two: without it the keyboard does not reach the web panel, so the name field and the search boxes receive no keys. The SKSE Menu Framework download does not need it; with it installed, the DLL composes dead keys (accents typed as two key presses) itself.

**Shortcuts of other mods firing while you type?** With the name or search field active, the Prisma UI and SKSE Menu Framework downloads still let a hotkey from another mod fire (a limit of those frameworks, measured). The Magelight UI download does not, and it also composes dead keys natively. If that bites you, use the Magelight UI download.

**A crash with SMP when you turn the comparison view on?** Install the SMP-NPC crash fix and
see if it goes away. The comparison view copies the player's face onto a second figure with
RaceMenu's own preset loader, and that fix is what covers a crash inside that call under
hdtSMP64.

## Compatibility

Lifecast is version-independent through Address Library, but it runs on top of RaceMenu, so the RaceMenu installed decides:

| Game version | RaceMenu |
|---|---|
| 1.6.1170 | 0.4.20.0, or 0.5.0.0 to edit NPCs |
| 1.7.104 | 0.5.0.0 (called a beta by its author) |
| Skyrim VR 1.4.15 | RaceMenu VR 2, over RaceMenu 0.4.20.0 |

On 1.7.104 with RaceMenu 0.5.0.0, make-up may not show right after loading a preset (the preset keeps it). The NPC editor needs RaceMenu 0.5.0.0 and is not in the Skyrim VR download.

Optional, detected at runtime: OBody (bodies), RaceMenu Portraits, and Likeness 1.3.0 or newer (the Likeness section, in the Prisma UI and Magelight UI downloads only).

## License

Lifecast is released under the GNU General Public License v3.0 (GPL-3.0). See [LICENSE](LICENSE).

## What is in this repository, and what is not

```
plugin-skse/        SKSE plugin source (C++)
panel/              the in-game panel (HTML, CSS, JavaScript)
```

**This repository holds the source of what players receive.** The development
records - design notes, phase logs, decision history - and the development
tools live in a separate private repository, on purpose.

## Building

See [DEVELOPMENT.md](DEVELOPMENT.md).

## Contributing

Issues and patches are welcome. Because the development history lives
elsewhere, a pull request is judged on the code alone - explain the why in the
description rather than assuming shared context.
