# Plan: what is left

The open plan items, by what each needs (2026-12-25). An entry holds only what is left; what was done for an item is in
[plan-done.md](plan-done.md) under the same number, the state of the port in [DEVELOPMENT.md](../DEVELOPMENT.md#where-the-work-stands-2026-12-25).
A new item takes the next number (334). How these two files are kept: [DEVELOPMENT.md § Testing](../DEVELOPMENT.md#testing).

## A phone, first of all

- 332 · the cut to less than half (2026-12-25): the story, the first trial and a window played on the Mac only. An iPhone run (the pictures, touch,
  sound, a trip to the background, the settings, a save), an iPhone before the A18 or an iPad for the BC textures decoded on the CPU, an Android run.
- 280 · a trial's peak of memory on the iPhone (3,240 MB of RSS on the Air before; the Mac's GPU memory in a trial went from a peak of 1,593-2,221 to 672 MB, 455 once loaded).
- 148, 170 · the settings panel; the game's text in the app's language (zh-Hans, zh-Hant), for the user to look at.
- 310 · sound mixed with other apps' (acnh-mobile 8dcd00c: crackles; the user plays music while the game runs).
- 302 · the iPhone Duo's two displays with the new code (the user's main phone: asked first).

## The next change of the shader chain

- 328 · the chain still carries the removed wide picture's part: the per-axis render scale, the vertex shaders' edge push and its support buffer. The
  hosts keep the scales at 1 and the push at 0. It rebuilds every shader, which needs Xcode's Metal toolchain (not installed on this Mac now).

## The user's choices

- 280 · manosaba's characters at fewer pixels per unit in the RomFS's `resources.assets` (PR #2's `patch_character_ppu.py`: 1500x3000 →
  1125x2250): an asset change.

## Other hardware

- 66, 67, 299 · a controller: the face buttons of a Switch Pro controller by their letters; rumble with a controller and the phone.
- 71d · a display above 120 Hz (macOS rounds a 60 Hz request to 72 on a 144 Hz panel).
- 62g · one varying interface as a fallback library if a log shows "not written by vertex shader".

## The game's own

- 333 · every save load leaves a set of Naninovel's script and resource managers behind (about 20 MB of live data). The root reference is not found.
