# Lua Game Data & Mission Scripting Guide

OpenD2K embeds an isolated **Lua 5.4** interpreter (`third_party/lua/onelua.c`) and can unpack Dune 2000's 1998 binary tables, maps, missions, UI scripts, paletted `.R16` sprites/tilesets, and IMA ADPCM `.AUD` audio into human-readable `.lua`, `.png`, and `.wav` files.

When `<dataDir>/lua/` is present, OpenD2K loads your edited Lua/PNG/WAV files automatically and falls back seamlessly to the original binary archives for anything you delete or omit.

---

## 1. Exporting the Game Data

### Command Line
```sh
# Full export (rules, templates, UI, maps, missions + lossless PNG sprites/tilesets + WAV audio)
./build/d2k --export-lua

# Lightweight export (rules, templates, UI, maps, and missions only — skips PNG/WAV media)
./build/d2k --export-lua-rules-only

# Export to a custom directory
./build/d2k --export-lua /path/to/my-mod/lua

# Run the game with all Lua/PNG/WAV overlays bypassed (original binary archives only)
./build/d2k --no-lua
```

### In-Game Menu
Open **Options -> Data folder** and click **Export Lua data** (or **Export Lua (rules)**) to unpack `<dataDir>/lua/` with a live progress bar.

---

## 2. `<dataDir>/lua/` Layout & Overlay Priority

For every asset, OpenD2K checks in order:
1. `<modsDataDir>/lua/<relPath>` (when playing a community campaign with a `mods` folder)
2. `<dataDir>/lua/<relPath>`
3. Original binary file in `<modsDataDir>/` or `<dataDir>/`

```text
<dataDir>/lua/
├── rules/
│   ├── common.lua          # Shared constants & `extend(base, overrides)` helper
│   ├── vars.lua            # VARS.BIN global balance constants (worm appetite, harvest value, ...)
│   ├── armour.lua          # ARMOUR.BIN warhead vs. armour damage matrix (%) & splash radii
│   ├── speed.lua           # SPEED.BIN terrain x movement-class multipliers
│   ├── colours.lua         # COLOURS.BIN 8 houses x 16 RGB hex shades
│   ├── techpos.lua         # TECHPOS.BIN skirmish starting unit offsets
│   ├── tiledata.lua        # TILEDATA.BIN map special-cell meanings
│   ├── tileatr/*.lua       # TILEATR1..7.BIN per-tile passability & terrain type
│   ├── builexp.lua         # BUILEXP.BIN building damage smoke coordinates
│   ├── circles.lua         # CIRCLES.BIN shroud reveal masks
│   ├── templates.lua       # Top-level loader combining roles, art, weapons, explosions, buildings, units
│   ├── roles.lua           # Engine role slots (`groupIds[86]`)
│   ├── art.lua             # Unit, building, projectile, animation & buildup frame counts/offsets
│   ├── weapons.lua         # All weapons (damage, range, ROF, projectile speed, warhead, flags)
│   ├── explosions.lua      # Explosion animations & sound indices
│   ├── buildings.lua       # Building stats, 4x4 ASCII footprints, power, prerequisites, house ownership
│   └── units.lua           # Unit stats, speed, weapons, factory/building prerequisites, house ownership
├── missions/
│   └── <STEM>.mis.lua      # Unified mission rules, AI, classic/extended events, & live Lua hooks
├── maps/
│   ├── multiplayer.lua     # Skirmish map catalog (MultiplayerMaps.ini)
│   └── <STEM>.map.lua      # Editable terrain & special/object grids
├── ui/
│   ├── text.lua            # Text.UIB localization strings
│   ├── samples.lua         # samples.uib sound name -> file stem table
│   ├── menus.lua           # menus.uib menu -> page layout mapping
│   ├── colours.lua         # colours.uib named UI colours
│   ├── campaign.lua        # campaign.uib territory map progression, briefings, cutscenes & music
│   └── pages/*.lua         # *.uil front-end & in-game menu widget layouts
└── media/
    ├── sprites/
    │   ├── data/           # DATA.R16 frames as lossless 8-bit indexed PNGs + manifest.lua
    │   ├── mouse/          # MOUSE.R16 cursor frames + manifest.lua
    │   └── ui_eng/         # UI_ENG.R16 sidebar frames + manifest.lua
    ├── tilesets/
    │   └── bloxbgbs/       # 40x20 RGBA atlas.png + manifest.lua (supports per-tile <id>.png overrides)
    ├── ui/
    │   └── uibb.png        # 640x400 Classic sidebar backdrop
    ├── ui_gfx/             # UI_GFX/*.TGA and *.BMP menu & globe artwork as lossless PNGs
    ├── fonts/
    │   ├── font/           # FONT.FNT + FONT.BIN as indexed PNG glyphs + manifest.lua
    │   └── fontcol/        # FONTCOL.FNT + FONTCOL.FPL as indexed PNG glyphs + manifest.lua
    └── audio/
        ├── sound_rs/       # SOUND.RS unpacked 16-bit PCM .wav clips + manifest.lua
        ├── gamesfx/        # GAMESFX/*.AUD unpacked 16-bit PCM .wav clips
        └── music/          # Music/*.AUD unpacked 16-bit PCM .wav tracks
```

---

## 3. Editing Units, Buildings, Weapons & Tech Trees

All rule scripts run inside a sandboxed Lua 5.4 VM with `extend(base, overrides)` preloaded globally, so you can define variants concisely:

```lua
local BaseCombatTank = {
  cost = 700,
  hitPoints = 400,
  armorType = "HEAVY",
  speedType = "Tracked",
  primaryWeapon = "75mm_Tank",
  techLevel = 4,
}

local AtreidesCombatTank = extend(BaseCombatTank, {
  name = "COMBAT TANK (A)",
  ownerHouses = { "Atreides" },
})
```

### Full Tech-Tree Editability
Original Dune 2000 hardcoded six factory queue groups in its executable (`18, 22, 23, 25, 29, 36`) and ignored house/upgrade restrictions on a unit's secondary prerequisite (`prereq2`). OpenD2K lifts both restrictions:
- Any building group assigned to a unit's `prereq1BuildingGroup` acts as a valid exit/production facility if that building has exit offsets configured.
- Unit `prereq2` supports optional `prereq2OwnerHouses = { "Atreides", ... }` and `prereq2UpgradesNeeded = 1..3`, matching building prerequisite flexibility while defaulting to vanilla behaviour when omitted.

---

## 4. Live Deterministic Mission Scripting

Any `missions/<STEM>.mis.lua` file can attach live Lua callbacks alongside (or instead of) classic `.MIS` events and conditions.

### Lifecycle & Event Hooks

```lua
return {
  houses = { "Atreides", "Harkonnen", "Ordos", "Emperor", "Fremen", "Smugglers", "Mercenaries", "Sandworm" },
  starting_money = { 5000, 8000, 0, 0, 0, 0, 0, 0 },
  tech_levels = { 5, 6, 1, 1, 1, 1, 1, 1 },

  -- Optional initial persistent state (automatically saved & restored in v11 savegames)
  state = {
    wave = 0,
    convoy_reached = false,
  },

  on_start = function(world)
    world:message("Establish a forward base and escort the MCV to the plateau.")
    world:reveal(32, 32, 7)
  end,

  on_tick = function(world, tick)
    if tick % 1500 == 0 and world.state.wave < 3 then
      world.state.wave = world.state.wave + 1
      world:reinforce(1, { "CombatTankH", "CombatTankH", "MissileTank" }, 10, 10)
      world:message("Harkonnen strike group #" .. world.state.wave .. " inbound!")
    end
  end,

  on_unit_destroyed = function(world, unit)
    if unit.side == 0 and unit.group == "Mcv" and #world:buildings({ side = 0 }) == 0 then
      world:lose()
    end
  end,

  on_building_destroyed = function(world, bldg)
    if bldg.side == 1 and bldg.group == "HarkonnenPalace" then
      world:win()
    end
  end,

  on_tile_entered = function(world, unit, x, y)
    if unit.side == 0 and not world.state.convoy_reached and x >= 50 and y >= 50 then
      world.state.convoy_reached = true
      world:add_credits(0, 2500)
      world:message("Plateau secured! Bonus 2500 solaris granted.")
    end
  end,
}
```

### `world` API Reference

| Method | Description |
| :--- | :--- |
| `world.state` | Persistent Lua table serialized canonically into savegames (`bool`, `int`, `float`, `string`, nested tables up to depth 16). |
| `world:tick()` | Current simulation tick (`uint32`, 25 ticks = 1 game second). |
| `world:my_side()` | Local player's side index (`0..7`). |
| `world:difficulty()` | Difficulty (`0` = Easy, `1` = Normal, `2` = Hard). |
| `world:random([m [, n]])` | Deterministic RNG backed by `World::rng_` (also wired to `math.random`). |
| `world:credits(side)` | Total credits (`cash + spice`) of `side`. |
| `world:add_credits(side, delta [, immediate])` | Adds/deducts credits (`immediate` defaults to `true`; `false` uses cash drip). |
| `world:set_credits(side, amount)` | Sets `side`'s total credits to `amount`. |
| `world:tech_level(side)` / `world:set_tech_level(side, lvl)` | Gets or sets `side`'s tech level and refreshes build icons. |
| `world:diplomacy(a, b)` / `world:set_diplomacy(a, b, rel)` | Gets (`0`=Ally, `1`=Enemy, `2`=Neutral) or sets diplomacy (`0..2` or `"ally"`/`"enemy"`/`"neutral"`). |
| `world:units([filter])` | Array of live unit snapshots (`{ side, index, type, name, group, x, y, health, max_health, tag, infantry }`). Optional `filter = { side, type, tag, area = {x0,y0,x1,y1} }`. |
| `world:buildings([filter])` | Array of live building snapshots (`{ side, index, type, name, group, x, y, health, max_health, tag }`). Same `filter` keys. |
| `world:spawn_unit(side, type_or_name, x, y [, tag])` | Spawns a unit at the nearest free tile around `(x, y)` and returns its pool index (or `nil`). |
| `world:reinforce(side, unit_list, x, y [, deploy_action])` | Sends carryall reinforcements of `unit_list` to `(x, y)`. |
| `world:spawn_building(side, type_or_name, x, y [, concrete])` | Places a building at `(x, y)` (with concrete by default) and returns its pool index. |
| `world:damage_unit(side, index, dmg)` | Deals `dmg` to a unit (destroying it cleanly if fatal). |
| `world:destroy_building(side, index)` | Destroys a building with explosions & survivors. |
| `world:order_move(side, unit_or_list, x, y)` | Issues a move order to one unit index/snapshot or an array of units. |
| `world:order_attack_move(side, unit_or_list, x, y)` | Issues an attack-move order to one unit or an array of units. |
| `world:reveal([x, y [, radius]])` | Reveals a circle of `radius` tiles around `(x, y)`, or the entire map when called with no arguments. |
| `world:spice_bloom(x, y [, size])` | Triggers a spice mound eruption at `(x, y)` (`size` `1..10`, default `5`). |
| `world:message(text_or_id)` | Displays an in-game message string (or `Text.UIB` index) with chat audio. |
| `world:play_sound(name_or_id [, x, y])` | Plays a sample by `samples.lua` name or numeric ID (positional if `x, y` given). |
| `world:play_music(track)` | Switches music to `track` (`"*"` picks a random house track). |
| `world:set_viewport(x, y [, centred])` | Moves the camera to tile `(x, y)`. |
| `world:timer()` / `world:set_timer(ticks)` / `world:hide_timer()` | Queries, starts/updates, or hides the on-screen countdown timer. |
| `world:win()` / `world:lose()` | Triggers mission victory or defeat (respecting Play-as-any-side rules). |

### Determinism & Sandbox Guarantees
- Unsafe standard libraries (`io`, `os`, `package`, `debug`, `dofile`, `loadfile`) and bytecode chunks are disabled.
- `require("...")` is scoped strictly inside `<modsData>/lua/` and `<dataDir>/lua/` with `..` traversal blocked.
- Each hook invocation has a **250,000 VM instruction watchdog** so accidental infinite loops never freeze the UI; errors are caught and displayed once in the in-game message log.

---

## 5. Editing PNG Sprites, Tilesets & WAV Audio

- **8-bit Indexed Sprites (`media/sprites/data/`)**:
  - Palette index `0` = transparent (`tRNS = 0`).
  - Palette index `1` = semi-transparent unit/building shadow.
  - Palette indices `240..255` = house colour remap ramp (`COLOURS.BIN` shades `0..15`, tinted Atreides blue in exported PNGs for convenient previewing).
  - You can keep sprites as 8-bit indexed PNGs (preserving dynamic house colour remapping!) or save non-remapped frames as 32-bit RGBA PNGs.
- **Tilesets (`media/tilesets/<name>/`)**:
  - Exported as a single 40x20 tile `atlas.png` (`1280x640` RGBA). You can edit `atlas.png` directly or drop individual 32x32 `<tileId>.png` files into the folder and list them under `overrides` in `manifest.lua`.
- **Audio (`media/audio/`)**:
  - Exported as standard uncompressed 16-bit little-endian PCM `.wav` files (`22050 Hz` mono by default, any PCM rate/channel count supported by `SoundArchive` / `Audio`).
