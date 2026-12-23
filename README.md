# SelfCarWash — Portable Pressure Washer for GTA VI (VODKA / ViceHook)

A work-in-progress **ViceHook (.asi) mod** for GTA VI that lets you buy a Portable Pressure Washer at a normal shop, keep it in your car's trunk, and manually wash your own car anywhere.

> **Status: NOT a perfect mod yet — work in progress / experimental.**
> The core loop works (buy → take out of trunk → pick up → aim → spray → 30 s wash → put away), but some things are still rough or unfinished. See [Known issues / WIP](#known-issues--wip) below. Use at your own risk, keep backups of your saves.

---

## What it does

1. **Buy the Portable Pressure Washer at ANY normal shop ($1,000)**
   - Walk on foot to any convenience store / 24-7 / liquor / hardware counter (counter, till, cashier or shop prop) and **hold A** for 0.65 s when the bottom-right **Hold A — Buy Portable Pressure Washer** prompt appears.
   - Price is **$1,000**. If your wallet cash is too low it says `Insufficient funds ($1,000 required).`
   - The purchase is saved in `SelfCarWash.ini` (`HasPressureWasher=1`) so you keep it across restarts.
2. **Go to your car to get the washer**
   - Drive/use any car, get out, and go to it (trunk area, within ~3.5 m). The prompt **Hold A — Take Out Pressure Washer** appears.
   - Hold A: the trunk opens and the washer machine model `prop_am_pressurewasher_electric_01a` is taken out and placed on the ground behind the car (ground height raycast).
3. **Pick it up**
   - Near the unit on the ground (~3 m) the prompt **Hold A — Use Pressure Washer** appears. Hold A: you take our handheld wand model (`prop_am_ped_pressurewasher_wand_anim_01a`) in hand; the big unit stays on the ground.
4. **Aim & spray**
   - **LT** (hold) = aim. Move the **right stick**: the body turns left/right with the camera yaw, and the aim pose switches by camera pitch between `aim_idle_jason`, `aim_up_0_jason`, `aim_down_0_jason` from the boat-cleaning minigame animation set.
   - **RT** (hold) = spray water (the game's `scr_act_power_washer` effect) and clean the car. Cleaning takes about **30 seconds** of spraying (`DirtPerSecond=3.3`); the HUD shows progress and SPOTLESS at 100%.
   - **Y / Triangle** = put the washer away (both the held wand and the ground unit are removed/put back).
5. **HUD**
   - Modern top-right "VEHICLE CLEANLINESS" card with big percentage, status pill, progress bar.
   - Bottom-right GTA VI-style **Hold A** pill prompt with circular radial progress ring.

## Controls

Controller:
- Hold **A** — buy at a shop / take the washer unit out of the trunk / pick up the washer.
- Hold **LT** aim, move right stick to aim, hold **RT** to spray.
- **Y** put the washer away.

Keyboard & mouse:
- Hold **E** — buy at a shop / take the washer unit out of the trunk / pick up the washer (same 0.65 s radial prompt; badge shows E instead of A).
- Hold **Right Mouse Button** to aim, move the **mouse** to aim up/down/left/right (pose switches with camera pitch, body turns with yaw).
- Hold **Left Mouse Button** to spray.
- **Y** put the washer away.
- **Insert** reload plugins; **F5** cycle hold-anim candidates; **Numpad** tunes water effect, **ALT+Numpad** tunes the wand, **Enter** saves to the INI.

## Installation

1. Install **ViceHook 0.13.0** for GTA VI (VODKA).
2. Copy these files into `...\vodka-win64\mods\`:
   - `SelfCarWash.asi`
   - `SelfCarWash.ini`
3. Start the game. In game press **Insert** to reload plugins after editing the INI.

## Configuration (`SelfCarWash.ini`)

Important keys (see the INI comments for the full list):

| Key | Meaning |
|---|---|
| `HasPressureWasher` | 1 once bought (kept across restarts) |
| `HoldModeMs` | legacy hold time (the VI pill prompt uses 0.65 s) |
| `StoreRadius` / `CarRadius` | shop / trunk interaction radius |
| `SprayDistance` | max distance to the car that the spray reaches |
| `DirtPerSecond` | cleaning speed; 3.3 ≈ 30 seconds |
| `WandModel` | held wand model (default `prop_am_ped_pressurewasher_wand_anim_01a`) |
| `WandBone` / `WandOffset*` / `WandRot*` | wand attach bone (SKEL_R_Hand `0xB35ABA83`) and tuned offset/rotation |
| `HoldAnimDict` / `HoldAnimClip` | pose clip (default boat minigame dict, `aim_idle_jason`) |
| `UsePtfx` | 1 = own water effect (needed with boat pose clips) |
| `PtfxOffsetX/Y/Z`, `PtfxRotX/Y/Z` | tuned water effect offset/rotation on the wand |

Live tuning while the wand is out:
- **F2** — cycle hold-anim candidates.
- **ALT + Numpad** — wand offset/rotation (4/6 X, 8/2 Y, 9/3 Z, 1/7 rot X, 0/. rot Y, −/+ rot Z; Shift = fine).
- **Numpad (no ALT)** — water effect offset/rotation while spraying.
- **Enter** — save tuned values to the INI.

## Known issues / WIP

- **Not perfect yet** — this is an experimental mod; behaviour can change between builds.
- Cleaning with `SET_VEHICLE_DIRT_LEVEL` only visibly responds at `0.0` on this game build; intermediate dirt levels did not show a staged visual clean (the car snaps clean at the end of the 30 s instead of visibly stepping cleaner every ~10 s).
- Tyre/wheel dirt may not fully clear.
- Aim currently combines body yaw (left/right) + pitch-selected pose clips (idle/up/down); the left/right 90° and 45° diagonal minigame clips are not all wired into the automatic aim yet.
- The ground washer unit is a simple spawned prop; it can be affected by physics/collisions and was tuned by hand (position may need small tweaks per car).
- The prompt confirmation sound (`PLAY_SOUND_FRONTEND`) is not available in this build's native table, so no sound is played on prompt completion.
- Tested with ViceHook 0.13.0, game build 1794606036.

## Resources & credits

Made possible by / built with:

- **ViceHook 0.13.0** + **ViceHook SDK** — plugin loader, native invocation, overlay drawing (`drawRect`, `drawText`, `drawPoly`, `drawLine`).
- **OpenSix 1.7.2** (read-only GTA VI RPF9 archive browser) — used heavily to find and inspect game assets, clip dictionaries, model names and animation clips.
- **GTA VI game data** (extracted/inspected via OpenSix):
  - Animation dictionary `scripted@contact_missions@com_kbos_plndate@ig3_cleaning_boat_minigame` (Jason + washer pressure-washer aim pose clips such as `aim_idle_jason`, `aim_up_0_jason`, `aim_down_0_jason`, `aim_left_90_jason`, `aim_right_90_jason`, diagonals, etc.).
  - Ambient clip dictionaries `ambient@scenarios@prop@pressurewasher@wall@male_a@average@*`.
  - Prop models `prop_am_pressurewasher_electric_01a` (trunk ground unit) and `prop_am_ped_pressurewasher_wand_anim_01a` (held wand).
  - Native IDs / signatures from the ViceHook `natives-1794606036.json` data and NativeDB-style lists.
- **ViceTracer** (custom in-house tracer plugin) and mission trace captures used to learn the mission's anim scene / scripted anim / PTFX calls.
- Huge thanks to the GTA VI modding community and the ViceHook authors.

## Building from source

`build_selfcarwash.cmd` compiles `selfcarwash.cpp` with MSVC x64 against the ViceHook SDK (`ViceHook.lib`, `natives.h`). Edit the `SDK`, `INC`, `OUT` paths at the top of the script for your machine, then run it in a developer command prompt.

## Disclaimer

Fan-made, non-commercial mod for personal use. Not affiliated with Rockstar Games or Take-Two Interactive. Use at your own risk.
