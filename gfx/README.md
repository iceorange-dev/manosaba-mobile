# gfx — the game's graphics (NVN on Metal and Vulkan)

Switch games draw with NVN, the console's graphics API. This layer is NVN for the game: each call is recorded as a command and replayed on Metal
(Apple) or Vulkan (Android) at submit. Shaders are translated ahead of time, once, never on the device.

## From a call to a picture

| Step | Where | What |
|---|---|---|
| The interface | `nvn/hle_nvn.c` with `nvn/hle/*.inc` | The game imports one name, `nvnBootstrapLoader`, and asks it for every other function. Objects live in the memory the game gives each (`nvn/nvn_obj.h`: sizes measured on the game, not taken from `nvn.h`) |
| Recording | `nvn/hle/commands.inc` | Command buffer calls write `command`s, one tagged union, into the command memory the game gave |
| Replay | `nvn/core/` | `exec.c` walks a submission's lists; `state.c` keeps what draws use (`S`) and the render targets with the clears waiting for them (`R`); `uniforms.c` keeps uniform data as each draw should see it |
| The backend | `nvn/nvn_backend.h` | What a backend implements: objects, submissions, the replay's commands, presents |
| Metal | `nvn/metal/` | One file for each job: `submit.m` command buffers, their memory and fences; `memory.m` the memory pools; `texture.m`, `upload.m`; `shader.m`, `pipeline.m`; `pass.m` render passes and draws; `present.m` |
| Vulkan | `nvn/vk/` | The same for Android; `nvn/null/` draws nothing (tests under adb) |
| Texture storage | `nvn/nvn_tex.c`, `tex/` | Sizes and offsets of block-linear textures, their formats in Metal, moving texels, BC decoding |

The game's code can call 250 of the 534 functions it asks for: the others' pointers are read by nothing but the loader that stores them. Those 250 are
implemented except 16 that no run has called (indirect draws, sample masks, ...); a call of one says so in red.

## Decisions

- **One address space.** A memory pool is the game's own memory, seen by the GPU at the same address (zero-copy buffers), so only devices with unified
  memory are supported.
- **One queue, in order.** A sync object is the number of a submission; waiting for one from the GPU's side is nothing to do.
- **The classic Metal API**, for iOS 18 and macOS 15 and later: Metal orders passes and copies itself. Measured on the Mac against the Metal 4 backend
  and its render pass rewrites (merged, deferred and elided passes): the same pictures and the same GPU time, 1.3 ms a frame in the story.
- **A texture is its storage.** Texture objects over the same memory, format and shape are one Metal texture. One the GPU has not drawn holds what the CPU
  put there; the game streams new pictures in without telling, so 256 samples of the storage are compared once a submission.
- **Depth targets every pass clears** live in tile memory only: 300 to 570 MB less in a trial.
- **Everything is set for every draw.** Metal drops what repeats; tracking it here would cost more code than time.
- **Pipelines** used by a run are written to a list beside the save folder and compiled in the background at the next launch.
- **Presents** are shown in order, each for its present interval, at a display link's pace (`nvn/nvn_pace.h`); a hidden window's frames are dropped.

What is not modelled says so once in red (`RED_ONCE`): indexed quads, triangle fans, logic operations, copies that convert or scale.

## Shaders

A shader's **key** is the first 16 hex digits of the sha256 of its 0x880-byte control section and its code (`shader_key` in `nvn/hle/objects.inc`; the
control section alone is not enough: different code can have the same one).

```
engines/unity/shader_extract.py     the game's files → <key>.ctl + <key>.data
gfx/tools/shmap_from_capture.py     → the shader map (<key> TAB vs|ps|cs), for the tools
gfx/tools/dmsh_build.py             Maxwell → SPIR-V (dmsh_xlate, Ryujinx's translator) → MSL (spirv-cross) → <DM_MSL_DIR>/b-<V>/<key>_b.metallib + .json
gfx/tools/dmsh_vk.py                the same SPIR-V → <game>.dmvk, the Android app's bundle
```

The JSON names the entry point and what each index of the shader's argument buffer is. **V**, 12 hex digits, is a hash of the chain's sources, options and
tools (`tools/dmsh_chain.py`, `tools/dmsh_chain.lock`); the host has it in `nvn/dmsh_chain.h` and loads nothing else. After a change of the chain: build
`tools/dmsh_xlate`, `dmsh_chain.py --update-lock` or `--header`, `dmsh_build.py`, and the host.

What the translation relies on:

- uniform buffer slot r is constant section `c[3 + r]`; the shader's own constants are `c[1]`, zeros to 64 KiB;
- the handles of texture, sampler and image r are at `c[2][0x168 + 8r]`, `c[2][0x568 + 8r]`, `c[2][0x120 + 8r]` (game.json `nvn_c2`), the address of storage
  buffer r at `c[0][base + 16r]`, base 0x110 for vertex, 0x510 for pixel, 0x310 for compute shaders;
- the depth convention is the game's (game.json `depth_mode`), the window's origin is top left as in Metal; a compute shader's group size is at control
  +0x748.

## Tests

`tools/test.py gfx tex`. `tests/t_render.m` plays the game's part from NVN calls to pixels on the Mac's GPU; the others check pure functions (pacing,
layouts, formats) and the shader tools' output. The settings (`DM_FPS`, `DM_NVN_SHOT`, ...) are `host/config.h`'s.

`nvn/include/nvn.h` is a third party's (its licence is in the file); `nvn_tex.c` is ported from deko3d.
