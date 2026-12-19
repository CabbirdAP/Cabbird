# Parts Hide

Native Cabbird port of AzurLua `parts.hide` (0.8.4): hide or show individual character accessories in Azur Promilia.

## Features

- Universal per-character grouping from the current renderer meshes, bone weights and bone names; left/right accessory parts are paired into one "both sides" entry.
- Optional "Subdivide all parts" toggle: when on, fallback triangles without a recognized bone keyword branch are split by UV island (position + UV0 welded edge connectivity); multi-island labels get a ` #n` piece number. Off (default) keeps the plain grouping.
- Parts are classified into head / upper body / lower body (bone-branch or renderer-name keywords first, then normalized average vertex height); the panel has category filter buttons (head / upper body / lower body) and a reset button that restores every part to shown.
- The legacy 101029 outfit (`mesh_clothtrans` / `mesh_clothtrans01`) keeps its offline precise triangle masks and its original Chinese group labels.
- Hidden groups are removed by collapsing their triangles in a cloned index buffer; the original mesh, UVs, bones, BlendShapes and cloth dynamics stay untouched. The host re-applies the cut if the game swaps `sharedMesh` back.
- Live editor (panel button): frozen character, black background, translucent viewport colour preview (light blue selected, green shown, orange hidden, translucent white base); select parts in the panel list and hide/show them with the panel button; a reset button restores every part to shown. No camera or world-click controls.
- Hidden state is auto-saved per character + outfit profile.
- Settings are stored through `cabbird.config`.

## Notes

- No fixed game offsets or signatures are used: everything is resolved through IL2CPP names and shapes in the Game domain.
- While the editor is open, the game's `InputActions` assets are disabled and restored on exit, and the cursor state is restored.
- Ported from AzurLua PartsHide (MIT, AzurLua PartsHide contributors and horizon8964); see `NOTICE`.
