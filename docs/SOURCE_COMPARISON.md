# Source comparison

## Result and reference

**CONFIRMED: the distributions contain the same main-game executable, engine and shipped game assets, but are not identical installation trees.** This conclusion is byte-based, not inferred from directory names, timestamps or version labels. Every common `Game/` file is identical (42 files); no common game file differs. The setup adds one DirectX helper DLL and omits six preinstalled user-state files.

Use `Suepercan_Win_TR_pre-installed/SuperCan/Game` as the reverse-engineering reference, as requested by the project Goal: it is directly accessible and carries existing user-state examples. Keep its six `User/*.gen` files as separate state evidence, not pristine defaults. The extracted setup supplies an independently validated comparison and a separate clean-install asset reference. Do **not** merge the two trees or copy the setup-only DLL into the reference. Matching packaged assets does not establish gameplay behavior or a working native port.

## Measured inventories

The actual inputs are directories, not archives:

| Inventory root | Files | Sum of file sizes (bytes) |
| --- | ---: | ---: |
| `Suepercan_Win_TR_pre-installed/` | 116 | 441,289,776 |
| `Suepercan_Win_TR_Setup/` | 1 | 376,969,574 |
| `analysis/setup/app/` (extracted) | 112 | 446,371,355 |

The setup directory contains only `supercan_setup.exe`; its SHA-256 is `68261336f62416224acf9de74d34a9f6593e35d69155094f4c337b12a4c0c6a5`.

Exact path comparison uses `SuperCan/` stripped from the preinstalled inventory and the extracted `app/` root. It does **not** silently normalize collision names:

| Comparison | Preinstalled files | Extracted files | Identical common paths | Changed common paths | Preinstalled-only | Extracted-only |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Application roots | 116 | 112 | 108 | 1 | 7 | 3 |
| `Game/` roots | 48 | 43 | 42 | 0 | 6 | 1 |

### Every discrepancy

- **Preinstalled-only game files:** `User/oyuncu_d0.gen` (507 bytes), `oyuncu_d1.gen` (490), `oyuncu_d2.gen` (516), `oyuncu_d3.gen` (497), `oyuncu_d4.gen` (490), and `oyuncu_ga.gen` (206): 2,706 bytes total. Their formats and meanings require independent analysis; absence from the installer does not establish their default values.
- **Setup-only game file:** `d3dx9_30.dll`, 2,388,176 bytes, SHA-256 `5edeed79f2359527a55b8189cfa8b9b121cd608d44eead905a0f3436938ad532`. The preinstalled uninstall log mentions this path although the current preinstalled tree lacks the file. That record is not proof it is required by the main executable.
- **Changed common application file:** `unins000.dat`: preinstalled 8,867 bytes, SHA-256 `94de1a33874d3a651d7611fdcb5c34d2a47e303a2b06dd1de487484e90593a0d`; setup payload 8,784 bytes, SHA-256 `09caf5c9d7e2c70186f7921df41ced51e0c97e1ce18629d7254547c1916e2076`. They contain different historical install paths (`C:\Sobee\SuperCan` versus `D:\Games\SuperCan`). This is uninstall bookkeeping, not a changed engine or asset.
- **Extractor collision artifacts:** the installer lists two entries targeting `app/SuperCan_Oyna.exe`. Strict `--collisions error` rejects this. Extraction used `--collisions rename-all`, yielding `SuperCan_Oyna.exe$0` and `$1`. Both are 2,696,192 bytes and match preinstalled `SuperCan_Oyna.exe` exactly: SHA-256 `0fd8e0d2b295ab4539b328b50c11604b5cf09382d932a031c08b6ede92f1b0cf`. Thus one preinstalled-only and two extracted-only paths in the table are naming artifacts, not three different launchers. Neither a rename nor an overwrite was hidden in the manifests.

The 5,081,579-byte extracted-tree excess is exactly one extra collision copy (2,696,192) plus the added DLL (2,388,176), minus absent state (2,706), minus the uninstall-log size difference (83). Empty directories have no SHA-256 manifest entry: the extractor additionally declares `app/Ekran_Goruntuleri/` and an empty `app/Game/User/`.

## Executables, DLLs, assets and defaults

PE `RT_VERSION` resources were read as data with the Python tool. Version resources are labels; the comparison conclusion uses full-file SHA-256, including executable overlays. All examined Windows PE files identify machine `0x014c` (i386).

| File | Resource version | Comparison |
| --- | --- | --- |
| `Game/supercan.exe` | No `RT_VERSION` resource | Identical, 2,379,586 bytes; SHA-256 `aa91bd3b6d5ef81d82e4748c14e18a260e6090998b1ad3698dbd7a34ebb0c3b4` |
| `Game/acknex.dll` | 8.2.0.0; `Gamestudio`, `A8 Engine` | Identical; SHA-256 `83b39f0e1136b5d4664036f1b5360ece041a51b5c1ab417e4ec82cd8b3bc71d3` |
| `Game/NxCharacter.dll`, `PhysXCooking.dll`, `PhysXLoader.dll` | 2.8.3.21 | Identical individually |
| `Game/fmod.dll` | 3.7.5.0, string `3.75` | Identical |
| `Game/d3dx9_42.dll` | 9.27.952.3001 | Identical |
| `Game/d3dx9_30.dll` | 9.12.589.0 | Setup only |
| `lua51.dll` | 5.1.4.0 | Identical |
| `SuperCan_Oyna.exe` (including both extracted collision copies) | 1.0.0.4 | Identical bytes |
| `update_menu.exe` | File 1.0.0.1; product 1.0.0.4 | Identical bytes |
| `Driver/PhysX_9.10.0513_SystemSoftware.exe` | 9.10.513.0; string `9.10.0513` | Identical bytes |

Other shared engine/wrapper DLLs and diagnostic executables are also identical. `acknet.dll`, `ackphysX.dll`, `color.dll`, `fmod3Wrapper.dll`, `lua5.1.dll`, `test_grafik.exe`, and `test_shader.exe` have no parsed version resource; do not assign them a guessed version. Complete parsed metadata is in `analysis/source-comparison.json`.

- All **24** `Game/Data/*.gen` packages (383,585,835 bytes total), `Game/acknex.wdf`, and the sole loose `Game/Video/Sobee_Studios.wmv` (773,443 bytes) match exactly.
- `supercan.wdl` (1,041 bytes) and `test_grafik.wdl` (776 bytes) match exactly. They select resource packages and shader/texture quality by `defGKT`, `defGPQ`, `defGSQ`, and `defGTQ` branches. They do not define a standalone persisted graphics or language default.
- No loose `.ini`, `.cfg`, `.conf`, or `.txt` configuration file was found in the preinstalled inventory. The shared updater document `supercan_files.xml` is identical; it is an updater file list, not a complete filesystem/SHA-256 provenance manifest.
- Both help HTML files and launcher resources match exactly. HTML declares `windows-1254` and contains Turkish text/`lang=tr`; launcher PE descriptions are Turkish. The current installer has **one** language, `turkish: Türkçe`, so Turkish is its only install-language choice. A runtime language setting inside packaged code/assets or the preinstalled user files has **not** been decoded; no additional default-language value is asserted.

## Manifests and reproduction

`tools/validation/source_inventory.py` uses the Python standard library. Inventories recursively hash regular files, sort by exact forward-slash relative path, and record sizes and lowercase SHA-256. It rejects symlinks, special files, nonportable/control-character paths, Windows device names and case-insensitive path collisions, and refuses output inside an input root. It detects a source file changing during its hash. It neither extracts nor runs Windows code.

| Manifest / matching JSON size inventory | Relative-path root |
| --- | --- |
| `docs/manifests/preinstalled.sha256` / `.json` | `Suepercan_Win_TR_pre-installed/` |
| `docs/manifests/setup.sha256` / `.json` | `Suepercan_Win_TR_Setup/` |
| `docs/manifests/setup-payload.sha256` / `.json` | `analysis/setup/app/`, retaining `$0`/`$1` collision names |
| `docs/manifests/game-preinstalled.sha256` / `.json` | `Suepercan_Win_TR_pre-installed/SuperCan/Game/` |
| `docs/manifests/game-setup.sha256` / `.json` | `analysis/setup/app/Game/` |

The Game manifests include the original executable and DLLs **for source identity**. They are not permission to copy those binaries into a native imported asset directory. They are local known-build reference data, not an authenticated update mechanism. Original binaries, extracted assets and downloaded tools stay outside versioned deliverables; only code, documentation and metadata/hashes may be published.

After native extraction described in [INSTALLER_ARCHITECTURE.md](INSTALLER_ARCHITECTURE.md), regenerate all five manifests, size inventories and the exact comparison:

```sh
python3 tools/validation/source_inventory.py compare \
  Suepercan_Win_TR_pre-installed Suepercan_Win_TR_Setup analysis/setup/app
```

An independent inventory can be generated with:

```sh
python3 tools/validation/source_inventory.py inventory ROOT inventory.json --manifest inventory.sha256
```

The consumer-boundary self-check is available for the integration owner:

```sh
python3 tools/validation/source_inventory.py self-check
```

The actual comparison/inventory command and native extraction were exercised. No build, lint, formatter or self-check was run by this worker. Installer script/actions and the important distinction between packaged historical uninstall records and the current installer are documented separately.
