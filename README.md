# Illuminated - SKSE plugin

Copyright (C) 2026 izzydoingit. GPL-3.0-or-later, see `LICENSE`.

The plugin of Illuminated - Spell Lighting NG; it ships with the mod and is required by it.

## What it does
- Lights spells, enchanted weapons, staves, projectiles, explosions and hazards in each spell's own color. The lighting
  (Community Shaders, ENB or Vanilla) is detected automatically - nothing to pick.
- **With Light Placer 5.2.0 or newer** (Community Shaders): Light Placer hangs the lights on the effect models; the plugin takes the
  game's own magic lights off where the mod provides one, so nothing is lit twice.
- **Without Light Placer**: lights through the game's own light records, with a ground light at the caster's feet.
- **Sprays, streams and bolts**: each keeps its own light record and wears a row of small lights along it.
- Fading, Dynamic Lighting, a light budget for big fights, Choose Your Own Color, presets, Brightness and Reach, the charge
  gems, VAER Reborn's swirls kept, and wards when Dynamic Wards is not installed.
- The stream lights, the draw events and the flicker's keyframe maths follow [ReLight](https://github.com/TrumanGIT/ReLight)
  by Truman; the effect and update hooks follow [Light Placer](https://github.com/powerof3/LightPlacer) by powerof3 (both
  GPL-3.0, used with permission).
- **Reticle bars through Reticle Arcs** - with Reticle Arcs installed, a bound weapon's time and each hand's weapon
  charge are offered to it as add-on bars. With Reticle Arcs 1.9 or newer its own spell bars take the color of the
  hand's light where an Add-on color is picked for them. Its published interface only; no reticle of its own.

## Requires
SKSE, Address Library for SKSE Plugins, powerofthree's Tweaks and SKSE Menu Framework (the settings page and the HUD).
Reticle Arcs is optional.

## Settings
SKSE Menu Framework > Illuminated; every menu setting is live, but for Spray Lights and VAER Reborn's swirls, which
wait for the next start, and the switch for Vibrant Weapons' own lights, which a drawn blade follows at its next draw. Values the menu does not show are in `Data\SKSE\Plugins\Illuminated\Illuminated - Advanced
Settings.ini`, read when the game starts. The charge gems' pre-rendered art is `HUD/*.dds`, installed to
`Data\SKSE\Plugins\Illuminated\HUD\` (without it the plugin draws a plain gem).

## Third-party files
`src/DevBenchAPI.h` and `src/DevBenchAPI.cpp` are devbench's own interface files, MIT licensed by
their author (see `src/DevBenchAPI.LICENSE.txt`) and copied unchanged. devbench is not required.

`src/SKSEMenuFramework.h` is SKSE Menu Framework's own header by Thiago Kaique, copied unchanged from
[SKSE-Menu-Framework-3-Example](https://github.com/QTR-Modding/SKSE-Menu-Framework-3-Example), MIT licensed
(see `src/SKSEMenuFramework.LICENSE.txt`).

`src/ReticleArcsAPI.h` is Reticle Arcs' add-on interface by Chiktabba, MIT licensed (the notice at its top), copied
unchanged. Reticle Arcs is not required.

`src/HudNGNativeAPI.h` is HUD NG's native API by Ckw25, GPL-3.0-or-later with the Modding Exception (see
`src/HudNGNativeAPI.LICENSE.txt`), copied unchanged. HUD NG is not required.
