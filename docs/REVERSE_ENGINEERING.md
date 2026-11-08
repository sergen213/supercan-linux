# Reverse-engineering evidence and reproduction

## Scope and handling

This investigation uses **Ghidra 12.1.2** as the primary static analyzer. The original inputs are immutable. It does not patch the launcher guard, change engine locking, crack the launcher project, execute recovered code, or run Windows gameplay. Reference Windows startup experiments, if any, belong to the integration task and are distinct from this static evidence.

Original executables, DLLs, decoded application code, archive payloads, Ghidra databases and decompilation are copyrighted local analysis material. They remain under the source distributions or ignored `analysis/`; **do not commit or redistribute them**. The checked-in Java/Python analysis tools and address/format documentation contain no original executable code.

## Actual project

The persistent project is **`analysis/ghidra/project/SuperCan.gpr`**, with its sibling `SuperCan.rep` database. Successfully imported and saved programs:

- `supercan.exe`: PE32/i386; base `0x400000`; entry `0x4012c9`.
- `acknex.dll`: PE32/i386; base `0x10000000`; entry `0x1015b991`.
- `ackphysX.dll`: PE32/i386; base `0x10000000`; entry `0x100138c4`.
- `supercan-overlay.bin`: the actual decoded application image, analyzed at **synthetic base zero**; original `main` is decoded-image offset `0x5bb0bd`. This base is not an original runtime VA.
- `PhysXLoader.dll`: supplied PE32/i386 runtime-discovery bridge, saved separately to recover its actual registry/path loading behavior.

DLL addresses are always module-qualified because these DLLs share the preferred base `0x10000000`. Ghidra also inspected available dependent DLLs to resolve exported names but did **not** save all those libraries as independent analyzed project programs. Missing Windows SDK DLLs are unresolved external libraries, not fabricated implementations.

The supplied engine identifies itself as **A8 Engine 8.20.1 / May 12 2011**. Its import table confirms D3D9/D3DX and Win32 APIs; the PhysX bridge requests SDK version `0x02080300` (PhysX 2.8.3). The compiled application is not in the starter's mapped `.text` alone.

## Repeatable tools

Run from the repository root. These are analysis commands, not native gameplay launch commands.

```sh
mkdir -p analysis/ghidra/project
ghidra-analyzeHeadless analysis/ghidra/project SuperCan \
  -import Suepercan_Win_TR_pre-installed/SuperCan/Game/supercan.exe \
  -import Suepercan_Win_TR_pre-installed/SuperCan/Game/acknex.dll \
  -import Suepercan_Win_TR_pre-installed/SuperCan/Game/ackphysX.dll \
  -import Suepercan_Win_TR_pre-installed/SuperCan/Game/PhysXLoader.dll \
  -scriptPath tools/ghidra \
  -postScript ExportEvidence.java analysis/ghidra/exports \
  -postScript ExportVtables.java analysis/ghidra/exports
```

The compiled-image workflow reuses the recovered LZSS decoder, checks that the supplied EXE/DLL author identity matches, and refuses existing output or source overlap. This does not relock the engine or remove a launcher/protection check. On a fresh private analysis tree:

```sh
python3 tools/ghidra/decode_application.py \
  Suepercan_Win_TR_pre-installed/SuperCan/Game \
  analysis/assets/supercan-overlay.bin
ghidra-analyzeHeadless analysis/ghidra/project SuperCan \
  -import analysis/assets/supercan-overlay.bin \
  -loader BinaryLoader -loader-baseAddr 0x0 \
  -processor x86:LE:32:default -cspec windows \
  -scriptPath tools/ghidra \
  -preScript RecoverOverlay.java analysis/ghidra/exports/supercan-overlay.bin \
  -postScript ExportEvidence.java analysis/ghidra/exports 005bb0bd
```

The observed decoded-image SHA-256 is `964e8d7007d7c0bf715bb6b0e03316bd2975c46fdc1adb963e92d94359ea848d`. `RecoverOverlay.java` follows the engine's packed function table, validates ranges/table consumption, and seeds 857 original function names. The raw image's first JMP independently reaches the table's `main` at `0x5bb0bd`. It does not execute the image or claim to resolve all import/global relocation.

Use the import command for a **new project**; existing imports deliberately do not overwrite source programs. To refresh reviewed annotations, exports and decompilation in the existing saved project:

```sh
ghidra-analyzeHeadless analysis/ghidra/project SuperCan \
  -process '*' -noanalysis -scriptPath tools/ghidra \
  -postScript ExportEvidence.java analysis/ghidra/exports \
  -postScript ExportVtables.java analysis/ghidra/exports
```

To request additional decompilation, append original addresses to `ExportEvidence.java` after the output directory; code addresses select that function plus direct callees, and data addresses select referring functions. For example:

```sh
ghidra-analyzeHeadless analysis/ghidra/project SuperCan \
  -process acknex.dll -noanalysis -scriptPath tools/ghidra \
  -postScript ExportEvidence.java analysis/ghidra/exports \
    10020f50 10029ef0 10010890 1002ee90 1007dec0 1007db60 100fe2e0
python3 tools/ghidra/inspect_containers.py \
  Suepercan_Win_TR_pre-installed/SuperCan/Game
```

`reviewed-functions.json` records the reviewed purpose/name/confidence and **candidate ABI signature** for important boundaries. The exporter persists function names/comments into the Ghidra project. It retains Ghidra's inferred parameters, return type and calling convention separately: no type is made authoritative merely because pseudocode prints it.

The original bindings and typed metadata are recovered repeatably with:

```sh
python3 tools/ghidra/compiled_bindings.py
ghidra-analyzeHeadless analysis/ghidra/project SuperCan \
  -process supercan-overlay.bin -noanalysis -scriptPath tools/ghidra \
  -postScript ApplyCompiledBindings.java \
    analysis/ghidra/compiled-bindings.json \
    analysis/ghidra/exports/supercan-overlay.bin \
  -postScript ExportEvidence.java analysis/ghidra/exports \
    005bb0bd 0059a563 0059a3aa 0040af48
```

This workflow was exercised as static analysis. `compiled-bindings.json` preserves 2,289 imports, 857 original function/descriptor records, 2,366 named data-storage records, 27,925 literal VarInfo records, 820 typed checker records and 22 structure layouts. Registered native targets are CONFIRMED; module-export fallback candidates are separately HIGH CONFIDENCE; unresolved targets remain unresolved. `ApplyCompiledBindings.java` checks the decoded-image hash, persists 5,510 original slot labels/comments, and deliberately skips the conflicting `_isatty`/`_iob` slot. It does not link, execute or alter image bytes. Original `LONG` storage metadata on a function slot is not a recovered function signature.

`analysis/ghidra/coroutine-abi.json` records the original native continuation's stack/register/record layout and per-function incoming/frame byte counts. These are confirmed independently of Ghidra's automatic source prototypes. In particular `camera_path_loop` receives one four-byte argument; the original 42-parameter inferred prototype was invalid. Semantic source types remain qualified.

The compiled image contains two evidenced floating conversion families: FILD/FDIV/FSTP and FLD/FMUL/FISTP, using CALL+8/POP to obtain an embedded double's address. `RepairInlineConstants.java` models eight exact operand tuples, the installed Windows `alloca_probe` fixup for `__chkstk`, and descriptor-bounded native JMP/JCC instructions incorrectly annotated as calls to autogenerated fragments. The successful run recovered **5,035** inline conversions with **zero skipped candidates**, retained the original image hash, and preserved raw push/store and branch pcode. Original/reviewed functions and descriptor boundaries are protected; unsafe overlap rolls back the annotation transaction.

```sh
ghidra-analyzeHeadless analysis/ghidra/project SuperCan \
  -process supercan-overlay.bin -noanalysis -scriptPath tools/ghidra \
  -postScript RepairInlineConstants.java \
    analysis/ghidra/exports/supercan-overlay.bin/compiled-functions.json \
    analysis/ghidra/compiled-bindings.json \
    analysis/ghidra/exports/supercan-overlay.bin \
  -postScript ApplyCompiledBindings.java \
    analysis/ghidra/compiled-bindings.json \
    analysis/ghidra/exports/supercan-overlay.bin \
  -postScript ExportEvidence.java analysis/ghidra/exports \
    0040af48 00580eeb 0041c5c4
```

This is persistent analysis annotation, **not a patch to the game or decoded bytes**. `repaired-inline-constants.json` records the exact patterns, restored native jumps, descriptor provenance, and before/after image hash. `pfcan_main_roket:00580eeb` now has a successful full C export with 101,109 owned instruction bytes; its private movement contract preserves 22,246 reachable instructions, 312 conversions and all seven wait sites. Earlier 45-second timeout and 50-MByte response failures are retained in analysis logs. `ExportEvidence.java` disables the unused HighFunction syntax-tree response, allows 600 seconds for bodies over 64 KiB, records timeout/body size, and removes stale C files on failure or reclaimed fragment removal. Improved pseudocode is still not a runnable native controller.

Read-only instruction/environment evidence is repeatable without requesting HighFunction trees:

```sh
ghidra-analyzeHeadless analysis/ghidra/project SuperCan \
  -process acknex.dll -noanalysis -readOnly -scriptPath tools/ghidra \
  -postScript ExportFloatingEnvironment.java analysis/ghidra/exports \
  -postScript ExportMachineEvidence.java analysis/ghidra/exports \
    10045b10 1005b0a0 1005b590
```

`engine-string-io-contract.json` and `save-codec-contract.json` contain complete static helper/encoder/decoder/application contracts. Six supplied private saves were decoded read-only. General saves contain **80 total numeric records including marker37129**, not marker plus80; checkpoints contain **17+N total including marker64871**, not marker plus17+N. The original exact identity/current-checkpoint guards remain part of the contract. Private recovered identity is evidence, not authorization to substitute an accepted profile. Source unsafe/stale-EOF behavior is documented, not a requirement to reproduce memory unsafety in a native parser.

Complete animation recovery is split into three private consumer contracts: `animation-selection-contract.json` (60 original function boundaries and exact named-prefix/pose-slot/bone-free sampling), `actor-bone-render-contract.json` (original matrix/hierarchy/strongest-four skinning and CPU/GPU interfaces), and `menu-actor-animation-contract.json` (actual application phases, face callbacks and bone-attached accessories). Valid MDL7 face loading preserves canonical authored normal history and emits negated components; fallback-only generated normals are not substituted for that route. Concrete next native reconstruction is the original bone-free face evaluator with authored group/source-vertex identity and all UV/material duplicates, not a generic animation clip/FPS loop.



## Export layout

`analysis/ghidra/exports/function-database.jsonl` is the combined original-address database, keyed by `(binary, original_address)`. Per-program directories also contain:

| File | Content |
|---|---|
| `functions.jsonl` | Address, reconstructed name, purpose, candidate/inferred signature, parameters, return type, callers, callees, confidence and native-equivalent status |
| `callgraph.jsonl` | Direct Ghidra function edges; does not invent indirect callback/virtual edges |
| `symbols.jsonl` / `imports.jsonl` | Program and external symbols with address/type/source |
| `strings.jsonl` | Defined strings and referencing instructions/functions |
| `xrefs.jsonl` | All recorded reference sources, targets, types and containing functions |
| `vtables.json` | RTTI-identified MSVC vtables and consecutive recognized function-pointer slots |
| `decompilation-index.jsonl` | Cumulative selected function results, errors and file names |
| `decompiled/*.c` | Local Ghidra pseudocode, never authoritative original source |
| `compiled-functions.json` | 857 original names, decoded code offsets and original pointer slots |
| `applied-bindings.json` | Persisted original slot names, literal metadata and target-confidence annotations |
| `indirect-callgraph.jsonl` | Actual Ghidra CALL instruction sites matched to original import slots after validating the compiled PIC prologue; CALL/target confidence are separate, coverage bounded to main/player/camera |
| `floating-environment.json` | Exact decoded-listing FPU environment instructions, operand bytes and coverage qualifications; not a global runtime mode assertion |
| `machine/*.jsonl` | Requested functions' existing instructions, bytes, operands, actual/default flow, references and body ranges; no execution or invented data-as-code |

Ghidra exports **182 starter functions, 9,561 engine functions, 587 physics-bridge functions, 250 supplied-loader functions and 859 current compiled-image function candidates**. The decoded image has **857 independently recovered original named functions**. Its earlier 6,708 auto-analysis candidates included compiler helpers and split functions; descriptor-bounded literal/flow repair now merges those fragments without removing original named entries. Auto-discovery can both miss and falsely identify functions. Unreviewed purposes remain **UNKNOWN**. Empty direct callees do not prove a function calls nothing: this engine extensively uses function pointers and virtual calls.

The observed combined export contains **11,439 function records**, including **83 reviewed purpose/name annotations**, **962 successful current selected decompilations** and **561,335 recorded cross-references**. `analysis/ghidra/evidence-summary.json` records per-program totals. RTTI exports contain73 engine and40 bridge vtables. Actual instruction exports cover61 engine and13 application functions. Failed attempts for current functions remain indexed, including external functions without bodies and the engine diagnostic timeout; obsolete auto-fragment C files/index rows are removed, and failed refreshes cannot leave stale successful pseudocode in place.

Observed analyzer caveats: the PE loader reported some relocation-directory data conflicts in dependency binaries; unavailable system libraries remained external; decompiling one engine diagnostic function at `0x10093427` failed to finish within its per-function timeout and produced unreadable-address warnings. These failures are preserved in logs/indexes. They do not justify substituting pseudocode or claiming perfect type recovery.

## Executable overlay and WDF

`inspect_containers.py` measures PE raw section extents and reports the certificate directory separately. For the supplied executable there is no certificate data; its overlay begins at **file `0xc000`**, length **2,330,434**. The header starts `aa 55 01 4a 43 02 00 07`. `acknex.dll:0x1002ee90` recognizes this family; `0x10010890` checks its author-identity field before decompressing it to an executable-memory allocation. The expected unpacked length at header `+0xa0` is **10,645,504**.

The shared decoder `acknex.dll:0x10020f50` is LZSS with a 4096-byte ring, cursor `0xfee`, first `0xfee` bytes initialized to **spaces (`0x20`)**, LSB-first flag bits (one means literal), 12-bit backreference position and low-nibble length plus three. Only output is optionally XORed; WRS and compiled-image callers pass zero. Remaining ring-tail initialization/state is not casually replaced with a zero-filled ring; the actual asset analyzer checks the relevant source behavior.

**WDF is not the gameplay program.** Its magic is `WDF\0`, not ASCII `WDF0`. The actual supplied WDF contains a 420×500, 8-bit uncompressed indexed DIB: DIB header at file offset 193, pixels at 1249, final 210,000 pixels ending exactly at EOF 211,249. Relative-pointer window fixup is `0x100377c0`; the startup definition can append command-line text at window `+0x3c`. See `ASSET_FORMATS.md` for independently measured fields.

This is consistent with original primary documentation:

- [Conitec publish process](http://manual.conitec.net/wed_publish.htm): compiled lite-C EXE, WRS packaging, separate starter WDF and engine DLL locking.
- [Conitec starter-window definitions](http://manual.conitec.net/aWINSTART.htm): WDF contains window keywords/images and is interpreted before scripts.
- [Conitec engine_open API](http://manual.conitec.net/engine_open.htm): external starter owns open/frame/close lifecycle. The observed binary has a second open parameter, so current documentation is not substituted for the build's actual ABI.
- [Conitec engine_getscript API](http://manual.conitec.net/engine_getscript.htm): script lookup returns lite-C function pointers, not proof of a bytecode VM.
- [Microsoft PALETTEENTRY ABI](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-paletteentry) and [D3D9 SetPaletteEntries](https://learn.microsoft.com/en-us/windows/win32/api/d3d9/nf-d3d9-idirect3ddevice9-setpaletteentries): corroborate the binary-traced WMB palette's RGB triplet ordering, not a guessed BGR/grayscale conversion.

## Native reconstruction gate

The packed application's **import/global relocation and native continuation ABI are now confirmed**. The payload, code/data regions, 857 original names, 5,510 non-conflicting slot labels, typed field metadata and frame descriptors are available. This is not a linked native game or a replacement VM. Real follow-on boundaries are `can_tunel_player:0059a563 → can_tunel_wait:0059a3aa → pfcan_main_roket:00580eeb`, original menu startup/actions, and `camera_path_loop:0040af48` with real mode/path data and `D3DXVec3CatmullRom` imports. Preserve container identity validation and decoded-image offsets when the original allocation VA is unknown.

Rendering initialization is concrete: `0x1007dec0` creates D3D9, `0x1007ec20` enumerates capabilities, and `0x1007db60` invokes `IDirect3D9::CreateDevice`. See `ENGINE_ARCHITECTURE.md` for observed object offsets. Engine variables, fixed-point scheduling, model/world loaders, effects and PhysX 2.8.3 bridge semantics must be reconstructed before faithful native gameplay can be claimed.

The synthetic parser checks are `python3 tools/ghidra/test_container_probe.py` and `python3 tools/ghidra/compiled_bindings.py --check`. They are provided for the integration owner; this worker did not run test/build/lint/format checks. Executed Ghidra/static decoding commands are evidence collection, not game execution.
