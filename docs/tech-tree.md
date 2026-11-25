# Dune 2000 Complete Building & Unit Tech Tree

Extracted from `<dataDir>/lua/rules/{buildings,units,roles}.lua` (exported from `Templates.bin`, see [lua-modding.md](lua-modding.md)) and the prerequisite evaluator in [src/game/production.cpp](../src/game/production.cpp).

---

## 1. Master Building, Upgrade & Unit Dependency Graph

Solid arrows (`-->`) show **primary prerequisites (`prereq1`)** — for units, `prereq1` is also the **factory building** the unit exits from. Dashed arrows (`-.->`) show **secondary prerequisites (`prereq2`)** where a second structure must also be owned.

```mermaid
flowchart LR
    subgraph Root["Base Foundation"]
        CY["Construction Yard (TL 9* / $2000)"]
        CY_U1["ConYard Upgrade 1 (TL 6 / $1000)"]
        CONC["2x2 Concrete (TL 0 / $20)"]
        CONC4["4x4 Concrete (TL 0 / $50)"]
        WT["Wind Trap (TL 0 / $225 / +200 Power)"]
        WALL["Concrete Wall (TL 2 / $20)"]
    end

    subgraph InfantryBranch["Infantry & Radar Branch"]
        BAR["Barracks (TL 1 / $225)"]
        BAR_U1["Barracks Upgrade 1 (TL 2 / $500)"]
        MGUN["Gun Turret (TL 4 / $550)"]
        OUT["Outpost Radar (TL 1 / $750)"]
        SPOUT["Modified Outpost (Campaign TL -1 / $1000)"]
        LGUN["Rocket Turret (TL 6 / $750)"]

        U_LINF["Light Infantry (TL 0 / $50)"]
        U_TRP["Trooper (TL 2 / $90)"]
        U_ENG["Engineer (TL 3 / $400)"]
        U_THM["Thumper Infantry (TL 6 / $200)"]
    end

    subgraph EconomyLight["Spice & Light Vehicles"]
        REF["Refinery + Free Harvester (TL 0 / $1500)"]
        SILO["Spice Silo (TL 0 / $120)"]
        LF["Light Factory (TL 1 / $500)"]
        LF_U1["Light Factory Upgrade 1 (TL 2 / $400)"]

        U_TRI["Trike - Atr/Hark/Emp/Fre (TL 1 / $300)"]
        U_RAI["Raider Trike - Ord/Smg/Mer (TL 1 / $350)"]
        U_QUAD["Quad (TL 2 / $400)"]
    end

    subgraph HeavyBranch["Heavy Armor & Research"]
        HF["Heavy Factory (TL 3 / $1000)"]
        HF_U1["Heavy Factory Upgrade 1 (TL 3 / $800)"]
        RPAD["Repair Pad (TL 3 / $800)"]
        STAR["CHOAM Starport (TL 5 / $1500)"]
        IX["Ix Research Centre (TL 4 Atr+Hark, TL 6 Ord / $1000)"]

        U_HARV["Harvester (TL 0 / $1200)"]
        U_CTANK["Combat Tank - House Variant (TL 3 / $700)"]
        U_SIEGE["Siege Tank (TL 5 / $700)"]
        U_MCV["MCV (TL 3 / $2000)"]
        U_MTANK["Missile Tank - Not Ordos Factory (TL 4 / $900)"]
        U_SONIC["Sonic Tank - Atreides (TL 6 / $1000)"]
        U_DEVAS["Devastator - Harkonnen (TL 6 / $1050)"]
        U_DEVIA["Deviator - Ordos (TL 6 / $1000)"]
    end

    subgraph AirBranch["Air & CHOAM Delivery"]
        HTF["High Tech Factory (TL 4 / $1150)"]
        HTF_U1["Atreides Hi-Tech Upgrade 1 (TL 6 / $1500)"]
        U_CARRY["Carryall (TL 4 / $1100)"]
        U_ORNI["Ornithopter Airstrike - Atreides (TL 6 / Free)"]
        U_FRIG["CHOAM Frigate Delivery (Starport Orders)"]
    end

    subgraph Palaces["Palaces & Special Forces"]
        APAL["Atreides Palace (TL 7 / $1600)"]
        HPAL["Harkonnen Palace (TL 7 / $1600)"]
        OPAL["Ordos Palace (TL 7 / $1600)"]
        IPAL["Imperial Palace - Emperor (Campaign TL -1 / $1600)"]
        SIETCH["Fremen Sietch (Campaign TL -1 / $300)"]

        U_FREM["Stealth Fremen - Atreides (TL 6 / Free)"]
        U_DHAND["Death Hand Missile - Harkonnen (TL 7 / Free)"]
        U_SAB["Saboteur - Ordos (TL 5 / Free)"]
        U_SARD["Sardaukar - Emperor (TL 5 / $120)"]
        U_NSFR["Non-Stealth Fremen (Campaign TL -1 / Free)"]
        U_WORM["Sandworm (Ambient / Map Spawn)"]
    end

    %% Base Foundation edges
    CY --> CONC
    CY --> WT
    CY -->|"Upgrade"| CY_U1
    CY_U1 --> CONC4
    WT --> WALL
    WT --> BAR
    WT --> REF

    %% Infantry & Radar edges
    BAR --> U_LINF
    BAR --> MGUN
    BAR --> OUT
    BAR -.->|"Campaign"| SPOUT
    BAR -->|"Upgrade"| BAR_U1
    BAR_U1 --> U_TRP
    BAR_U1 --> U_ENG
    BAR_U1 --> U_THM

    CY_U1 --> LGUN
    OUT -.->|"prereq2"| LGUN

    %% Refinery & Light Factory edges
    REF --> SILO
    REF --> LF
    REF --> HF
    LF --> U_TRI
    LF --> U_RAI
    LF -->|"Upgrade"| LF_U1
    LF_U1 --> U_QUAD

    %% Air & Starport edges
    OUT --> HTF
    CY -.->|"prereq2 (Own House)"| HTF
    HTF --> U_CARRY
    HTF -->|"Upgrade (Atreides only)"| HTF_U1
    HTF_U1 --> U_ORNI

    OUT --> STAR
    HF -.->|"prereq2"| STAR
    STAR -.->|"Delivers Starport Pool"| U_FRIG

    %% Heavy Factory & Ix edges
    HF --> U_HARV
    HF --> U_CTANK
    HF -->|"Upgrade"| HF_U1
    HF_U1 --> RPAD
    HF_U1 --> U_SIEGE
    HF_U1 --> U_MCV
    RPAD -.->|"prereq2"| U_MCV

    HF_U1 --> IX
    OUT -.->|"prereq2"| IX

    HF_U1 --> U_MTANK
    IX -.->|"prereq2"| U_MTANK

    HF --> U_SONIC
    IX -.->|"prereq2"| U_SONIC

    HF --> U_DEVAS
    IX -.->|"prereq2"| U_DEVAS

    HF --> U_DEVIA
    IX -.->|"prereq2"| U_DEVIA

    %% Palaces & Special edges
    IX --> APAL
    IX --> HPAL
    IX --> OPAL
    IX -.->|"Campaign"| IPAL
    CY -.->|"prereq2 (Atr ConYard)"| APAL
    CY -.->|"prereq2 (Hark ConYard)"| HPAL
    CY -.->|"prereq2 (Ord ConYard)"| OPAL
    CY -.->|"prereq2 (Imp ConYard)"| IPAL

    APAL --> U_FREM
    HPAL --> U_DHAND
    OPAL --> U_SAB

    BAR --> U_SARD
    IPAL -.->|"prereq2"| U_SARD

    SIETCH --> U_NSFR
```

> [!NOTE]
> **Why Construction Yard says `TL 9*`**: Dune 2000 uses `techLevel = 9` on Construction Yard templates as an internal sentinel so ConYards never appear as a buildable icon on the sidebar (you acquire additional ConYards by building an **MCV** at Heavy Factory Upgrade 1 + Repair Pad and deploying it). Meanwhile, building buildable flags are **sticky** while you still own at least one ConYard (`buildingsAlwaysNeedPrerequisites = false` in vanilla).

---

## 2. Faction & House Asymmetry Overview

Every side belongs to one of 8 Houses (`Atreides`, `Harkonnen`, `Ordos`, `Emperor`, `Fremen`, `Smugglers`, `Mercenaries`, `Sandworm`). Sub-houses share base building kits with a Great House unless given dedicated overrides:

```mermaid
flowchart TD
    subgraph AtrGroup["Atreides & Fremen Kit"]
        A1["Scout: Trike ($300)"]
        A2["Main Battle Tank: Medium Balanced Combat Tank ($700)"]
        A3["Heavy Support: Missile Tank (TL 4, $900)"]
        A4["Ix Tank: Sonic Tank (TL 6, $1000)"]
        A5["Hi-Tech Upgrade: Ornithopter Airstrike (TL 6, Free)"]
        A6["Palace Special: Stealth Fremen (TL 6, Free)"]
        A7["Campaign Fremen Only: Sietch -> Non-Stealth Fremen"]
    end

    subgraph HarkGroup["Harkonnen & Emperor Kit"]
        H1["Scout: Trike ($300)"]
        H2["Main Battle Tank: Heavy Slow Combat Tank ($700)"]
        H3["Heavy Support: Missile Tank (TL 4, $900)"]
        H4["Ix Tank: Devastator (TL 6, $1050, Nuclear Self-Destruct)"]
        H5["Hi-Tech: Carryall Only (No Upgrade)"]
        H6["Palace Special: Death Hand Missile (TL 7, Requires 100%+ Power)"]
        H7["Emperor Only: Imperial Palace + Barracks -> Sardaukar ($120)"]
    end

    subgraph OrdGroup["Ordos, Smugglers & Mercenaries Kit"]
        O1["Scout: Raider Trike ($350, Faster & Stronger)"]
        O2["Main Battle Tank: Fast Lightly-Armored Combat Tank ($700)"]
        O3["Heavy Support: No Factory Missile Tank (Buy via Starport at TL 5!)"]
        O4["Ix Centre Unlocked Later: TL 6 (vs TL 4 for Atr/Hark)"]
        O5["Ix Tank: Deviator (TL 6, $1000, Nerve Gas Mind-Control)"]
        O6["Hi-Tech: Carryall Only (No Upgrade)"]
        O7["Palace Special: Saboteur (TL 5, Free, Stealth Building Demo)"]
    end

    subgraph StarportPool["CHOAM Starport Pool (TL 5: Outpost + Heavy Factory)"]
        SP["Delivers via Frigate (Dynamic Market Price):\nTrike, Quad, Harvester, Combat Tank,\nMCV, Missile Tank (Even for Ordos!), Siege Tank, Carryall"]
    end
```

---

## 3. Complete Building Tech-Tree Reference (All 24 Groups / 62 Templates)

Defined in `<dataDir>/lua/rules/buildings.lua`:

| Group (`roles.lua`) | Templates | Houses | Tech | Cost | Power | Upgrades (`TL` / `$`) | `prereq1` | `prereq2` |
| :--- | :---: | :--- | :---: | ---: | ---: | :--- | :--- | :--- |
| `CONSTRUCTION_YARD` | `0..3` | Atr/Fre, Hark/Emp, Ord/Smg/Mer, Emp | `9*` | $2000 | +20 | **Upg 1**: TL 6 / $1000 | *(Deploy MCV)* | — |
| `CONCRETE` (2×2) | `4..6` | All 3 kits | `0` | $20 | 0 | — | `CONSTRUCTION_YARD` | — |
| `CONC2` (4×4) | `7..9` | All 3 kits | `0` | $50 | 0 | — | `CONSTRUCTION_YARD` **(Upg 1)** | — |
| `WIND_TRAP` | `10..12` | All 3 kits | `0` | $225 | +200 | — | `CONSTRUCTION_YARD` | — |
| `REFINERY` | `20..22` | All 3 kits | `0` | $1500 | -30 | — | `WIND_TRAP` | — |
| `SILO` | `38..40` | All 3 kits | `0` | $120 | -10 | — | `REFINERY` | — |
| `BARRACKS` | `13..15` | All 3 kits | `1` | $225 | -30 | **Upg 1**: TL 2 / $500 | `WIND_TRAP` | — |
| `OUTPOST` | `26..28` | All 3 kits | `1` | $750 | -60 | — | `BARRACKS` | — |
| `LIGHT_FACTORY` | `35..37` | All 3 kits | `1` | $500 | -35 | **Upg 1**: TL 2 / $400 | `REFINERY` | — |
| `WALL` | `17..19` | All 3 kits | `2` | $20 | 0 | — | `WIND_TRAP` | — |
| `HEAVY_FACTORY` | `41..45` | Atr/Fre, Hark, Ord/Smg/Mer, Mer, Emp | `3` | $1000 | -60 | **Upg 1**: TL 3 / $800† | `REFINERY` | — |
| `REPAIR_PAD` | `50..52` | All 3 kits | `3` | $800 | -40 | — | `HEAVY_FACTORY` **(Upg 1)** | — |
| `MEDIUM_GUN_TURRET` | `23..25` | All 3 kits | `4` | $550 | -30 | — | `BARRACKS` | — |
| `AT_HIGH_TECH_FACTORY` | `32` | Atr/Fre | `4` | $1150 | -45 | **Upg 1**: TL 6 / $1500 | `OUTPOST` | `CONSTRUCTION_YARD` (Atr) |
| `HIGH_TECH_FACTORY` | `33..34` | Hark/Emp, Ord/Smg/Mer | `4` | $1150 | -45 | — | `OUTPOST` | `CONSTRUCTION_YARD` (Hark/Ord) |
| `RESEARCH_CENTRE` | `53..54` | Atr/Fre, Hark/Emp | `4` | $1000 | -65 | — | `HEAVY_FACTORY` **(Upg 1)** | `OUTPOST` |
| `RESEARCH_CENTRE` (Ord) | `55` | Ord/Smg/Mer | `6` | $1000 | -65 | — | `HEAVY_FACTORY` **(Upg 1)** | `OUTPOST` |
| `STAR_PORT` | `46..49` | All 3 kits + Smg | `5` | $1500 | -50 | — | `OUTPOST` | `HEAVY_FACTORY` |
| `LARGE_GUN_TURRET` | `29..31` | All 3 kits | `6` | $750 | -60 | — | `CONSTRUCTION_YARD` **(Upg 1)** | `OUTPOST` |
| `ATREIDES_PALACE` | `56` | Atr/Fre | `7` | $1600 | -80 | — | `RESEARCH_CENTRE` | `CONSTRUCTION_YARD` (Atr) |
| `HARKONNEN_PALACE` | `57` | Hark/Emp | `7` | $1600 | -80 | — | `RESEARCH_CENTRE` | `CONSTRUCTION_YARD` (Hark) |
| `ORDOS_PALACE` | `58` | Ord/Smg/Mer | `7` | $1600 | -80 | — | `RESEARCH_CENTRE` | `CONSTRUCTION_YARD` (Ord) |
| `IMPERIAL_PALACE` | `59` | Emperor | `-1` | $1600 | -80 | — | *(Map-placed only)* | — |
| `SIETCH` | `16` | Fremen | `-1` | $300 | -50 | — | *(Map-placed only)* | — |
| `SP_OUTPOST` | `60..61` | Hark/Emp, Ord/Smg/Mer | `-1` | $1000 | -60 | — | *(Map-placed only)* | — |

*†Note on Heavy Factory upgrades*: In retail `Templates.bin`, `Heavy Factory` has `techLevels = { 3, -1, 5 }`. Because slot 2 is `-1`, only Upgrade 1 is reachable in vanilla; you can unlock a second/third upgrade tier directly in `rules/buildings.lua`.

---

## 4. Complete Unit Tech-Tree Reference (All 24 Groups / 27 Templates)

Defined in `<dataDir>/lua/rules/units.lua`:

| Group (`roles.lua`) | Idx | Unit Name | Houses | Tech | Cost | Starport? | Factory & `prereq1` | `prereq2` |
| :--- | :---: | :--- | :--- | :---: | ---: | :---: | :--- | :--- |
| `LIGHT_INF` | `0` | Light Infantry | All (0..6) | `0` | $50 | No | `BARRACKS` | — |
| `TROOPER` | `1` | Trooper | All (0..6) | `2` | $90 | No | `BARRACKS` **(Upg 1)** | — |
| `ENGINEER` | `2` | Engineer | All (0..6) | `3` | $400 | No | `BARRACKS` **(Upg 1)** | — |
| `THUMPER` | `3` | Thumper Infantry | All (0..6) | `6` | $200 | No | `BARRACKS` **(Upg 1)** | — |
| `SARDAUKAR` | `4` | Sardaukar | Emperor | `5` | $120 | No | `BARRACKS` | `IMPERIAL_PALACE` |
| `TRIKE` | `5` | Trike | Atr, Hark, Emp, Fre | `1` | $300 | **Yes** | `LIGHT_FACTORY` | — |
| `RAIDER` | `6` | Raider Trike | Ord, Smg, Mer | `1` | $350 | No | `LIGHT_FACTORY` | — |
| `QUAD` | `7` | Quad | All (0..6) | `2` | $400 | **Yes** | `LIGHT_FACTORY` **(Upg 1)** | — |
| `HARVESTER` | `8` | Spice Harvester | All (0..6) | `0` | $1200 | **Yes** | `HEAVY_FACTORY` | — |
| `COMBAT_TANK` | `9..11` | Combat Tank (Atr / Hark / Ord) | House-matched | `3` | $700 | **Yes** | `HEAVY_FACTORY` | — |
| `MCV` | `12` | Mobile Construction Vehicle | All (0..6) | `3` | $2000 | **Yes** | `HEAVY_FACTORY` **(Upg 1)** | `REPAIR_PAD` |
| `MISSILE_TANK` | `13` | Missile Tank | Atr, Hark, Emp, Fre | `4` | $900 | **Yes** | `HEAVY_FACTORY` **(Upg 1)** | `RESEARCH_CENTRE` |
| `SIEGE_TANK` | `15` | Siege Tank | All (0..6) | `5` | $700 | **Yes** | `HEAVY_FACTORY` **(Upg 1)** | — |
| `SONIC_TANK` | `16` | Sonic Tank | Atreides | `6` | $1000 | No | `HEAVY_FACTORY` (Atr) | `RESEARCH_CENTRE` |
| `DEVASTATOR` | `17` | Devastator | Harkonnen | `6` | $1050 | No | `HEAVY_FACTORY` (Hark) | `RESEARCH_CENTRE` |
| `DEVIATOR` | `14` | Deviator | Ordos | `6` | $1000 | No | `HEAVY_FACTORY` (Ord) | `RESEARCH_CENTRE` |
| `CARRYALL` | `18..19` | Carryall | All (0..6) | `4` | $1100 | **Yes** | `HIGH_TECH_FACTORY` / `AT_HIGH_TECH_FACTORY` | — |
| `ORNITHOPTER` | `20` | Ornithopter (Airstrike) | Atreides (via Factory) | `6` | Free‡ | No | `AT_HIGH_TECH_FACTORY` **(Upg 1)** | — |
| `SABOTEUR` | `23` | Saboteur | Ordos | `5` | Free‡ | No | `ORDOS_PALACE` | — |
| `FREMEN` | `21` | Stealth Fremen | Atreides | `6` | Free‡ | No | `ATREIDES_PALACE` | — |
| `DEATH_HAND` | `24` | Death Hand Rocket | Harkonnen | `7` | Free‡ | No | `HARKONNEN_PALACE` *(needs 100%+ Power)* | — |
| `NSFREMEN` | `22` | Non-Stealth Fremen | Fremen | `-1` | $0 | No | `SIETCH` *(Campaign AI/event)* | — |
| `SANDWORM` | `25` | Sandworm | Sandworm | `-1` | — | No | *(Ambient / Map spawn)* | — |
| `FRIGATE` | `26` | CHOAM Frigate | All | `-1` | — | No | *(Spawned automatically by Starport orders)* | — |

*‡Special Palace / Airstrike weapons*: Built automatically on a cooldown timer at zero credit cost; Death Hand pauses recharge whenever base power drops below 100%.

---

## 5. Campaign Mission Tech-Level Progression

In campaign missions (`A1..A9`, `H1..H9`, `O1..O9` in `lua/missions/*.mis.lua`), each mission's `techLevel` gates how far down the tree you can build:
- **Mission 1 (`TL 1`)**: Wind Trap, Refinery, Silo, Barracks, Light Factory, Outpost — Light Infantry, Trike / Raider.
- **Mission 2 (`TL 2`)**: Concrete Wall, Barracks Upgrade 1, Light Factory Upgrade 1 — Trooper, Quad.
- **Mission 3 (`TL 3`)**: Heavy Factory (+ Upgrade 1), Repair Pad — Combat Tank, Harvester, Engineer, MCV.
- **Mission 4 (`TL 4`)**: Medium Gun Turret, High Tech Factory, Ix Research Centre (Atreides/Harkonnen) — Carryall, Missile Tank (Atreides/Harkonnen).
- **Mission 5 (`TL 5`)**: CHOAM Starport — Siege Tank (plus Ordos Saboteur if Palace is captured/present, Emperor Sardaukar with Imperial Palace, and Starport Missile Tanks for Ordos).
- **Mission 6 (`TL 6`)**: ConYard Upgrade 1 (4×4 Concrete + Rocket Turret), Ordos Ix Research Centre, Atreides Hi-Tech Upgrade 1 — Sonic Tank, Devastator, Deviator, Thumper, Ornithopter.
- **Missions 7–9 (`TL 7`)**: House Palaces — Stealth Fremen, Death Hand Missile, Saboteur.
