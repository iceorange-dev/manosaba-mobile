# Plan: finished items

The plan items the tree still points to, one record each, by number (as of 2026-12-25): the ids that code comments and documents cite as
"plan item N", and those of [plan.md](plan.md)'s open entries. A record leaves with the last line that cites it; the commit whose subject
starts with "Plan batch N" keeps the full account. Until 2026-11-24 the repository also ran Tears of the Kingdom (the tag `totk-last`).

`- <item> · <state> · <what was done>`. The states: `b85`, done in the commit whose subject starts with "Plan batch 85" (its message has the
measurements and the test results in full); `not taken`, measured or looked at and left as it is, with the reason; `part`, something is left
(it ends with `Left:` and is in plan.md); `open`, nothing done yet. Sources are credited as in the code: project or owner/repo, commit,
licence. The long text these records were written from: `git show e683f23:DEVELOPMENT.md` and `git show e683f23:docs/plan-archive.md`.

## Findings that belong to no item

- **The clocks follow the frame rate.** A phone run held 30 fps at 20.65 ms of pass time a frame, then picked 60 and took 11.09 ms: at a held
  rate, saved work becomes a lower clock.
- **Mirroring presents at 60 Hz.** IPhone Mirroring runs the phone's screen at 60 Hz; a 60 Hz present rate (`DM_PROMOTION=0`) holds the
  island at 30 fps.
- **What sets the sustained level.** After its first minute the phone holds the CPU, the GPU and memory to one power budget: only less energy
  a frame turns into frames (960x540, `DM_RENDER_RES`: 59.6 fps against 56.0). The user keeps the game's 720p as the default (2026-10-23);
  Render resolution 540p (MetalFX upscaling on) holds about 60.
- **Why the CPU's clock falls.** `DM_PWRTEST` (230), two CPU threads: a step at 65-66 s to 3.31-3.33 GHz alone, at 61-62 s to 1.31 GHz beside
  a fully busy GPU: a burst for about a minute, then a sustained budget of which a busy GPU keeps its share.
- **No API moves the split.** Game Mode's thread-group flag needs Apple's entitlement (XNU kern_resource.c); Low Power Mode for a while and
  off again brings the burst back (the user's session: 88 fps after 90 s of it, not after 4 s).
- **Manosaba's controls and choices.** R fast-forward on / off (Options → 文本快进模式 全部 for unread text), X the phone menu (save, load,
  options, help), Y the encyclopedia, B hides the text box; the investigation map: UP to a location, LEFT / RIGHT between floors, A to go there.
  Chapter 1's choices that end the game: the first option of the first two, the second of the ones at Noah's room and in the shower room.
- **ThreadedStreamBuffer handshake not in manosaba.** Unity's ThreadedStreamBuffer handshake (nxnative d51417b) is not in manosaba's
  main: no store-release followed by a plain load in the 93 functions that wait on or post a semaphore, event, condition variable or
  address, or call those that do (b147).
- **NaN min / max on the K100.** GLSL.std.450 FMax / FMin / FClamp with a NaN operand (a compute probe, b148): max(0, NaN) 0,
  min(NaN, 1) 1, clamp(NaN, 0, 1) 0, as Maxwell, so no NMin / NMax rewrite (doom-port measured their cost at +24 %).
- **Chain changes not taken (b149).** FSETP / FSET / FCMP `.FTZ` (nxnative 84dea69; no Switch 1 game has shown the symptom, and it adds
  work to nearly every compare on the GPU-bound iPhone); a thread exiting before a barrier (nxport dc36147; none of the 325 compute
  kernels does).

## Items

- 62c · b54 · BC1 → ASTC 4x4 on the GPU on GPUs without BC (MacNativeGames `nvn_bc1astc.c`, `nvn_bctc.metal`; `DM_NVN_BC1_ASTC=0`): the
  prologue 2,314 MB against 3,545 MB decompressed and 1,984 MB with BC.
- 62c3 · b55 · BC textures the GPU writes, decoded after the pass on GPUs without BC (Apple's Metal Feature Set Tables of 2026-05-21: every
  iPhone with an A14, A15 or A16); BC6H / BC7 still left out.
- 64g · b150 · HSETP2 `.H_AND` combines each half with the predicate first, then ANDs the two, the second result its complement
  (`InstEmitFloatComparison.cs`; LASRecomp d4c2ff6, MIT; yuzu's rule); no shader of either game changed. `XLATE_DEBUG=0` refused (item 200).
- 67 · b59 · gyro and rumble (67a-67e). Left: the checks with the controller and the phone.
- 100 · b26 · the Ultrahand mask shader's integer output: `games/<id>/fout.tsv` (nxnative PR #11's shader_fout.tsv, MIT).
- 106 · b27 · run diagnostics (lordran-native f5834c5 / 9567c94, MIT; the code is ours): log stamps, `boot.interrupted.txt`, Export
  Diagnostics, the fps / GPU line.
- 111 · b27 · `make -C host/tests run-ubsan` and `tools/audit_public.py` (bayonetta3-mobile's idea, MIT) in CI; LDC.64 with the address
  register among its destinations (LASRecomp a179452's cases, MIT).
- 148 · b48 · an in-game settings panel and a layout editor for the on-screen controls (BotWRecomp's settings button and lordran-native's
  control editor, MIT, the ideas).
- 162 · b51 · one pixel shader bound to float and to integer targets: an integer-output variant per key of `games/totk/fout.tsv`, the 23 keys
  of ours in MacNativeGames' shared list (MIT, keys as data).
- 170 · b53 · the game language from the app's own language setting (Touchable's switch_language / CFBundleLocalizations, MIT, written anew).
  Left: the game's text in Tears of the Kingdom (62).
- 180 · b34 · screens judged by TypeSafe's Jev model drive the test runs (the d2r-mobile author's method): `tools/jevdrive.py`.
- 200 · b72, b150 · `XLATE_DEBUG=0` refused by `dmsh_build.py` and `dmsh_chain.py` (batch 150; left in batch 72 for the next chain rebuild):
  it gives Tears of the Kingdom 306 failures and 4,175 modules with unreachable else-if bodies (nsCHaojIMaLiAo, nxport's 0001 / 0002).
  `Program.cs`'s comment corrected.
- 206 · b72 · CPU Read / WriteTexels of a region copy only the region's block-linear bytes (MacNativeGames PR #185: frames over 40 ms
  25.9 → 1.0 a minute, M5 Max, 1.1.2): `nvn_region_move`; Tears of the Kingdom's cliff save makes no such call.
- 215 · b73 · the fps line kept its last "on screen" rate when no frame came with a screen time; now "on screen –" after 1.5 s of
  presents without one.
- 239 · b81 · early fragment tests for the fragment shaders whose control section sets them (+0x718 bit 0, the driver's EarlyZForce; after
  MacNativeGames PR #222 and nxport, MIT): chain ba19de4f1d15 → f9e7d3ecf49e. The iPhone's island at 120 Hz: 55.4 / 56.4 → 59.5 / 59.6 fps.
- 260 · b85 · min / max / clamp give Maxwell's result for a NaN operand on every GPU: `precise::` instead of spirv-cross's `fast::`
  (`gfx/tools/msl_helpers.py` `precise_minmax`, applied by `dmsh_build.py`; seedds/nxnative 56704a0, MIT, written anew). The M5 already
  agreed, an A20 Pro does not. Chain f9e7d3ecf49e → ae6a8bd1acdd. The iPhone 17 Pro's (A19 Pro) own `fast::` results were not measured.
- 271 · b116, b119, b120, b187, b191 · CPU per draw: b116 took off the texture views made again on the same base texture (`mtl/descriptors.inc`);
  b119 the memcmp of 8-byte hash keys (`gfx/nvn/nvn_hmap.h` nvn_hm_keq; MacNativeGames PR #750, MIT, written anew); b187 a uniform update's private
  copy holds only what its reader reads (`nvn_refl.h` crn, `core/upd.c` upd_shadow_at's need): 5.5 → 1.6 MB copied a frame; b191 a uniform binding's
  pool looked up only when no private copy or snapshot stands for it (`mtl/encode_args.inc`): 67.83-68.94 → 67.16-68.00 M instructions a frame.
  Not taken from that PR (all its switches: +11 % fps on an M4 MacBook Air): `TOTK_CBUF_CACHE`, `TOTK_AB_SAME`, `TOTK_POOL_HASH`, `TOTK_DIRTY_FAST`,
  dispatch arguments before the encode stage's wait, the per-shader border key (border_variant 0.0 %); 4ppp44 cb21bec / d0d3cb1: no verdict.
- 280 · part (b113, b114, b188, b193) · manosaba's trial peak. b114: a finalized pool's shared textures go after 16 submissions (`mtl/textures.inc`).
  b188: depth / stencil targets memoryless (`DM_NVN_DS_MEMORYLESS=1`, `gfx/nvn/mtl/rtheap.inc`): RSS 2,458-2,656 → 2,120-2,199 MB on the Mac. b193:
  the validity ledger off (`DM_NVN_XV=0`). Left: the peak on the phone; an asset change for the user to decide (PR #2's `patch_character_ppu.py`).
- 281 · part (b109, b121) · native resolution, iOS setting "Native" (`dm.render_height` -1). manosaba (b109): Unity's two constant 1920x1080
  answers cut to host call 0x81 (`rules.py`, `graphics.c`). Tears of the Kingdom (b121) docked at 1920x1080 (`games/totk/frame_step.c`): Air frame
  p50 46.4 against 33.3 ms. Left: above 1080; other games by the backend route (LASRecomp's "Match display", AnySwitch's `DM_INTERNAL_RES`).
- 289 · b122 · the SDK's address-region node area cut from 0x3fe00000 (1022 MB) to 0x3e00000 (62 MB) for both games' sdk builds (nxnative
  7deea8e / d1b7444, nx2android 8056043, MIT; the words and the constructor checked here): `games/totk/rules.py` sdk 574284b40c06 +0x145d0c
  / +0x145d78, `games/manosaba/rules.py` sdk ab3835b2a37b +0x14fbf0 / +0x14fc5c. Highest offset used on the Mac: Tears of the Kingdom 1715
  → 749 MB, manosaba 2460 → 1518 MB. `hle_svc.c` logs the highest region end at each 512 MB and a refusal red.
- 295 · b182 · the translator's BRX in the sequential form from here on, not the chained (nx2android 02e336f, MIT), each logged into the
  reflection's notes (`InstEmitFlowControl.cs`): 91 shaders, 237 BRX, each sequential; translated both ways ours lost no case. Chain
  ba6c7622e044, one rebuild for 292, 294 and 295. The other two nx2android translator fixes not needed with our `XLATE_DEBUG=1` (plan item 200).
- 301 · part · manosaba on Android (the user: under way from 2026-10-30; 301 next after the tenth review) on a Redmi K100 Pro Max (Adreno
  840, Android 17): the replay core shared with iOS, a Vulkan backend behind `nvn_backend.h`, in steps.
- 302 · b143, b144, b145 · manosaba on the iPhone Duo (the user's main phone; the user, 2026-11-01). The refresh rate comes from the screen
  the window is on (`mtl_display_hz` through `front_ios_screen_hz`; Apple's app-resizability skill, Xcode 27.1). "Native" follows the
  display (the user, 2026-11-01): `games/manosaba/graphics.c` `step_gate` calls Screen.SetResolution for `dm_game_native_screen`: opened
  2852x1604, closed 2034x1144, two frames after the window moved; StopAudioOut releases the queued buffers and signals the event (Ryujinx's
  AudioDeviceSession.Stop, MIT, written anew). The picture clear of the outer front camera (the user, 2026-11-01): `host/fit_rect.h`
  `dm_fit_rect`, `dm_known_cutout`. Upstream d2r-mobile's iPhone Duo support (v2.0 b811b90, MIT); d-date/iphone-duo-skill (MIT, 31bdab9).
- 310 · part (b152) · a pool's zero-copy buffer no longer made over read-only pages (`mtl_pool_add`; nxnative 2d544e0 / issue #1591, MIT,
  written anew); `gfx/nvn/mtl/fp16_probe.h` (nxnative PR #1128); commits every 75 draws kept (nxnative PR #1123); the half-float rounding went
  to 315d, the pad's redraw to 315e. Left: sound with other apps' (acnh-mobile 8dcd00c), memory touched before loading (nxnative-mkw b8f81e4).
- 311b · b150 · chain 5285ca7bad0f → ce89a37d8939. Split storage words read whole (`gfx/tools/msl_helpers.py` `wide_loads`; nxnative
  1b9fbea, MIT, written anew): 614 of Tears of the Kingdom's shaders, 17 of manosaba's. One translation for shaders that differ only in
  control bytes the translator does not read (`dmsh_build.py` `xlate_identity` / `xlate_share`, `gfx/tools/dmsh_vk.py`; MacNativeGames
  fb9b734, facts): the Vulkan bundle 50.8 → 32.5 MB. An app carries only its game's libraries (`gfx/tools/shader_pack.py`, `twins.tsv`):
  manosaba's IPA carried Tears of the Kingdom's 28,652 libraries (447 MB), now 4,842 files, 24.1 MB, 59 MB as an IPA.
- 317c · b179 · the translator's own warnings kept in the reflection's notes as `translator: <message>` (`dmsh_xlate`, chain 47b5de2aa276).
  Across the 31,415 shaders: 7,776 "invalid instruction" notes in 324 of Tears of the Kingdom's compute shaders, 5 global stores without a
  storage buffer in one vertex shader, PIXLD left out in two of manosaba's pixel shaders (item 322); no dropped reduction (S2Arm found 398).
- 319 · b162 · the install with the player's own free account without `local.env`, the weekly renewal without a build (S2Arm 4c0bec5,
  Apache-2.0, written anew; the user asked for all of it): `ios/tools/acct.py` finds the team, the one paired phone and the bundle ID;
  `ios/run.sh resign` (`ios/tools/resign.py`, `ios/tools/prov`) signs again in 4-9 s on the M5; `push-data` by content (`ios/tools/push_hash.py`).
- 320f · b170, b171, b172 · the translator scales x and y apart (S2Arm's change, written anew in `third_party/ryujinx`): the support buffer
  gains `render_scale_y` (`mtl/args.inc`, `vk/vk_bind.c`); b171 the scales per draw; b172 every vertex shader ends with S2Arm's edge push,
  written anew (`EmitterContext.EmitWidenPush`, `widen_push`; chain 28614768c859): the title's side bands 187 / 105 of 255 → 0 / 0.
- 320g · part (b173, b174, b175, b176, b177) · the present of the widened image over the whole screen: b173 iOS's switch, `DM_WIDEN=1`
  widens to the screen the game starts on (`ios/Sources/main.m`, `host/native_size.h` `dm_widen_screen`, `present_vp`); b174 the present's
  crop mapped by the storage's ratio (`core/widen.h` `widen_map_rect`); b175 the rewrite scans only the slots a shader reads (`cb_slots`,
  `widen_rw.h` `wrw_block_r`; chain 36a510fd7866): iPhone Air, Great Sky Island standing, widened 27.3 fps against 28.3 unwidened; b176 the
  setting "Wide screen (next launch)" (`ios/Settings.bundle/Root.plist` `dm.widen`, and the in-game panel; the user, 2026-11-09: a setting,
  off unless chosen); b177 the edge push per axis (`EmitterContext.EmitWidenPushAxis`, `widen_push_y`; chain 1f985598396c). Left: the Duo.
- 325 · b185 · the decals' tile reads lost behind the edge push (from chain 28614768c859, b172): `gfx/tools/dmsh_fetch.py` screen_locn now
  takes x and y from before the push and is made in the build's second stage (`dmsh_build.py`), `mtl/draw.inc` wd_push_ok never pushes
  a draw that reads the tile; chain fd1036a8b871. Mac: 508 → 315 MB loaded a frame; the Air: 27.4 fps with the loss, 29.8 again (with 326).
- 326 · b186 · the three draws a frame on Great Sky Island that still got copies and a split: `gfx/tools/dmsh_fetch.py` variant made no
  readable-tile version of a fragment shader with more than four colour outputs or a depth output (356 in all); now up to eight colours and a
  depth output kept (`gfx/nvn/nvn_refl.h` fo_color 8). Chain 5a7de6a8fef9. The Mac: no copy, 315 → 251 MB loaded and 304 → 241 stored a frame.
- 328 · part (b196-b209) · Tears of the Kingdom's support removed (the user, 2026-11-24; the tag `totk-last` is the last commit with it):
  `games/totk`, `engines/bnsh`, the hooks only it implemented with what they drove (the frame step, uncapped pacing, ProMotion's 120 Hz, the
  movies' hold), sead's heaps, eight profile fields, mods, cheats, pchtxt, the on-screen touch pad, nn::nfp and nn::codec, VP8 / VP9 movies
  with libvpx (329; the game's clips are H.264 and AAC in MP4), the virtual cores, the translation thread, the
  RomFS overlay and the RomFS parts, the rewriter's code options, code caves and host page, the Mac's wide picture, the widening
  (320; the user, 2026-11-25: the game stays at 16:9). Left: plan.md.
- 332 · part (b210, b211) · the code cut to less than a third (the user, 2026-12-24: "ruthlessly cut the number of branches and LOC by 2-4x"): 73,521 →
  22,400 lines, 28,440 → 6,800 branches, 1.34 M → 0.35 M code tokens, 649 → 245 files. One Metal backend on the classic API for one app from iOS 18 on;
  commands as one tagged union; the functions of NVN the game cannot call left out (main reads 250 of its 534 pointers: the linker put the others'
  slots apart, and nothing but the loader touches them); settings one typed value; the lint rules in DEVELOPMENT.md. The Mac's trial: 455 MB of GPU
  memory (a peak of 1,593-2,221 before), the same pictures, the same GPU and CPU time. Left: plan.md.
