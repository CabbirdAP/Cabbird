# Combined engine sources and notices

This directory describes Cabbird's single-loader compatibility assembly. The
runtime loader, common APMI rule and AzurLua files are fetched from the official
AzurModManager 0.1.3 source commit recorded in `cabbird-engine.json`, with the
complete source archive checked by SHA-256. Only the listed engine resources
are copied; the external Manager application remains a separate installation.

## XXMI / 3Dmigoto

The unmodified `d3d11.dll` is XXMI 1.4.5, built by SpectrumQT from commit
`7ef914c739daf39f18fa1f747068e280ce004eba`, under GPL version 3.
The package retains `licenses/3DMigoto/COPYING.txt` and the full
`licenses/3DMigoto/LICENSE.GPL.txt` from the upstream distribution.

- Release: https://github.com/SpectrumQT/XXMI-Libs-Package/releases/tag/v1.4.5
- Corresponding source: https://github.com/SpectrumQT/XXMI-Libs-Package/tree/7ef914c739daf39f18fa1f747068e280ce004eba

To obtain the corresponding source, clone that repository, check out the exact
commit above, and run `git submodule update --init --recursive`. The repository's
source ZIP alone does not include its recorded submodules.

## AzurModManager common APMI rule

`Core/APMI/main.ini` is copied without modification from the official
AzurModManager 0.1.3 source archive. It is the Manager author's common skinning
rule, distributed under GPL-3.0. Its upstream license and notices are retained
under `licenses/AzurModManager/`.

Source: https://github.com/ziHeng27-3/AzurPromiliaModManager/tree/1ca34747702d79bfb2cf27137c68c30fe05b4c30

## AzurLua

The unmodified bootstrap DLL, host DLL and `runtime/bootstrap.lua` are from the
same fixed Manager source archive. `AzurLua/LICENSE` retains the full MIT
license and Copyright (c) 2026 horizon8964.

## APMIv1 0.32 compatibility framework

The four INI files and two HLSL files under `Core/APMIv1/` are the locally
adapted framework explicitly supplied for this integration. The original
archive identity is recorded in `cabbird-engine.json`. The adaptation includes
shared-pool, shader-order and duplicate-hash compatibility changes already
present in the requested local combined engine.

The supplied archive contains no license, author attribution or public source
URL. These files retain their original rights; this notice does not grant a
new license or declare them covered by Cabbird's AGPL. The archive alone does
not establish permission to redistribute this framework; its original author's
license remains to be confirmed.

## Assembly and prerequisites

The assembly configuration and F6 binding are maintained by Cabbird. The common
ReShade and SSMT rules are represented once, avoiding duplicate shader sections;
their old standalone loader DLLs are not part of this assembly.

The package uses the system `d3dcompiler_47.dll` and requires the Microsoft
Visual C++ x64/OpenMP runtime providing `VCOMP140.DLL`. It does not redistribute
Microsoft runtime DLLs. Optional APMITTL and APMIStableTextures packages remain
separate author downloads and retain their own terms.

These component notices do not change Cabbird's own AGPL-3.0-only license.
