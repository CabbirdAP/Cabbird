# Global Extermination — special-Kibo protection and per-entity load wait

This note records why the protection looked broken after a game data update and
what the plugin now does about it. It is the reference for issue #381.

## Symptom

Users reported special Kibo (shiny / color variant / astral) dying even though the
plugin filters variants before any damage is applied, and long runs produced no
special Kibo at all while the kill counter kept climbing.

## What was actually wrong

1. **The rarity filter ran on data that had not arrived yet.** A spawn group's
   special roll is decided by the server and reaches the client after the entity
   exists. The ordinary stage used to strike as soon as an entity appeared
   (`killInterval` 0.35 s), so an entity could be killed while its
   `SpecialTypeParam` / `IsFlash` / `ColorfulId` were still 0.
2. **`SpecialParam` was never read.** Upstream `native_aura` treats
   `SpecialParam > 0` as a color variant; this plugin only checked `ColorfulId`.
3. **The variant enum was matched by name only.** `EMonsterSpecialType` is
   `0 = Normal` plus `1..5` (Color, Flash, FlashAndColor, Star, StarAndFlash).
   A renamed or newly added member would have slipped through.
4. **A failed rarity read was indistinguishable from "normal".** The optional
   getters returned `0` / `false` when a member was missing, which silently
   disabled protection instead of refusing the kill.
5. **Species rarity was never consulted.** `TDPet.petrare` is the only mark a
   protected species carries (they have no variant flag), and the profile's
   `rarePetRarity` was parsed but unused.

## What the plugin does now

- **Per-entity load wait** (`raritySettle`, default 1.0 s, range 0–5 s): an entity
  is observed for that long after it first appears before it may be hit. While
  entities of the current stop are still inside the window, the stop is kept
  alive (capped at 20 s) instead of being abandoned as empty.
- **Variant set**: `IsFlash` or `ColorfulId > 0` or `SpecialParam > 0` or
  `SpecialTypeParam` in `1..5` (name match kept as a second check).
- **Fail closed**: an ordinary/elite Kibo whose rarity could not be read is never
  a damage target. Boss entities use a different data shape and are not gated.
- **Species rarity**: `TDPet.petrare >= rarePetRarity` (profile, default 8) marks
  a rare species. 星云伊欧 (500220) and 绒心布里尼 (500313) both report
  `petrare = 9`, so the pet-id list and the rarity threshold agree.
- **AOI mode never teleports**: choosing "AOI centre scan (no teleport)" drops any
  pending teleport/hold and switches the current stop to an AOI scan; switching
  the checkbox mid-travel applies immediately.

## Diagnostics

```text
protection audit monsters=.. variants=.. protected=.. unreadable=.. marked=..
                 rarePetRarity=8 rareSpecies=.. unprotectedRare=..
                 enum Color=1 Flash=2 FlashAndColor=3 Colorful=4 FlashAndColorful=5
protection audit marks [pet=.. r=<petrare> s=.. sp=.. c=.. f=.. v=.. cat=..]
rarity late-flip pet=.. id=.. ageMs=.. s=.. sp=.. c=.. f=..
spot filtered variant=<distinct> rounds=<rounds> protected=.. unreadable=.. switch=.. settle=..
legacy ordinary sweep done scene=.. kills=.. variety seen=.. variants=.. lateFlips=..
setting aoiScan=1 (AOI centre scan, player stays)
setting raritySettle=1.000000
```

`lateFlips > 0` proves a special roll arrived after the entity was first seen;
that is exactly the case the load wait covers.

## Measured on the reference machine (2026-12-30, one full round)

```text
Ferris City-State (101): 15:06:44 -> 15:12:22   5m38s   854 kills
Newbud Valley   (100):   15:12:31 -> 15:18:10   5m39s   662 kills
round total: about 11m26s, 1516 kills
variety seen=960 / 848, variants=0, lateFlips=0
```

A run with no special Kibo in the loaded set reports `variants=0` **and**
`lateFlips=0`; that is the difference between "none spawned" and "one was killed
before its flags arrived".

## Compatibility

- `raritySettle` is an optional schema field: an existing stored configuration
  still validates and keeps the user's other values.
- `aoiScan` now defaults to on. A stored `0` is preserved, so flip the checkbox
  once if the previous value was off.
