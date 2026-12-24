# engines/unity: the shaders of a Unity game

```sh
pip install --no-deps -r engines/unity/requirements.txt
python3 engines/unity/shader_extract.py <RomFS>/Data <ExeFS>/main $DM_ROOT/<workspace.shader_capture>
```

reads every Switch shader from the game's files (Addressables bundles, `*.assets`, `Resources/unity*`, and those embedded in `main`) and names each
by the key the host computes for what the game passes to NVN. manosaba has 2,740 vertex, pixel and compute shaders; the translator knows no other
stages. Next: `gfx/tools/dmsh_build.py` ([PORTING.md](../../PORTING.md)).

What else a Unity game needs, found on manosaba (Unity 6000.0.72f1; the cuts are in `games/manosaba/rules.py`):

- **Touch**: Unity compiles the player settings into a row of constant functions at the start of `main`. The Input System makes a touchscreen only when
  the one for touch returns 1.
- **Console-only screens**: the game asks `Platform.IsConsole` and hides buttons the console has keys for. Change the callers that matter, not the
  platform: it also selects the asset catalog and the save's configuration.
- **Code**: IL2CPP in `main`, its metadata in `Data/Managed/Metadata/global-metadata.dat`; Il2CppInspectorRedux gives a dump with `main`'s offsets.
