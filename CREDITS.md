# Credits

This is a fork of **[d2r-mobile](https://github.com/jhaizhou-ops/d2r-mobile)** by [jhaizhou](https://github.com/jhaizhou-ops) (MIT), which ported
Diablo II: Resurrected the same way: the architecture, and most of what the host, the graphics layer and the verification grew from. With later work
of its contributors [SepheTT](https://github.com/SepheTT) and [BossaMelon](https://github.com/BossaMelon).

## Code in this repository

| Where | What | Licence |
|---|---|---|
| `third_party/ryujinx/` | The shader translator of [Ryujinx](https://ryujinx.app) 1.3.2; every local change is marked `dm patch` | MIT, in the folder |
| `third_party/bcdec/` | [bcdec](https://github.com/iOrange/bcdec) 0.985 (`80859ed`) by iOrange, unmodified | MIT or Unlicense, in the folder |
| `gfx/nvn/include/nvn.h` | NVN's declarations by [h1k421](https://github.com/h1k421) | MIT, in the file |
| `gfx/nvn/nvn_tex.c` | Texture sizes, ported from [deko3d](https://github.com/devkitPro/deko3d) by fincs | zlib, in the file |

## Work this one learned from

Mostly written anew here; what follows one source closely names it at the place.

| Project | Licence | What came from it |
|---|---|---|
| [nxnative](https://github.com/seedds/nxnative) by seedds | MIT | The dump's extraction, the audio renderer in the host, shader precision and wide reads, the SDK's address table, job workers that never sleep |
| [MacNativeGames](https://github.com/ly05010419/MacNativeGames) by ly05010419 | MIT | Depth clears, texture regions and sizes, uniform snapshots, the host stack, the command channel, the movie decoder's behaviour |
| [nx2android](https://github.com/shirai91/nx2android) by shirai91 | MIT, says its README | The rewriter for Android, the APK without the Android SDK, three translator findings |
| [LASRecomp](https://github.com/peiikai/LASRecomp) by Peiikai | MIT | Textures the CPU fills, the order of waits, instruction vectors |
| [tomodachi-native](https://github.com/kuosuko/tomodachi-native) by kuosuko | MIT | The multiply in which zero wins |
| [lordran-native](https://github.com/Nishikori-Yui/lordran-native) by Nishikori-Yui | MIT | The alpha test, the frame rate line |
| [SkyRecomp](https://github.com/Apolinario-coder/SkyRecomp), [nxport](https://github.com/nxporting/nxport) | MIT | The channel order of 16-bit formats |
| [atone/nxnative](https://github.com/atone/nxnative), [BotWRecomp](https://github.com/IshaanKalra2103/BotWRecomp), bayonetta3-mobile | MIT | The haptics curve; Game Mode; the audit of what is public |
| [S2Arm](https://github.com/jhaizhou-ops/S2Arm), [totk-mobile](https://github.com/OJZen/totk-mobile) | Apache-2.0 | Ideas and numbers only: signing again without a build; the proof for tile reads |
| [mush8](https://github.com/c22dev/mush8) by c22dev | GPL-3.0 | Ideas only: the rewriter's stamp, refusing registers it does not know |

Earlier versions also used fixes from botw-mobile by [Tommy Lau](https://github.com/TommyLau),
[Kamisorara/d2r-mobile](https://github.com/Kamisorara/d2r-mobile), [GirlNet/d2r-mobile](https://github.com/GirlNet/d2r-mobile),
[GirlNet/nxnative](https://github.com/GirlNet/nxnative), [jiangjifeng/nxnative](https://github.com/jiangjifeng/nxnative),
[4ppp44/d2r-mobile-ios17](https://github.com/4ppp44/d2r-mobile-ios17), [RogelioLB/nxnative-android](https://github.com/RogelioLB/nxnative-android),
[PKShield-Android](https://github.com/simipoB/PKShield-Android) and [doom-port](https://github.com/Desm0nt/doom-port), all MIT.

Tools: [LibHac](https://www.nuget.org/packages/LibHac/0.19.0) by Alex Barney, [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross),
[XcodeGen](https://github.com/yonaskolb/XcodeGen), [Capstone](https://github.com/capstone-engine/capstone),
[Unicorn](https://github.com/unicorn-engine/unicorn), [python-lz4](https://github.com/python-lz4/python-lz4),
[UnityPy](https://github.com/K0lb3/UnityPy), [nxdumptool](https://github.com/DarkMatterCore/nxdumptool).

## Taking from other projects

- MIT, ISC, zlib and Unlicense: write it anew, with a test, and name project, commit and licence at the place. Apache-2.0: implement from what it
  does. GPL, MPL and no licence: facts only, never code.
- Read their code, never run it.
- The last review was on 2026-12-25, by the subjects of the commits. The next one starts from there, with the list in
  [d2r-port-radar](https://github.com/catoncat/d2r-port-radar).
