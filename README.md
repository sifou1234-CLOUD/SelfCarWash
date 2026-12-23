# SelfCarWash — Portable Pressure Washer for GTA VI (VODKA / ViceHook)

A **ViceHook (.asi) mod** for GTA VI that lets you buy a Portable Pressure Washer at a normal shop, keep it in your car's trunk, and manually wash your own car anywhere.

> **Status: WIP (`v1.2`).** Core loop works: buy → take out of the trunk → pick up the wand → aim → spray → 4-section clean → put away.

---

## What it does

1. **Buy the Portable Pressure Washer at any normal shop ($1,000)**
   - Walk on foot to a convenience store / 24-7 / liquor / hardware counter prop (`store_props.inc`) and **hold A** (keyboard **E**) when the native-style **Hold A — Buy Portable Pressure Washer** prompt appears.
   - Insufficient cash shows `Insufficient funds ($1,000 required)`.
   - Ownership is saved in `SelfCarWash.ini` (`HasPressureWasher=1`) permanently across restarts.
2. **Take the washer unit out of your car's trunk**
   - Works on **your own / registered vehicles only** (`RequireOwnedVehicle=1` by default). Stolen / unowned cars are refused (`IS_VEHICLE_STOLEN` + `_GET_IS_VEHICLE_PARKED_AND_UNCLAIMED` check, with a message and log line).
   - Stand on foot within 3.5 m of your last driven owned vehicle (not in combat / aiming) and **hold A / E**: trunk opens (door 5), the electric machine `prop_am_pressurewasher_electric_01a` is placed on the ground behind the car (ground-height raycast).
3. **Pick up the pressure washer**
   - Near the machine on the ground (~3 m) the prompt **Hold A — Use Pressure Washer** appears. Hold A/E: the character walks to the machine, plays the boat-minigame pickup animation, the ground machine swaps to `prop_am_ped_pressurewasher_anim_01a` (no sprayer) and the wand `prop_am_ped_pressurewasher_wand_anim_01a` is placed in hand.
4. **Aim & spray (4-section cleaning)**
   - **LT / Right Mouse = aim**, **RT / Left Mouse = spray**, **Y / Triangle (keyboard Y) = put away**.
   - **Gun-style free camera aim**: the right stick / mouse moves the camera freely while aiming; a centre crosshair is drawn.
   - While aiming the ped plays the boat-minigame pressure-washer **aim pose clips** (`aim_idle_jason`, `aim_up_0_jason`, `aim_down_0_jason`, `aim_idle_up_0_jason`, `aim_idle_down_0_jason` + 45°/90° side clips) selected smoothly by camera pitch (relative to `AimPitchNeutralDeg=-27`, `AimPitchStepDeg=6`, `AimPitchHysteresisDeg=2`) with a **0.40 s cross-fade** and 200 ms switch cooldown.
   - Walking freedom: the camera-facing stance heading is only forced while standing still; moving turns and walks normally in any direction.
   - **The car is split into 4 sections — Front-Left, Front-Right, Rear-Left, Rear-Right — each worth 25%.** Only the section under the crosshair cleans (aim ray intersected against a car-shaped oriented box).
   - **Dirt levels**: starting dirt is read from the real `GET_VEHICLE_DIRT_LEVEL` (a clean car stays clean). Each finished 25% section clears the mud / interior / localized-dirt / decal layer (`_RESET_ALL_VEHICLE_DIRT` + decal wash) and re-applies the remaining dirt level `0.75 → 0.50 → 0.25 → 0.0`; mud and interior dirt are also scaled down continuously with the dirt level. At all 4 sections (100%) a final deep clean (`_RESET_ALL_VEHICLE_DIRT`, dirt/mud/interior 0, `REMOVE_DECALS_FROM_VEHICLE` + `REMOVE_DECALS_IN_RANGE`) runs and SPOTLESS is announced.
   - `DirtPerSecond=3.3` → about 7.6 s per 25% section, ~30 s for the whole car.
5. **HUD**
   - Top-right glass card **VEHICLE CLEANLINESS**: big %, status pill (READY / SPRAYING / SPOTLESS), progress bar and a **2×2 section grid** (top row Front-Left / Front-Right, bottom row Rear-Left / Rear-Right); the section being sprayed is outlined and the subtitle shows `Washing <section> (X%)`.
   - Bottom-right **native-style hold prompt**: white circular badge with black outline + black key glyph (`A` controller / `E` keyboard), bold condensed ALL-CAPS white label with black outline, no pill background, white progress arc on the badge ring.
   - Green instructional status text is removed; only red error status lines show.

---

## Controls

Controller:
- **Hold A** — buy / take washer from trunk / pick up washer.
- **Hold LT** aim (free camera with right stick), **Hold RT** spray, **Y** put away.

Keyboard & mouse:
- **Hold E** — buy / take washer from trunk / pick up washer (hold prompt badge shows `E`).
- **Hold Right Mouse** aim (mouse moves camera), **Hold Left Mouse** spray, **Y** put away.
- **Insert** reload plugins. Debug: **F5** cycle hold-anim / PTFX debug candidates, **F4** cycle wand barrel axis (6 axes), **F10** clear particle effects; Numpad tunes water effect / wand and **Enter** saves to INI.

---

## Installation

1. Install **ViceHook 0.13.0** for GTA VI (VODKA / VISE runtime).
2. Copy `SelfCarWash.asi` and `SelfCarWash.ini` into `...\vodka-win64\mods\`.
3. Launch the game. In game press **Insert** to reload plugins after editing the INI.

---

## Configuration (`SelfCarWash.ini`)

| Key | Meaning |
|---|---|
| `HasPressureWasher` / `SpentCash` | 1 once bought (kept across restarts); tracked cash spending |
| `RequireOwnedVehicle` | 1 (default) = only your registered/owned vehicles; 0 = any last driven vehicle |
| `SectionDirtMode` | 0 (default) = dirt/mud levels step down per finished 25% section; 1 = experimental localized dirt splashes |
| `StoreRadius` / `CarRadius` | shop / trunk / pickup radius (m) |
| `SprayDistance` | max distance to the car the spray reaches (m) |
| `DirtPerSecond` | cleaning speed (% per second of spraying; 3.3 ≈ 30 s total / 7.6 s per section) |
| `WandModel` / `WandBone` / `WandOffset*` / `WandRot*` | wand prop, hand bone (`0xB35ABA83` SKEL_R_Hand) and attach transform |
| `AimPitchNeutralDeg` / `AimPitchStepDeg` / `AimPitchHysteresisDeg` | vertical aim-pose bands relative to camera pitch |
| `AimBlendSec` / `AimSwitchCooldownMs` | pose cross-fade (0.40 s) and min switch spacing (200 ms) |
| `AimClip*` | boat-minigame clip names for all 5 vertical + diagonal/90° poses |
| `PtfxAsset` / `PtfxEffect` / `PtfxScale` / `PtfxRot*` / `PtfxOffset*` | water spray particle effect |
| `HoldAnim` / `AimSimulate` / `HoldAnimDict` / `HoldAnimClip` | pose clip enable / compatibility fields |

---

## Resources & credits

- **ViceHook 0.13.0 + ViceHook SDK** — plugin loader, native invocation, overlay drawing.
- **OpenSix 1.7.2** — used to find and inspect GTA VI assets: boat-cleaning minigame dictionary `scripted@contact_missions@com_kbos_plndate@ig3_cleaning_boat_minigame`, ambient pressure-washer dictionaries, and the models `prop_am_pressurewasher_electric_01a`, `prop_am_ped_pressurewasher_anim_01a`, `prop_am_ped_pressurewasher_wand_anim_01a`.
- ViceHook / VISE native table (`natives.1.0.2.1.json`) + ViceHook SDK `natives.h`.
- Thanks to the ViceHook authors and the GTA VI modding community.

## Building from source

`build_selfcarwash.cmd` compiles `selfcarwash.cpp` with MSVC x64 (`/O2 /MT /std:c++17 /LD`) against the ViceHook SDK (`ViceHook.lib`, `natives.h`). Edit the `SDK`, `INC`, `OUT` paths at the top of the script for your machine, then run it in a Developer Command Prompt.

## Disclaimer

Fan-made, non-commercial mod for personal use. Not affiliated with Rockstar Games or Take-Two Interactive. Use at your own risk; keep backups of your saves.
