# Development

What the code cannot say itself: where to look, the rules, and why things are as they are. Every file's first lines say what it does and how to use
it.

## Where things are

| Folder | Holds |
|---|---|
| `tools/` | The rewriter (`patch_nso.py`), the dump's extraction, disassembly, the test runner |
| `verify/` | The proof that a rewritten module does what the original does, without running the game |
| `host/` | The console for the game: loader, system calls, services. Its settings are one typed value, `host/config.h` |
| `gfx/` | NVN on Metal (`gfx/nvn/metal/`) and Vulkan (`gfx/nvn/vk/`), texture formats (`gfx/tex/`), the shader chain (`gfx/tools/`) |
| `games/manosaba/`, `engines/unity/` | The game's profile, its rewriter rules and its C code; the extraction of a Unity game's shaders |
| `ios/`, `android/` | The apps around the host; `ios/run.sh` and `android/run.sh` list their commands |
| `third_party/` | Code of others, see [CREDITS.md](CREDITS.md) |

A frame, from the game to the screen: `gfx/nvn/hle_nvn.c` records the game's calls as `command`s, one tagged union (`gfx/nvn/nvn_obj.h`);
`gfx/nvn/core/` replays a submission; `gfx/nvn/nvn_backend.h` is what Metal and Vulkan implement.

## Rules for the code

Compilers and linters hold them, in the CI: `-Wall -Wextra -Wswitch-enum -Werror`, and `pyproject.toml` for ruff and pyright.

- One way to do a thing. No switch between two implementations, no code for a case the game cannot reach, no measuring in the source beyond the frame
  rate line: that is for Instruments and Xcode's GPU capture.
- A variant is a tagged union, and a switch over its tag names every case and has no `default`.
- A Python function has at most 10 paths, 12 branches, 5 arguments and 50 statements, and says every type.
- A comment says a fact about the console, the game or the system, never what the next line does.
- The shader chain's files wait for the next chain change: its version is a hash over them, and a new one rebuilds 2,740 shaders.

## Rules for the documents

`tools/tests/t_docs.py` holds them.

- There are five, and each is of one kind: [README.md](README.md) the state, [SETUP.md](SETUP.md) steps, this file rules and reasons,
  [PLAN.md](PLAN.md) what is left, [CREDITS.md](CREDITS.md) the work of others. Each has a limit of words. To add, cut.
- What they name exists: files, links, settings, commands, plan items. So do the files that comments name.
- A fact stands in one place. What the code says stays in the code; what was done and measured is in the commit's message.

## A change

One plan item at a time, with a unit test that was seen to fail once. A batch is one commit, "Plan batch N", after:

1. `tools/test.py`, and `verify/regress.sh --fuzz` for a changed rewriter or rule. Those change the stamp that ties a product to its rewriter: build
   the products again.
2. `ios/run.sh ipa`; `make -C android lib test apk`, and with the phone connected `make -C android run-tests`.
3. The prologue and the first trial, scripted with `DM_KEYS` and `DM_NVN_SHOT`: the pictures of the batch before, and no line with `[red]`.
4. `tools/audit_public.py` on the staged files: the repository is public.

## Why it is so

- **One address space.** The GPU sees the game's memory pools at the CPU's addresses, without a copy, so only devices with unified memory can run
  this.
- **One queue, in order.** A sync object is a submission's number, and the GPU never waits for another queue.
- **Metal's classic API.** It orders passes and copies itself. The Metal 4 backend it replaced, with its merged and deferred passes, was no faster on
  the Mac.
- **A texture is its storage.** Texture objects over the same memory, format and shape are one Metal texture. The game streams pictures in without a
  call, so 256 samples of the storage are compared once a submission.
- **Depth that every pass clears lives in tile memory.** It saves 300 to 570 MB in a trial on the Mac.
- **Every draw sets everything.** Metal drops what repeats; tracking it here would cost more code than it saves time.
- **250 of NVN's 534 functions.** The game's code reaches no others. 16 of the 250 were never called and say so in red.
- **The platform stays a Switch.** Unity's `Platform.IsConsole` also chooses the asset catalog and the save's configuration, so only the callers that
  hide a button are cut (`games/manosaba/rules.py`).
- **The host has stacks of its own.** A guest thread's can be 4 KiB (`host/runtime/hstack.S`).

## Measuring, and traps

- A phone gives full speed for about a minute, then one power budget for CPU, GPU and memory. Judge the rate after that minute, builds in turn, each
  after a rest, three runs each. At a held frame rate saved work shows as a lower clock, not as fewer milliseconds.
- A kill for memory on iOS leaves no crash report. `sudo /usr/bin/log collect --device-udid <UDID> --start '<date time>' --output kill.logarchive`,
  then look in it for `killed by jetsam`.
- One game at a time on a Mac: two at once have panicked the kernel.
- Exit code 142 is `DM_WATCH` ending the run. Make compares times: two edits within a second can skip a build.
- In the game: R fast-forwards (Options → 文本快进模式 → 全部 for unread text), X opens the menu, Y the encyclopedia, B hides the text. In chapter 1 the first
  option of the first two choices ends the game, and so does the second at Noah's room and in the shower room.
