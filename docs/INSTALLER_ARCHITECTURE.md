# Installer architecture and native extraction

## Identification and evidence levels

**CONFIRMED:** the only setup-distribution file is `Suepercan_Win_TR_Setup/supercan_setup.exe`, a Windows PE32/i386 executable of 376,969,574 bytes. SHA-256: `68261336f62416224acf9de74d34a9f6593e35d69155094f4c337b12a4c0c6a5`.

The wrapper is **Inno Setup**. Native `innoextract 1.9 --data-version` reports the embedded signature **5.5.7**, while full `--info`/listing/extraction successfully parses the setup-data layout as **5.6.0**. These are not contradictory game version numbers. [Upstream `version.cpp`](https://github.com/dscharrer/innoextract/blob/1.9/src/setup/version.cpp) explicitly marks 5.5.7 ambiguous with a modified 5.5.7 or 5.6.0 layout; [the loader retry logic](https://github.com/dscharrer/innoextract/blob/1.9/src/setup/info.cpp) selects the layout that parses without errors/warnings. Both actual outputs are retained in `analysis/setup/installer-data-version.log` and `installer-info.log`.

The actual setup main header contains `AppName=SüperCan`, `AppVersion=1.1`, publisher `Sobee Studios`, default directory `C:\Sobee\SuperCan`, group `(Default)`, and AppId `{{113A8E94-856E-442D-95C6-B0C9FEEFDE77}` (the doubled opening brace is Inno syntax). Its PE fixed file/product version is `0.0.0.0`; its string `ProductVersion` is `1.1` followed by padding. None of these establishes a main-game executable version. Full-file comparison independently establishes the matching game build in [SOURCE_COMPARISON.md](SOURCE_COMPARISON.md).

**HIGH CONFIDENCE:** this setup packages a previously installed application tree rather than reconstructing all actions of the historical installer. It ships `unins000.exe` and `unins000.dat`; the latter contains historical `D:\Games\SuperCan` paths and a different AppId uninstall key. The current setup header has no compiled script or explicit registry entries, unlike the older uninstall-log evidence. This distinction is essential: a packaged uninstall log is not the current setup's installation script.

## Compression and independently parsed main header

The packaged extractor's release CLI does **not** expose compression/option flags; `--info` only provides languages, GOG ID and password status. To avoid guessing compression from bootstrapper strings, the original setup header was additionally inspected as data using the [innoextract 1.9 parser sources](https://github.com/dscharrer/innoextract/tree/1.9), commit `81fd9b95b76ee5115ce116bfdbc3bc6b887b809d`. Those source files and hashes are retained under ignored `analysis/tools/innoextract/parser-source/` and in `analysis/setup/installer-header-evidence.json`.

Actual checked offsets and results:

- Loader table at file offset **52,744** has CRC32 **c57d796d**, independently matched before using its offsets.
- Actual setup-data header starts at **376,715,774**, not the earlier signature string embedded in the bootstrapper.
- First metadata block starts at **376,715,838** after the 64-byte setup signature. Its block-header CRC32 is **e0181373** and was matched; stored size is **7,287 bytes**. Both 4,096-byte-framed chunk CRC32 values were checked.
- Metadata compression is **LZMA1**, decoded with a **2,097,152-byte metadata dictionary**. The decoded primary stream is **54,492 bytes**, SHA-256 `73c8a2e503df382f7086850d2d71fe7625ffc993056fc71ab4ddc29f26731fbd`.
- The main header's **payload compression enum is 3**, mapping to **LZMA1**, not LZMA2, in `stored_compression_method_3` in [upstream `header.cpp`](https://github.com/dscharrer/innoextract/blob/1.9/src/setup/header.cpp). This is the declared payload method; the metadata dictionary size above is not asserted as every payload chunk's dictionary.
- The setup is **not passworded**, has `EncryptionUsed=false`, one language `turkish: Türkçe`, and no GOG game ID. Header strings decode as Windows-1254; the language name is stored separately as UTF-16.

The decoded-header digest should be taken directly from `analysis/setup/installer-header-evidence.json`; the source setup hash and all actual extracted-file hashes are the permanent provenance anchors. The primary header binary is retained only under ignored `analysis/setup/setup-header-primary.bin`.

## Actual declared installation actions

The CRC-verified header contains:

| Record kind | Count |
| --- | ---: |
| Languages / custom messages | 1 / 12 |
| Tasks / explicit directories | 1 / 2 |
| File records / data entries | 113 / 111 |
| Icons | 2 |
| INI entries / explicit registry entries | 0 / 0 |
| Delete / uninstall-delete entries | 0 / 0 |
| Run / uninstall-run entries | 1 / 0 |
| Compiled code | **0 bytes** |

Counts describe serialized records, not the count of distinct output paths. Native extraction materialized **112 files**, including two collision-preserving launcher copies.

The single run record is structurally parsed at decoded-primary-header offset **26,195** and ends at **26,324**, immediately before a wizard-image count of one and a valid BMP blob. It targets **`{app}\SuperCan_Oyna.exe`**, has empty parameters, working directory and conditions, description `{cm:LaunchProgram,SüperCan}`, show command 1, and `NoWait`. Actual flags: `PostInstall=true`, `SkipIfSilent=true`, `RunAsOriginalUser=true`, `Unchecked=false`; `ShellExec`, `SkipIfDoesntExist`, `SkipIfNotSilent`, `HideWizard`, `Bits32` and `Bits64` are false. **No Windows launch action was executed.**

Important actual options:

- `PrivilegesRequired` byte 2 maps to **administrator**; the native extraction does not grant privileges or install anything system-wide.
- `create_uninstall_registry_key=yes`, `uninstallable=yes`: Inno's automatic uninstall bookkeeping is enabled despite zero explicit `[Registry]` records.
- `CreateAppDir=true`; prior app directory/group/tasks/language are reused when the Windows installer runs.
- `ChangesAssociations=false`, `ChangesEnvironment=false`; zero explicit registry/INI records and zero compiled code. **No file-association or configuration-generation action is established in this current setup.** This does not prove the game/launcher never accesses the registry at runtime.
- `CloseApplications=true`, `RestartApplications=true`, `ForceCloseApplications=false`; filter `*.exe,*.dll,*.chm`. `AlwaysRestart=false`, `UninstallRestartComputer=false`, `RestartIfNeededByRun=true`.
- `Password=false`, `EncryptionUsed=false`, `SignedUninstaller=false`, `SetupLogging=false`, `DisableStartupPrompt=true`, `DisableWelcomePage=true`.
- Directory page byte 0 is automatic; program-group page byte 2 disables that page. The language-dialog byte 0 is yes and language-detection byte 0 is UI-language based. Only Turkish is available regardless.

All 48 decoded flag values, their serialized bytes `c341f7a81e7c`, scalar byte values, header strings, counters and run-entry fields are captured in `analysis/setup/installer-header-evidence.json`. This is static header parsing, **not recovery of an original `.iss` installer script**.

### Historical uninstall evidence is separate

Both supplied application trees contain an older Inno uninstall log. Strings in these files identify `IFPS`, `FXCODECREGISTER`, `REGISTERSERVER`, `{sys}\OggDS.dll`, system32 `ogg.dll`, `vorbis.dll`, `vorbisenc.dll`, `OggDS.dll`, Start Menu/Public Desktop paths, `Software\Sobee\Supercan`, and an uninstall key ending in `F5D69511-3E5F-4515-8E47-627DE7FF0A20_is1`. The preinstalled log names `C:\Sobee\SuperCan`; the payload's log names `D:\Games\SuperCan`.

**CONFIRMED:** these strings exist in packaged historical uninstall records. **UNKNOWN:** the precise old registry values, script control flow, original codec install conditions and original installer settings. They were not promoted into claims about the current setup. Its payload listing contains only `app/` files, not system32 codec destinations. `analysis/setup/packaged-uninstall-evidence.json` records the static observations.

The payload includes `Driver/PhysX_9.10.0513_SystemSoftware.exe` and local PhysX DLLs, plus `Game/d3dx9_30.dll` and `d3dx9_42.dll`. Help HTML documents DirectX 9.0c and NVIDIA PhysX prerequisites. **The current single run record does not invoke the PhysX redistributable.** It was not executed. No independent DirectX installer or codec payload was present in the extracted listing. No claim is made that extracting these files satisfies Windows runtime dependencies.

## Native extractor provenance and extraction safety

The extractor was downloaded and unpacked privately, without root or system package installation:

- Package source: [CachyOS innoextract 1.9-17.1 x86_64_v3 package](https://mirror.krfoss.org/cachyos/repo/x86_64_v3/cachyos-extra-v3/innoextract-1.9-17.1-x86_64_v3.pkg.tar.zst).
- Package size **238,051 bytes**; SHA-256 **`86b27e1cdd9455f6d753aff93f628d812f0ce2cc81f0bedd57edb096f862a129`**.
- Binary: `analysis/tools/innoextract/usr/bin/innoextract`; reported version **1.9**, supported setup data 1.2.10–6.0.5.
- Package dependencies: `boost-libs`, `xz`. Direct ELF dependencies: `liblzma.so.5`, `libboost_iostreams.so.1.92.0`, `libboost_filesystem.so.1.92.0`, `libboost_program_options.so.1.92.0`, `libstdc++.so.6`, `libm.so.6`, `libgcc_s.so.1`, `libc.so.6`. All resolved against the existing host libraries; no replacement libraries were installed.
- **Provenance limit:** HTTPS source and local SHA-256 were captured; no detached package signature was verified. This is not an authenticated updater trust chain.

Before unpacking, all **17 package members** were inspected: no unsafe names, links, special/unsupported entries or existing targets. Before installer extraction, all **114 listed output paths** (112 files plus two explicit directories) were checked for absolute/drive-qualified/backslash/traversal paths, casefold collisions after renaming, file/directory conflicts, existing targets and symlink ancestors. The initial strict collision listing intentionally returned code 2 for the duplicate launcher destination; no overwrite extraction was performed. Successful extraction used **`--collisions rename-all`**, preserving both equal launcher copies as `$0` and `$1`.

Actual extraction returned **0**, ended in `Done.`, and produced the measured hashes in `docs/manifests/setup-payload.sha256`. Original source files were read only. Neither the installer, uninstaller, bundled redistributable nor game was executed; no Wine/Proton was used.

For a fresh, absent output tree (do not overwrite the evidence tree):

```sh
analysis/tools/innoextract/usr/bin/innoextract --color=0 --progress=0 \
  --list --list-sizes --list-checksums --collisions rename-all \
  Suepercan_Win_TR_Setup/supercan_setup.exe
# Validate all listed paths before extracting into a fresh private staging directory.
analysis/tools/innoextract/usr/bin/innoextract --color=0 --progress=0 \
  --extract --collisions rename-all --no-extract-unknown \
  --output-dir analysis/setup-fresh \
  Suepercan_Win_TR_Setup/supercan_setup.exe
```

The concrete successful invocation used `analysis/setup` as the absent output tree, yielding `analysis/setup/app`. Full acquisition/extraction command evidence is in `analysis/setup/extraction-provenance.json`, `path-safety.json`, `installer-list-renamed.log`, `installer-extract.log`, and `analysis/tools/innoextract/{package-members,dependencies,elf-dynamic,help,version}.log`. Package hash is also recorded in `package.sha256`.

## Remaining unknowns

- Original pre-repack installer script and its exact registry/codec actions; the current setup's serialized header is not that script.
- Runtime registry requirements and default graphics/language state hidden inside launcher resources, compiled game code or user-state files.
- Actual Windows install/uninstall outcomes, including collision resolution and automatic uninstall bookkeeping: not exercised.

These unknowns do not block native extraction or the byte-exact build comparison. They do block claims that installation semantics or runtime behavior have been reproduced.

## Supplied PhysX redistributable: private native extraction

The bundled `Driver/PhysX_9.10.0513_SystemSoftware.exe` was additionally examined for **original-reference analysis only**. Its full size is **34,013,024 bytes**, SHA-256 `449ad1fd72e9ceb6738a921fd803d3da1671048e49b0f4248fa7bb9bde3a4732`. PE `.WISE` virtual size **33,950,591** is a section measurement, not the full file size.

**CONFIRMED:** installed native **cabextract 1.11** directly recognizes embedded Microsoft Cabinet files in this Wise executable. `cabextract --list` lists the actual Cabinet members, including `PhysXCore.dll.<MSI-GUID>` and `NxCooking.dll.<MSI-GUID>`. No custom Wise framing, decryption, Windows execution or licensing bypass was required. The Wise installation script and MSI installation actions were not executed or reconstructed.

This is documented native Cabinet behavior, not a guessed Wise format: [cabextract](https://www.cabextract.org.uk/) accepts executable files containing cabinets; [its source](https://github.com/kyz/libmspack/blob/master/cabextract/src/cabextract.c) calls the [libmspack Cabinet search/parser](https://github.com/kyz/libmspack/blob/master/libmspack/mspack/cabd.c) over the input and extracts selected validated Cabinet members.

`tools/validation/extract_physx_reference.py` pins the supplied source hash/size, validates the native Cabinet listing's filtered flat DLL/GUID names, rejects collisions/unsafe names/source-directory output/existing destination/symlink destination ancestors, restricts output to the repository's private `analysis/` tree, extracts with native cabextract into private staging, matches all output paths and sizes to the listing, and captures SHA-256 plus PE version resources before activation:

```sh
python3 tools/validation/extract_physx_reference.py \
  Suepercan_Win_TR_pre-installed/SuperCan/Driver/PhysX_9.10.0513_SystemSoftware.exe \
  analysis/reference/physx
```

The exercised invocation returned zero and extracted **60 DLLs, 82,620,296 bytes** under ignored `analysis/reference/physx/payload/`. Raw MSI Cabinet identifiers were preserved; they are **not** asserted as installed directory names. Evidence is in `analysis/reference/physx/{cabinet-list.log,extraction.log,provenance.json,payload.sha256}`.

| Raw Cabinet member | Architecture / actual file version | Size | SHA-256 |
| --- | --- | ---: | --- |
| `PhysXCore.dll.B475FE6B_CFD7_3DAD_AD27_058EDC10A03C` | i386 / **2.8.3.37** | 3,032,416 | `8768aade3d87fa1e782f445554582d88b62f2a2fb6070ed616fa8bb64b6f9e85` |
| `NxCooking.dll.B475FE6B_CFD7_3DAD_AD27_058EDC10A03C` | i386 / **2.8.3.37** | 361,824 | `fd5d8ad74b8d4dcf5ad4814622c9d14569b678a2eb5a803440fb3a241f21cd6f` |
| `PhysXCore64.dll.25459867_D5E7_32F7_9C7A_5EFF02A207F6` | AMD64 / **2.8.3.37** | 4,470,112 | `c715687fed2aa49459dcae02d7208cc8c5ea6a12289a71e500fe12ae50a9e909` |
| `NxCooking64.dll.25459867_D5E7_32F7_9C7A_5EFF02A207F6` | AMD64 / **2.8.3.37** | 457,568 | `161628dba6fc838f763038d41f1e950cde6486ff5f387f221acd3657c2f8989a` |

The runtime core/cooking version **2.8.3.37** differs from the supplied game's loader/cooking wrapper resources **2.8.3.21**. No version number was substituted and no compatibility or successful SDK initialization is claimed. Other legacy versions in the cabinet are individually identified in the provenance JSON.

### Code-confirmed PhysXLoader lookup

The bridge's Ghidra export `analysis/ghidra/exports/ackphysX.dll/decompiled/1000ff30.c` requests `NxCreatePhysicsSDK(0x02080300, ...)`, i.e. SDK **2.8.3**, independently of resource patch revision. The Ghidra owner subsequently exported the supplied loader's actual lookup functions; their behavior was cross-checked with x86 `objdump` instruction ranges. This replaces the earlier strings-only inference. Evidence is consolidated in `analysis/reference/physx/loader-lookup.json`; raw static strings remain in `loader-search-strings.json`.

**Registry contract:** `10001060.c` calls `RegOpenKeyExA` with hive **HKEY_LOCAL_MACHINE** (`0x80000002`), access **`0x20219` = `KEY_READ | KEY_WOW64_32KEY`**, then queries **`PhysXCore Path`** and accepts only returned type **1 (`REG_SZ`)**. The lookup is explicitly the **32-bit registry view**, not inferred from process architecture. It does not expand environment variables or accept `REG_EXPAND_SZ`.

For a previously unloaded core, `100010d0.c` attempts these in order, stopping after a successful module load:

1. Gated local/default-search `LoadLibraryA("PhysXCore.dll")`, only if helper `100016c0` returns a matching six-byte comparison.
2. `HKLM` 32-bit `Software\NVIDIA Corporation\PhysX\Runtimes`, value `PhysXCore Path`: append **`\v2.8.3\PhysXCore.dll`** to the returned root.
3. `HKLM` 32-bit `Software\Ageia Technologies`, same value and appended suffix.

`10001000.c` formats `\v%s.%s.%s\` from SDK version bytes `[31:24]`, `[23:16]`, `[15:8]`; disassembly of `NxCreatePhysicsSDK` at `10001350` proves the requested SDK value is forwarded into the path routine. The fourth version byte is not part of this directory name. A cached core module is reused without repeating the lookup.

Cooking helper `10001210.c` uses the same gate, ordered keys, root and version suffix. For SDK **2.8.3**, the filename is **`PhysXCooking.dll`**; only SDK values below `0x02050000` use `NxCooking.dll`. Consequently the recovered x86 Cabinet member named `NxCooking.dll.B475FE6B_CFD7_3DAD_AD27_058EDC10A03C` must have the private runtime alias **`PhysXCooking.dll`**, alongside **`PhysXCore.dll`**, under **`<PhysXCore Path>\v2.8.3\`**. Both recovered members are PE i386, not their separate AMD64 alternatives.

The local gate is **not** a ordinary DWORD enable switch: `10001590.c` reads `HKLM` 32-bit `Software\AGEIA Technologies\`, value **`enableLocalPhysXCore`**, without enforcing a registry type. `100016c0` compares six queried bytes against helper `10001600`'s six adapter-address bytes from `GetAdaptersInfo` (the last returned adapter is retained; API failure yields ASCII `AGEIA` plus NUL). The query success return is ignored and its output buffer is not initialized, so absent/failed query does not establish a reliable default boolean. No local-gate value was manufactured or modified.

**Required imported dependency:** actual PE import parsing of the recovered x86 2.8.3.37 core lists `KERNEL32.dll`, **`cudart32_30_9.dll`**, `WSOCK32.dll` and `USER32.dll`; `NpCreatePhysicsSDK` is present in its export table. The paired cooking DLL imports `KERNEL32.dll` and `WSOCK32.dll`. Evidence is `analysis/reference/physx/runtime-abi.json`. The source Cabinet member for CUDA is `cudart32_30_9.dll.3519F62D_1F72_101B_B1DB_834CDCF298A9`, **i386**, **290,408 bytes**, SHA-256 **`08c137f66758b6c342c0dd32fa45e8fc8c9f0c287997e46e515610c2aa84d0ed`**. It needs alias **`cudart32_30_9.dll`** on the parent's private application DLL search path. Loading the core by full path does not itself prove its directory will satisfy imported-DLL search. Dynamic additional dependencies are not ruled out by the import table.

These are static, code-confirmed lookup requirements, **not** observed SDK/scene initialization. The parent owns any private-prefix copies/registry configuration and reference execution; compatibility of patch revisions remains unconfirmed until that runtime evidence exists.

Extractor trust source: existing `/usr/bin/cabextract`, SHA-256 `10870ceade058430a164a197f33915d131ac5ca6e7b91ef7eafbec9ac7a2edbf`. `pacman -Qi cabextract` reports CachyOS `cabextract 1.11-3.1`, repository `cachyos-extra-v3`, and package database validation `Signature`; that is recorded package-manager metadata, not a new independent signature verification. No new dependency was installed.

No EULA acceptance, installer execution, registry edit or private-prefix runtime launch was performed by this extraction worker. These recovered Windows libraries must remain **private analysis inputs**, never dependencies/assets of the native release. A null `NxScene` fault in the original reference does not prove a missing runtime: SDK load failure and scene-creation failure remain different causes until separately observed.

The parent integration owner subsequently ran the extraction listing-boundary self-check and reported **passed**. This worker did not run that check, builds, linters or formatters:

```sh
python3 tools/validation/extract_physx_reference.py --self-check
```

### Parent-observed original-reference progress

After the code-confirmed lookup recovery, the parent staged only ignored private sandbox copies: an HKLM **32-bit `REG_SZ`** `PhysXCore Path` root of `Z:\work\physx\runtime`, the `v2.8.3` runtime aliases above, and the CUDA DLL in the private application's `Game` directory. No supplied source files were changed, no installer/EULA was run or accepted, and no local-enable/offline/authentication guard was patched.

The parent's **20-second bounded normal setup-launcher reference run** provides direct module-load evidence in `analysis/reference/physx-launcher.log`:

- Line **6843** loads native `Z:\work\setup\Game\cudart32_30_9.dll` at **`06810000`**.
- Line **6844** loads native `Z:\work\physx\runtime\v2.8.3\PhysXCore.dll` at **`0E560000`**.
- Lines **8137–8138** record teardown/unload of those same two native modules.

**CONFIRMED module-load boundary:** the supplied loader successfully located and loaded the privately staged original x86 core and its imported CUDA DLL. **Parent-observed GUI/benchmark progress:** the normal launcher showed the offline-update notice stating the game can be played while login/scores need an update; the earlier original benchmark's null-scene crash dialog was not observed in that bounded attempt. The parent reported no `Unhandled`/`code=c0000005` event in that run and is continuing normal offline GUI observation under the private Xvfb sandbox.

These observations **do not prove** a successful `NxCreatePhysicsSDK` return, creation of a non-null `NxScene`, a completed original benchmark, measured gameplay/physics parity or renderer correctness. Module loading and absence of the earlier dialog alone are not scene-initialization or patch-version compatibility evidence. No successful native-game or native-release dependency claim follows from this Windows-reference analysis.
