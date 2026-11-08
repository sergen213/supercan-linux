# Original-address function database

The canonical combined database is local **`analysis/ghidra/exports/function-database.jsonl`**, keyed by binary plus original address. It contains inferred parameters, return type, signature, direct callers/callees, reviewed purpose/confidence, and native-equivalent status for every discovered function. Reviewed annotations are maintained in `tools/ghidra/reviewed-functions.json` and persisted to the Ghidra project by `ExportEvidence.java`.

**Address distinction:** PE programs use preferred virtual addresses. `supercan-overlay.bin` uses **decoded-image offsets at synthetic analysis base zero**, not invented original runtime VAs; the engine dynamically allocates/relocates it. The original compiled symbol table independently recovers 857 function names. Unreviewed function purposes and ABIs remain UNKNOWN even when names are confirmed.

CONFIRMED denotes observed binary/string/table/control-flow evidence, HIGH CONFIDENCE a strongly supported interpretation, HYPOTHESIS an unproved candidate, and UNKNOWN no justified meaning. Candidate ABI types remain separately qualified; for example Ghidra invents a fastcall parameter for `engine_frame` although the starter calls it without arguments. Do not copy inferred types blindly into a native interface.

## Reviewed functions

Each entry below gives the candidate return/parameter signature, purpose, confidence, original relationships and native-equivalent status. Caller/callee lists are full **direct** Ghidra edges at this snapshot; virtual, imported-pointer and script dispatch edges may be absent. Cross-binary starter-to-engine relationships are listed separately below.

### `supercan.exe:004012c9` — `entry`

- **Purpose:** MSVC CRT entry: initialize security cookie, transfer to CRT startup
- **Candidate signature (return/parameters):** `void entry(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `00402936`, `004010e9`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `supercan.exe:004010e9` — `__tmainCRTStartup`

- **Purpose:** Initialize CRT and invoke WinMain-like starter
- **Candidate signature (return/parameters):** `int __tmainCRTStartup(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `004012c9`
- **Known callees:** `00402740`, `EXTERNAL:0000000b`, `004026e3`, `0040131e`, `EXTERNAL:00000009`, `00402785`, `004010a8`, `00402084`, `00401e30`, `EXTERNAL:0000000a`, `EXTERNAL:00000008`, `EXTERNAL:00000007`, `00401000`, `004019cf`, `00401084`, `00401cfb`, `00401c42`, `0040143a`, `004015ae`, `004015d0`, `00402504`, `00401972`, `EXTERNAL:0000000c`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `supercan.exe:00401000` — `supercan_starter_WinMain`

- **Purpose:** Pass command line to engine_open, install window icons, loop engine_frame until false, engine_close
- **Candidate signature (return/parameters):** `int __stdcall WinMain(HINSTANCE, HINSTANCE, char *commandline, int show)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `004010e9`
- **Known callees:** `00401072`, `EXTERNAL:00000005`, `00401078`, `0040107e`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1003db80` — `engine_open`

- **Purpose:** Initialize engine variable table, resource and WDF loaders, command line, window, startup message dispatch
- **Candidate signature (return/parameters):** `ENGINE_VARS * __cdecl engine_open(char *commandline, int secondary_window_or_flags)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `1002ac50`, `1002ac30`, `100115c0`, `10019790`, `1001a620`, `EXTERNAL:0000008f`, `EXTERNAL:00000131`, `EXTERNAL:00000123`, `1001cac0`, `EXTERNAL:0000008e`, `10038790`, `1001ada0`, `100375b0`, `1003ccf0`, `10037c50`, `100374a0`, `101552e0`, `10019520`, `EXTERNAL:00000114`, `EXTERNAL:00000133`, `1002a3c0`, `1002a790`, `10029c40`, `1003d100`, `10029c90`, `10078150`, `10038360`, `101557f0`, `100149b0`, `10153ebc`, `EXTERNAL:00000109`, `1002a4a0`, `1001af00`, `EXTERNAL:000000dd`, `10038580`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1003cc40` — `engine_frame`

- **Purpose:** Pump Win32 messages; execute frame body when engine state allows; return continuation
- **Candidate signature (return/parameters):** `int engine_frame(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `1001b630`, `EXTERNAL:00000131`, `EXTERNAL:00000108`, `EXTERNAL:00000133`, `EXTERNAL:00000109`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1003ccf0` — `engine_close`

- **Purpose:** Close engine and free subsystems and startup window state
- **Candidate signature (return/parameters):** `void engine_close(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1003db80`
- **Known callees:** `1001b930`, `1002c7f0`, `10019520`, `100788c0`, `EXTERNAL:00000138`, `1015a3f4`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1001baa0` — `engine_start_application`

- **Purpose:** Identify script/model/viewer mode, initialize subsystems, open resources, start application
- **Candidate signature (return/parameters):** `void engine_start_application(void)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `1003d170`
- **Known callees:** `1001cdb0`, `1006a9a0`, `1002e640`, `10026120`, `10028480`, `10078490`, `10030c50`, `1002c5c0`, `10019840`, `1002b4a0`, `10041c60`, `1001ba60`, `10011bf0`, `10159471`, `10029850`, `EXTERNAL:0000006d`, `1002b6c0`, `10011f30`, `10159000`, `100788c0`, `10078150`, `10028650`, `10153fa2`, `1002f230`, `10019520`, `101588e0`, `10158f9b`, `1002b420`, `10024920`, `10002a00`, `100117a0`, `10072100`, `100195e0`, `10025fe0`, `1001abd0`, `10016fa0`, `10153f93`, `1001a870`, `10153f18`, `1000fd90`, `100288e0`, `1003b610`, `10024940`, `1002e2c0`, `10029250`, `10024750`, `10153d55`, `1000d5a0`, `100028a0`, `1001a030`, `100198f0`, `10019cd0`, `10019c10`, `101590be`, `101557f0`, `1003d090`, `1002a4a0`, `10001000`, `10078450`, `10015750`, `1001e0d0`, `1001a8d0`, `10010890`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1001b630` — `engine_step_frame`

- **Purpose:** First-frame script start, script/input phase, subsystems, exit check, network tick, frame tail
- **Candidate signature (return/parameters):** `int engine_step_frame(void)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `1003cc40`
- **Known callees:** `1001a9a0`, `10019150`, `1002e640`, `100788c0`, `1003d090`, `1001a4a0`, `1001aa40`, `10019520`, `10042d80`, `10028320`, `1004cdb0`, `10043600`, `10153d55`, `1006aab0`, `100119f0`, `10031c70`, `1001a030`, `10028dc0`, `100330d0`, `1000a9d0`, `EXTERNAL:0000006d`, `1004c700`, `10017490`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10019150` — `dispatch_script_and_input`

- **Purpose:** Dispatch callbacks and key/button events, run scheduled script tasks, advance fixed-point time
- **Candidate signature (return/parameters):** `int dispatch_script_and_input(void)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `1001b630`
- **Known callees:** `10018840`, `10008250`, `100180b0`, `10018a50`, `100e4e30`, `10018ea0`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10029ef0` — `index_wrs_archive`

- **Purpose:** Recognize WRS versions, decode filename fields and BE sizes, decompress WRS4 directory, build resource index
- **Candidate signature (return/parameters):** `void index_wrs_archive(int archive_index)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1002a4a0`
- **Known callees:** `10029de0`, `10029ea0`, `10153f93`, `10029e10`, `10153d55`, `100387a0`, `10029e80`, `10029e50`, `10020f50`, `10038800`, `10029dc0`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1002a4a0` — `register_wrs_archive`

- **Purpose:** Deduplicate/open resource package, store archive handle, invoke WRS indexer
- **Candidate signature (return/parameters):** `int register_wrs_archive(char *path)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10025880`, `1001baa0`, `10019840`, `100082f0`, `1003db80`
- **Known callees:** `10038810`, `10153d55`, `10078150`, `1015680d`, `10153ebc`, `10029ef0`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10029e10` — `read_u32_be`

- **Purpose:** Read four bytes from file or memory and assemble big-endian value
- **Candidate signature (return/parameters):** `uint32_t read_u32_be(FILE *file, byte **cursor)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10029ef0`
- **Known callees:** `10029de0`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10020f50` — `decode_lzss`

- **Purpose:** Shared 4096-ring LZSS decoder; cursor4078; initialize first4078 bytes to spaces; optional output XOR; bounded byte production
- **Candidate signature (return/parameters):** `uint32_t decode_lzss(FILE *file, byte *output, int output_size, byte *source, int packed_size, byte output_xor)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1002a790`, `10029ef0`, `10010890`
- **Known callees:** `1015703f`, `101557f0`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1002ee90` — `find_compiled_header`

- **Purpose:** Find AA55014A430200 followed by version0 or7 within supplied file bytes
- **Candidate signature (return/parameters):** `byte *find_compiled_header(byte *source, int source_size)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1002ac50`, `10010890`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10010890` — `load_compiled_application`

- **Purpose:** Load file, locate compiled header, enforce author identity match, allocate executable memory, decompress application image
- **Candidate signature (return/parameters):** `int load_compiled_application(char *path)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1001baa0`, `100117a0`
- **Known callees:** `10020f50`, `EXTERNAL:00000072`, `1002ac30`, `1002ee90`, `10038800`, `10019520`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10024750` — `load_script_text`

- **Purpose:** Load script resource through common file/resource API and dispatch script parser
- **Candidate signature (return/parameters):** `int load_script_text(char *path, int mode)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `10025880`, `10008290`, `1001baa0`
- **Known callees:** `1002a790`, `10025880`, `10038800`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1002a790` — `load_resource_or_file`

- **Purpose:** Resolve common file/resource access and packed member loading
- **Candidate signature (return/parameters):** `byte *load_resource_or_file(char *path, int *size_out, int option, int flags)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `1000b710`, `1000b490`, `1001da90`, `1001e5d0`, `1002ac30`, `10024750`, `1000b6e0`, `1006a7f0`, `1006f4d0`, `1003db80`
- **Known callees:** `1001cae0`, `10157b2a`, `10157aa4`, `10153f93`, `100387a0`, `10078150`, `1015680d`, `10029e50`, `1002a6a0`, `1002f290`, `10029dc0`, `101588e0`, `10156ee5`, `10156892`, `10153d55`, `10020f50`, `1002a700`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10038580` — `load_starter_wdf`

- **Purpose:** Validate WDF and fix up relative pointers; otherwise construct default starter definition
- **Candidate signature (return/parameters):** `int load_starter_wdf(byte *wdf, HINSTANCE instance)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1003db80`
- **Known callees:** `100387e0`, `10037aa0`, `100377c0`, `10038850`, `10037ad0`, `10038360`, `101557f0`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:100377c0` — `relocate_starter_wdf`

- **Purpose:** Fix relative window/string/bitmap/list pointers against WDF base and collect window feature mask
- **Candidate signature (return/parameters):** `uint32_t relocate_starter_wdf(byte *wdf)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10038580`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:10037c50` — `find_wdf_window`

- **Purpose:** Traverse WDF window list by definition type; return matching window pointer
- **Candidate signature (return/parameters):** `int find_wdf_window(void **window_out, unsigned type)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1003ce40`, `1003d170`, `1003db80`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1007dec0` — `initialize_d3d_application`

- **Purpose:** Create IDirect3D9 with SDK32, enumerate adapters; second stage uses windows/capabilities/device lifecycle
- **Candidate signature (return/parameters):** `HRESULT __thiscall initialize_d3d_application(CD3DApplication *self, int stage)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10032fb0`, `10093421`, `1007ec20`, `100788c0`, `EXTERNAL:00000136`, `1007db60`, `EXTERNAL:0000011e`, `1007d470`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:100115e0` — `A6_DLLAPI`

- **Purpose:** Register plugin host API pointer, resolve engine callbacks and return bridge version630
- **Candidate signature (return/parameters):** `int __cdecl A6_DLLAPI(ENGINE_VARS *host)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:1000ff30` — `initialize_physx_sdk_scene`

- **Purpose:** Create PhysX SDK with version0x02080300, allocator/error callbacks, scene and controller state
- **Candidate signature (return/parameters):** `int initialize_physx_sdk_scene(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10004c40`
- **Known callees:** `10012d88`, `EXTERNAL:00000003`, `EXTERNAL:00000013`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:10010a50` — `step_physx_scene`

- **Purpose:** Advance simulation and controller state then synchronize actor shapes with engine entities
- **Candidate signature (return/parameters):** `void step_physx_scene(void)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `10004c10`
- **Known callees:** `1000cf00`, `10010410`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:100102f0` — `release_physx_sdk_scene`

- **Purpose:** Release controller manager, scene, SDK and allocator
- **Candidate signature (return/parameters):** `void release_physx_sdk_scene(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `EXTERNAL:00000002`, `10013170`, `EXTERNAL:00000009`, `10010f70`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:1000fb00` — `move_character_controller`

- **Purpose:** Convert fixed-point motion and route to SDK character-controller move helper
- **Candidate signature (return/parameters):** `int move_character_controller(ENTITY *, VECTOR *, int mode)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `10006a00`, `100071d0`, `10006b90`, `10006e00`
- **Known callees:** `10012b5c`, `10003760`, `10012b96`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:10010dd0` — `actor_for_entity`

- **Purpose:** Use entity actor cache+0x270 or scan scene actors/shapes by entity ID
- **Candidate signature (return/parameters):** `NxActor *actor_for_entity(ENTITY *)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `1000a2b0`, `100071d0`, `10007bd0`, `100092b0`, `1000b9e0`, `10006800`, `1000a1e0`, `100084e0`, `10006e00`, `10008a00`, `100078d0`, `10004f40`, `10005120`, `1000ac90`, `10009050`, `1000a5b0`, `10008180`, `10007720`, `1000b670`, `10004e10`, `10008db0`, `100085e0`, `10008ee0`, `10007590`, `1000a440`, `10006b90`, `1000b740`, `10004ef0`, `10005080`, `10008660`, `10005170`, `10008410`, `10006a00`, `10008940`, `10008320`, `10008560`, `10008a90`, `10006870`, `10007dc0`, `10005270`, `100050b0`, `1000bd40`, `10008990`, `10004ea0`, `10008750`, `10008c10`, `100089d0`, `100088e0`, `10006790`, `10008230`, `100051d0`, `10008c90`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:1000c8a0` — `MyContactReport_onContact`

- **Purpose:** Translate PhysX contact pairs to engine entity script event0x1800; preserve me/you context
- **Candidate signature (return/parameters):** `void __thiscall MyContactReport_onContact(MyContactReport *, NxContactPair *, int flags)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10012a50`, `1001dd60`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `ackphysX.dll:1000cc80` — `TriggerCallback_onTrigger`

- **Purpose:** Translate trigger callbacks to engine event0x2800; preserve me/you context
- **Candidate signature (return/parameters):** `void __thiscall TriggerCallback_onTrigger(TriggerCallback *, NxShape *, NxShape *, int status)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10012a50`
- **Native equivalent:** Not implemented; original engine behavior remains a reconstruction target.

### `acknex.dll:1007db60` — `create_d3d9_device`

- **Purpose:** Select device creation flags and invoke IDirect3D9::CreateDevice; initialize device lifecycle virtual hooks
- **Candidate signature (return/parameters):** `HRESULT __thiscall create_d3d9_device(CD3DApplication *self)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1007dec0`, `1007dda0`
- **Known callees:** `1007d890`, `EXTERNAL:00000105`, `EXTERNAL:0000012b`, `EXTERNAL:00000136`
- **Native equivalent:** Not implemented; requires rendering compatibility reconstruction.

### `acknex.dll:100117a0` — `load_link_application`

- **Purpose:** Load compiled application or compile script text, link image to engine and register named callbacks
- **Candidate signature (return/parameters):** `void *load_link_application(char *path_or_source, int compile_source_mode)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `10025880`, `1001baa0`
- **Known callees:** `100101b0`, `10153a10`, `10011130`, `100107a0`, `100f8300`, `100fe190`, `100feb00`, `100ff2b0`, `100fe920`, `100f96d0`, `100fe1a0`, `100fe620`, `100788c0`, `100109c0`, `1003d090`, `10038800`, `100fe130`, `10010ac0`, `100ff7e0`, `10010c40`, `10155fa7`, `1002ac30`, `10010890`, `10010130`, `100249e0`
- **Native equivalent:** Not implemented; image bindings and ABI remain reconstruction target.

### `acknex.dll:10010ac0` — `register_compiled_callbacks`

- **Purpose:** Enumerate named compiled functions, bind names containing _event, and select main image-relative offset
- **Candidate signature (return/parameters):** `void register_compiled_callbacks(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `100117a0`
- **Known callees:** `100fe2e0`, `100024a0`, `10153f93`, `10153a10`
- **Native equivalent:** Read-only symbol seeding in tools/ghidra/RecoverOverlay.java; no native execution equivalent.

### `acknex.dll:100fe2e0` — `enumerate_compiled_functions`

- **Purpose:** Read packed function records and corresponding NUL names, return next function after previous address
- **Candidate signature (return/parameters):** `void *enumerate_compiled_functions(byte *image, char *name_out, void *previous)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10010f90`, `10010ac0`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Read-only symbol seeding in tools/ghidra/RecoverOverlay.java; no native execution equivalent.

### `supercan-overlay.bin:005bb0bd` — `main`

- **Purpose:** Original compiled SuperCan main; performs launcher startup validation, settings/registry and subsystem startup before game orchestration
- **Candidate signature (return/parameters):** `void main(void)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `00360929`, `003fb510`, `0033a607`, `00309598`, `002bd061`, `00395c45`, `0032b9fb`, `002b9fcd`, `003fd8fd`, `002d8138`, `002c7913`, `002d5eb4`, `005ba082`, `005acace`, `003fe65e`, `00361c36`, `003fd411`, `0036b0cc`, `0036e1b8`, `002b8322`, `002c49ad`, `00317eb4`, `00360a95`
- **Native equivalent:** Not implemented; decoded-image code is analyzed only, never executed.

### `acknex.dll:1006e4a0` — `decode_wmb_object_records`

- **Purpose:** Traverse WMB object offset table; OLD_ENTITY3 byte72 selects filename13/action20 or shared long filename33 with no action; preserve transform, skills and flags
- **Candidate signature (return/parameters):** `void decode_wmb_object_records(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1006ef30`
- **Known callees:** `10005440`, `1001ba60`, `1006e430`, `1004c330`, `10029250`, `10019520`, `10078150`, `10153b20`, `1006ae10`
- **Native equivalent:** Ported in `ActorResources::import_world` (`src/game/actor_world.cpp`) into the runtime `0x174` records; sound objects (`10029250`) and path objects throw named errors. Exercised by `world_boundary` and `native_actor_level` (`analysis/assets/native-level-load-authored.json`).

### `acknex.dll:1006f4d0` — `load_geometry_resource`

- **Purpose:** Load original filename before extension dispatch; decode WMB or MDL data; return no geometry on missing resource
- **Candidate signature (return/parameters):** `void *load_geometry_resource(char *filename, int mode)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `1006f750`
- **Known callees:** `1002a790`, `1001e460`, `1006ef30`, `10070660`, `10153a10`, `10078340`, `10070470`, `1006ded0`, `1006f3d0`, `1001ba60`, `10078450`, `10153d55`, `10038800`
- **Native equivalent:** `ActorResources` dispatch: WMB → `import_world` (`actor_world.cpp`), MDL → canonical import (`actor_canonical.cpp`, MDL7R/MDL4R), sprites → `create_sprite`; `*`/`^` names, OBJ/X/HMP/unknown extensions, mode4 non-WMB and the `*1020bde0&0x800` material tail throw named errors.

### `acknex.dll:100149c0` — `decode_sprite_image`

- **Purpose:** Sprite image acquisition for `1006ded0`: `10078450` extension (≤3 chars) then `__stricmp` PCX/BMP/TGA; other extensions take `D3DXGetImageInfoFromFileInMemory` and keep the encoded source (F highbit). TGA: `10077130` header (`*s=depth>>3`, n=w·h, 1..0x20000000), `100387a0` buffer `(mode·(n+1)+4)&~3`, `10077230(src,A,&w,&h,mode)` types 2/10, no colormap, 24/32-bit, rows written bottom-up (descriptor byte ignored), RLE packets cross rows. 32-bit: `*D3D_ALPHADEPTH(102254a8)<=0x4000` → mode2 A4R4G4B4 else mode4 BGRA, F|=0x100; else mode3 BGR. Final `10076f70`/`10076650` in-place R5G6B5 (green LSB from green bit0) iff `*s>2`, `*102254a8<=0x4000`, `*1020be24<=0x4000`.
- **Candidate signature (return/parameters):** `void *decode_sprite_image(char *name, int *w, int *h, int *s, unsigned *flags)`
- **Confidence:** CONFIRMED for the TGA/generic paths from static decode (`analysis/ghidra/native-actor-source/canonical-static-decode/sprite_*`).
- **Known callers:** `1006ded0`
- **Known callees:** `10078450`, `1002ac30`, `10153d55`, `10077890`, `100778d0`, `10077950`, `10077990`, `10077130`, `10077230`, `100387a0`, `1009332e`, `10032bc0`, `1001ba60`, `10038800`, `10076f70`
- **Native equivalent:** `ActorResources::create_sprite` (`src/game/actor_resource.cpp`) for TGA and DDS; PCX/BMP, decoder failures and the NULL-source publication throw named errors.

### `acknex.dll:100425c0` — `instantiate_world_entity`

- **Purpose:** Instantiate converted world entity record using filename at runtime offset73, preserve entity when geometry resolution fails
- **Candidate signature (return/parameters):** `ENTITY *instantiate_world_entity(void *converted_record)`
- **Confidence:** HIGH CONFIDENCE for purpose; exact ABI remains a candidate.
- **Known callers:** `10042d80`, `10043260`
- **Known callees:** `1001e460`, `1003fa60`, `100174f0`, `10153f93`, `1003f1f0`, `1003fa80`, `10078150`, `100480a0`, `10041d20`, `1001a540`, `10045210`, `10002900`, `10084450`, `1003fb60`, `10019520`, `1001dfe0`, `10043f90`, `1003f190`, `10153b20`, `1003edd0`
- **Native equivalent:** `ActorLevel::instantiate` (`src/game/actor_level.cpp`) up to action start; table-resolved actions throw at `100174f0` naming the overlay offset; container via `ActorRuntime::attach` when `1003edd0() && (E+34&0x200)==0` (machine 176-178). Proof `analysis/assets/native-level-load-authored.json`.

### `acknex.dll:10042d80` — `level_init`

- **Purpose:** LevelInit: arena/cache reset, pool bootstrap `1005f630`, `1003ebc0`, 0x55c level root, `1006f750(file,4)` + `10047740`, root publication, `10047a90`, `10069c20`, lights, camera/view lists, `100843f0`, physics-gated `10084050`→`10092b70`, entity loop `100425c0` over +0xc 0x174 records, one-based parent links, completion `10065eb0/100647f0`, `10019520` "LevelInit at"/"LevelReady at" from five `100788c0(5)` reads.
- **Candidate signature (return/parameters):** `int level_init(char *filename)`
- **Confidence:** CONFIRMED for order from C plus `native-actor-source/acknex.dll/machine/10042d80.jsonl`.
- **Known callers:** `1001b630`, `10043250`
- **Native equivalent:** `ActorLevel::init` (`src/game/actor_level.cpp`); every engine cell caller-authored in `ActorLevelInput`; real `100788c0` timer, `10018840` event and `1001a540` progress rendering not ported. Verified on menu.wmb (111 entities) and orman.wmb (1625).

### `acknex.dll:1006ef30` — `convert_wmb_resource`

- **Purpose:** WMB branch of `1002a790`: arena `0x15c` descriptor at resource+78 (palette `1006b700`, objects `1006e4a0`, lightmaps `1006bf40`, leafs `1006c720`, models `1006b9a0`, hull tail `1006cad0`, path storage `1006e430`); mode 4 tail-jumps `10047740`.
- **Candidate signature (return/parameters):** `int convert_wmb_resource(resource *, byte *wmb, int mode)`
- **Confidence:** CONFIRMED for descriptor layout from C plus guarded decodes `canonical-static-decode/wmb_*`.
- **Native equivalent:** `ActorResources::import_world` (`src/game/actor_world.cpp`), replacing deleted `load_world`; nonempty blocks/textures/materials/legacy BSP lists/terrain lightmaps throw named errors.

### `acknex.dll:101783e0` — `mdl4r_construct`

- **Purpose:** MDL4 sub-reader (0x34 bytes, derives MDL3R, vtable `101c87c4`, kind +14 = 5) chosen by MDLxR `100eb3f0` on the `MDL4` magic; load slot `10178430`.
- **Confidence:** CONFIRMED from guarded decodes `mdl4r_*`/`mdl3r_base_methods_10174fc0`.
- **Native equivalent:** MDL4 kind of `Reader` in `src/game/actor_canonical.cpp`; MDL2/3/5/6/IDP sub-readers throw named errors.

### `acknex.dll:1005cdb0` — `regenerate_model_normals`

- **Purpose:** Rebuild per-vertex normals for canonical G lacking stored normals: cross `1004b720`, normalize `1004b810`→`1004b790` (CRT sqrt `10155040`).
- **Confidence:** CONFIRMED from guarded decode `normal_regeneration_1005cdb0`.
- **Native equivalent:** Ported in `actor_canonical.cpp` finalize (raw subtract/divide opcodes; sqrt per `ActorResourceConfig::math_runtime_mode`); the global G pointer it stores is not modeled.

### `acknex.dll:1006b700` — `load_wmb_palette`

- **Purpose:** Read WMB LIST0 through header descriptor+4, skip16 bytes and copy768 RGB bytes to the engine palette, then apply render policy.
- **Candidate signature (return/parameters):** `int load_wmb_palette(const uint32_t *lump_descriptor)`
- **Confidence:** CONFIRMED for copy offset/extent and channel mapping; exact descriptor type remains a candidate.
- **Known callers:** `1006ef30`
- **Known callees:** `1006a780`
- **Native equivalent:** Verified source boundary for the native indexed texture/world reader; not proof of complete original rendering parity.

### `acknex.dll:1006a780` — `apply_world_palette_policy`

- **Purpose:** With nonzero render-wrapper global `1020c65c` and nonnull palette, mutate index0 black, global palette index255 white, and entries1..255 with all channels<8 to `(8,8,8)`; apply resulting palette.
- **Candidate signature (return/parameters):** `void apply_world_palette_policy(byte *rgb768)`
- **Confidence:** CONFIRMED for conditional mutation and ordering.
- **Known callers:** `1006a910`, `1006b700`
- **Known callees:** `100335d0`
- **Native equivalent:** Recovered effective-palette policy; raw source palette must not be confused with its normalized rendering copy.

### `acknex.dll:10032ca0` — `expand_rgb_palette`

- **Purpose:** Expand256 RGB source triplets unchanged into four-byte PALETTEENTRY records with alpha255.
- **Candidate signature (return/parameters):** `void expand_rgb_palette(PALETTEENTRY *output, const byte *rgb768)`
- **Confidence:** CONFIRMED, corroborated by the Microsoft PALETTEENTRY ABI.
- **Known callers:** `10032ce0`
- **Known callees:** None direct (not proof of no indirect calls); the routine's observed body is a straight conversion loop.
- **Native equivalent:** Exact indexed texture channel mapping recovered; no grayscale/BGR fallback.

### `ackphysX.dll:10004d20` — `pX_setsteprate`

- **Purpose:** Convert fixed-point rate to reciprocal timestep and invoke scene timing method with shifted iterations/method. Nonzero rate dereferences the scene global without a null guard.
- **Candidate signature (return/parameters):** `var __cdecl pX_setsteprate(var rate, var iterations, var timing_method)`
- **Confidence:** CONFIRMED instruction/dataflow; root cause of missing scene is not determined from this function alone.
- **Known callers:** None direct inside the bridge; export-table reference only, externally dispatched caller unresolved.
- **Known callees:** None direct (not proof of no indirect calls); Indirect `NxScene` vtable+`148` (HIGH CONFIDENCE: `setTiming`).
- **Native equivalent:** Not implemented. Original prerequisite is a valid initialized PhysX scene; no original guard/protection patch is performed.

### `acknex.dll:101328d0` — `relocate_compiled_image`

- **Purpose:** Bind named import slots, relocate original function slots by runtime code base, and listed data pointers by runtime data base.
- **Candidate signature (return/parameters):** `void relocate_compiled_image(byte *image)`
- **Confidence:** CONFIRMED reader/table/control-flow; semantic source types remain separately qualified.
- **Known callers:** `101329b0`
- **Known callees:** `10132770`
- **Native equivalent:** Read-only binding extraction implemented; original linking/execution not implemented.

### `acknex.dll:10132770` — `resolve_compiled_import`

- **Purpose:** Resolve registered names or module/export fallbacks from original packed binding names.
- **Candidate signature (return/parameters):** `void *resolve_compiled_import(char *packed_name)`
- **Confidence:** CONFIRMED resolver; static target confidence is tracked separately.
- **Known callers:** `101328d0`
- **Known callees:** `100fcf90`, `EXTERNAL:0000006e`, `100febf0`, `EXTERNAL:0000006f`
- **Native equivalent:** Exact registered targets and qualified export candidates mapped; unresolved targets preserved.

### `acknex.dll:100ff2b0` — `initialize_compiled_metadata_objects`

- **Purpose:** Deserialize original XML and apply typed allocation/parse/init callbacks in three priority passes to data-relative slots.
- **Candidate signature (return/parameters):** `void initialize_compiled_metadata_objects(byte *image)`
- **Confidence:** CONFIRMED slot arithmetic and callback ordering; full runtime object behavior not reconstructed.
- **Known callers:** `100117a0`
- **Known callees:** `101538f7`, `1013d220`, `1004a380`, `10104c70`, `100fab70`, `100fc600`, `10100c70`, `1010e130`, `1015a6cb`, `10153f93`, `1013d340`, `100fc690`, `10104bc0`, `10102dd0`, `10106c00`, `1013d1c0`, `100fe410`
- **Native equivalent:** Typed metadata extracted; runtime object allocation/init not implemented.

### `acknex.dll:100fe1c0` — `lookup_compiled_function_frame`

- **Purpose:** Find the original function containing a code address and recover its incoming/snapshot byte counts.
- **Candidate signature (return/parameters):** `int lookup_compiled_function_frame(byte *image, void *code_address, char *name, int *local_bytes, int *incoming_bytes)`
- **Confidence:** CONFIRMED descriptor reader and consumer meanings; fourth descriptor word remains UNKNOWN.
- **Known callers:** `1000d160`, `1000fbd0`, `10010ea0`, `1000fa00`
- **Known callees:** None direct.
- **Native equivalent:** Descriptor extraction implemented; continuation execution not implemented.

### `acknex.dll:1000fa00` — `compiled_wait`

- **Purpose:** Snapshot only the current compiled local frame, enqueue a continuation, and unwind that function to its caller.
- **Candidate signature (return/parameters):** `unknown_return __cdecl compiled_wait(var32 delay)` with custom caller unwind.
- **Confidence:** CONFIRMED machine continuation contract; semantic return/timing units remain separately qualified.
- **Known callers:** None direct; original lowercase `wait` import at decoded slot `0028e675` resolves here.
- **Known callees:** `1001ba60`, `100fe1c0`, `1000d860`, `10017a30`, `100171e0`
- **Native equivalent:** Original ABI documented; no native scheduler or whole-stack VM claimed.

### `acknex.dll:1000fd30` — `resume_compiled_continuation`

- **Purpose:** Copy a saved frame, reconstruct EBX/EBP/ESP, and jump to its resume IP; not a complete saved register context.
- **Candidate signature (return/parameters):** `void resume_compiled_continuation(uint32 resume_ip, byte *saved_frame, int frame_bytes, uint32 resume_ip_minus_ebx)`
- **Confidence:** CONFIRMED raw four-argument contract; ordinary pseudocode originally lost the fourth argument/stack manipulation.
- **Known callers:** `10018d20`
- **Known callees:** None direct; control transfers through the saved resume IP.
- **Native equivalent:** Continuation ABI documented; execution not implemented.

### `supercan-overlay.bin:0059a563` — `can_tunel_player`

- **Purpose:** Initialize actor angles/skills/event/numerical flags, create the original tunnel physics-box action, set bounds, then call the separate continuation.
- **Candidate signature (return/parameters):** `void can_tunel_player(void)`; incoming0 bytes, local frame `0xa0`.
- **Confidence:** CONFIRMED setup and named bindings; this is not the movement loop.
- **Known callers:** None direct; authored action/script dispatch is indirect.
- **Known callees:** `0059a3aa` directly. Imported slot calls resolve `vec_set → acknex:10004e80`, `ent_createlocal → acknex:10009670`, and `c_setminmax → acknex:1000d280`.
- **Native equivalent:** Minimum original setup contract recovered; movement not implemented.

### `supercan-overlay.bin:0059a3aa` — `can_tunel_wait`

- **Purpose:** Clear nitro readiness, wait for active level/rocket state, copy original skill state, then call the real controller.
- **Candidate signature (return/parameters):** `void can_tunel_wait(void)`; incoming0 bytes, local frame `0x34`.
- **Confidence:** CONFIRMED named state/skill assignments and wait binding; their full gameplay meanings remain qualified.
- **Known callers:** `0059a563`, `00580eeb`
- **Known callees:** `00580eeb` (`pfcan_main_roket`); imported lowercase `wait` binds `acknex:1000fa00`.
- **Native equivalent:** Continuation contract recovered; actual movement remains the next native target.

### `supercan-overlay.bin:0040af48` — `camera_path_loop`

- **Purpose:** Original camera continuation using named path/camera arrays, camera-mode dispatch, and real D3DX Catmull-Rom imports.
- **Candidate signature (return/parameters):** `unknown_return camera_path_loop(opaque32 compiled_argument_0)`; incoming4 bytes, frame `0x2084`.
- **Confidence:** CONFIRMED incoming/frame ABI; complete source algorithm/types not yet reconstructed. Initial 42-argument automatic prototype was invalid.
- **Known callers:** `00469457`, `0040af48`, `004190cc`, `00417317`
- **Known callees:** `002c1860`, `00408139`, `002d7907`, `005b8729`, `002aaa61`, `0040af48`, `004190cc`, `002bf660`, `002d727d`, `00417317`, `002d6d12`, `0040405e`. These are current direct analysis edges; other inline/compiler idioms can still require correction.
- **Native equivalent:** Observed signature/stack analysis corrected; no generic follow-camera or native equivalence claimed.

### `PhysXLoader.dll:100010d0` — `discover_physx_core`

- **Purpose:** Discover the required original SDK core through gated local loading, then NVIDIA/AGEIA registry paths with version suffix.
- **Candidate signature (return/parameters):** `void discover_physx_core(void)`
- **Confidence:** CONFIRMED discovery order; whether a particular reference runtime succeeds belongs to the integration capture.
- **Known callers:** `10001350`
- **Known callees:** `10001000`, `100017c0`, `10001060`, `100016c0`, `EXTERNAL:00000004`, `100018f5`
- **Native equivalent:** Original-reference prerequisite only; not native physics implementation.

### `supercan-overlay.bin:005adc0b` — `encode_random_locfx`

- **Purpose:** Encode original random filler: initial byte plus L additional bytes in36..125 and delimiter126
- **Candidate signature (return/parameters):** `unknown_return encode_random_locfx(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005b940a`, `005b8729`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005adf7d` — `encode_key_locfx`

- **Purpose:** Choose key36..125, store rec_key_no, emit one-byte key plus delimiter126
- **Candidate signature (return/parameters):** `unknown_return encode_key_locfx(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005b940a`, `005b8729`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005ae113` — `encode_isim_locfx`

- **Purpose:** Obfuscate original oyuncu_posta_str bytes using key/index offsets and store plaintext byte sum; identity guard is preserved
- **Candidate signature (return/parameters):** `unknown_return encode_isim_locfx(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005b940a`, `005b8729`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005ae5c8` — `encode_sayi_locfx`

- **Purpose:** Format signed Q22.10 value, obfuscate using key/identity sum/record ordinal, append delimiter126
- **Candidate signature (return/parameters):** `unknown_return encode_sayi_locfx(var32 value, var32 one_based_record_ordinal)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005b940a`, `005b8729`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005aeb58` — `decoder_sayi_locfx`

- **Purpose:** Read and decode one original ordinal-dependent numeric record; use original float32-first conversion
- **Candidate signature (return/parameters):** `unknown_return decoder_sayi_locfx(var32 one_based_record_ordinal)`; incoming4 bytes.
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005ba082`, `005af0a9`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005b940a` — `main_genel_save`

- **Purpose:** Write complete general save with2fillers,key,identity,and80total numeric records including marker37129
- **Candidate signature (return/parameters):** `unknown_return main_genel_save(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `0055bd00`, `005a80db`, `0050ba46`, `00536a1e`, `0052fa89`, `005b1ec0`, `005c0177`, `005b8729`, `004e1952`, `003f604e`
- **Known callees:** `005adc0b`, `005ae5c8`, `005ae113`, `005adf7d`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005ba082` — `main_genel_load`

- **Purpose:** Read general save, preserve exact identity check, decode80total numeric records including marker37129
- **Candidate signature (return/parameters):** `unknown_return main_genel_load(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005bb0bd`
- **Known callees:** `005aeb58`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005b8729` — `main_check_save`

- **Purpose:** Write checkpoint with3fillers,key,identity,and17+Ntotal numeric records including marker64871, then general save
- **Candidate signature (return/parameters):** `unknown_return main_check_save(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005653e5`, `005a80db`, `0052fa89`, `0040af48`, `00469457`, `00580eeb`, `0055e3a6`, `003ce361`
- **Known callees:** `005adc0b`, `0037123c`, `005ae5c8`, `005ae113`, `005b940a`, `005adf7d`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005af0a9` — `gamedata_load_locfx`

- **Purpose:** Parse checkpoint while preserving exact current identity/checkpoint guards; decode17+Ntotal numeric records
- **Candidate signature (return/parameters):** `unknown_return gamedata_load_locfx(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `005b1ec0`
- **Known callees:** `005aeb58`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:005b1ec0` — `main_check_load`

- **Purpose:** Apply checkpoint state through all original0..9scene branches, entity/environment/position restoration, then general save
- **Candidate signature (return/parameters):** `unknown_return main_check_load(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `00377c0f`, `003947eb`, `003d3274`, `0038b752`
- **Known callees:** `0035c804`, `0059f02e`, `005a0296`, `005b00a4`, `005af0a9`, `00373fa6`, `0059f14e`, `00401d0d`, `0030bf63`, `0057ad22`, `00364a4d`, `005b940a`, `002be2a4`, `0057e8a7`, `002c065f`, `002be548`, `002c1937`, `005a5eb4`, `0059f0be`, `002bf660`, `005b0aef`, `00370657`, `00400e7b`, `00360a95`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:00580eeb` — `pfcan_main_roket`

- **Purpose:** Complete original movement/control routine:22246reachable instructions,312inline conversions,7wait sites,late PhysX and legacycollision branches
- **Candidate signature (return/parameters):** `unknown_return pfcan_main_roket(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `0059a3aa`
- **Known callees:** `00368012`, `005a0296`, `003137ec`, `002c1b9f`, `00373fa6`, `00366441`, `00366844`, `002c1a36`, `0057ad22`, `002c1761`, `00364a4d`, `002c1937`, `00367b77`, `003770d1`, `002c1ac8`, `002bf660`, `002c1c9e`, `00579775`, `00312c70`, `0036c1a7`, `0057e8a7`, `002c1860`, `002d6d12`, `002c1d30`, `00303b72`, `0059a3aa`, `0057a599`, `002aaa61`, `003654c1`, `005b8729`, `00360a95`, `00400e7b`, `00370657`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `supercan-overlay.bin:0041c5c4` — `player_fizik_ekle`

- **Purpose:** Initialize tunnel physics-box action flags andskills; no physicalactor creation call occurs in this action
- **Candidate signature (return/parameters):** `unknown_return player_fizik_ekle(void)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:1000b210` — `file_str_readto`

- **Purpose:** Consume first-byte delimiter with exact token/EOF/truncation semantics; return full token count scaled1024
- **Candidate signature (return/parameters):** `var32 file_str_readto(FILE *handle, STRING *destination, const char *delimiter, var32 limit)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `1000b0c0`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:1000aee0` — `file_str_write`

- **Purpose:** Write only byte strlen through fwrite; no implicit delimiter/newline; return bytes scaled1024
- **Candidate signature (return/parameters):** `var32 file_str_write(FILE *handle, const STRING *text)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `1000ae60`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:100069b0` — `str_to_num`

- **Purpose:** Numeric prefix check then atof, float32 store, exact1024scale, truncation helper; no range saturation
- **Candidate signature (return/parameters):** `var32 str_to_num(const STRING *text)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10153b20`, `10006970`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:100069e0` — `str_for_num`

- **Purpose:** Integral Q22.10 uses%d; fractional uses float32 then%.3f with original decimal ties away fromzero
- **Candidate signature (return/parameters):** `STRING *str_for_num(STRING *destination, var32 value)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10153f93`, `10155741`, `10006350`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:10006ba0` — `str_to_asc`

- **Purpose:** Return first unsigned byte scaled1024; no index
- **Candidate signature (return/parameters):** `var32 str_to_asc(const STRING *text)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10004260`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:10006bc0` — `str_for_asc`

- **Purpose:** Overwrite first byte, retain existing suffix, reject codes>255 but narrow negatives modulo256
- **Candidate signature (return/parameters):** `STRING *str_for_asc(STRING *text, var32 code)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `1001ba60`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:10006d70` — `str_clip`

- **Purpose:** Remove N leading units, with arithmetic-right-shifted Q22.10 count and exact bounds
- **Candidate signature (return/parameters):** `STRING *str_clip(STRING *text, var32 remove_count)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10155870`, `100063e0`, `10004260`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:10006e00` — `str_trunc`

- **Purpose:** Remove N trailing units rather than retaining N; invalid count returnsNULL without mutation
- **Candidate signature (return/parameters):** `STRING *str_trunc(STRING *text, var32 remove_count)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `100063e0`, `10004260`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:10006450` — `str_len`

- **Purpose:** Return logical unit count scaled1024; recognized wide text counts16-bit units
- **Candidate signature (return/parameters):** `var32 str_len(const STRING *text)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10007340`
- **Known callees:** `100063e0`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:100067f0` — `str_cmp`

- **Purpose:** Case-sensitive full equality returns1024 or0, not lexical ordering
- **Candidate signature (return/parameters):** `var32 str_cmp(const STRING *left, const STRING *right)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10004260`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:10005000` — `accelerate`

- **Purpose:** Update speed and return displacement with actual binary32/x87 store boundaries and stored-double truncation; pf uses friction0
- **Candidate signature (return/parameters):** `var32 accelerate(var32 *speed, var32 acceleration, var32 friction)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `10153b20`, `1015498c`
- **Native equivalent:** Original behavior recovered in private static contracts; no original runtime/native backend implementation claimed by analysis tools

### `acknex.dll:10153b20` — `stored_double_to_signed_integer`

- **Purpose:** Actual SSE CVTTSD2SI or x87 correction helper truncates towardzero; distinct from inline FISTPdword
- **Candidate signature (return/parameters):** `int32 stored_double_to_signed_integer(x87_ST0)`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10030cd0`, `1004e0e0`, `10087940`, `1003ed10`, `1003e440`, `10004da0`, `1006a570`, `100540d0`, `10058250`, `1006fae0`, `10004610`, `10046a20`, `10061800`, `100528c0`, `1000d900`, `10040c70`, `10007e00`, `100044c0`, `1008ae60`, `10059040`, `10004a30`, `1002ce00`, `100042f0`, `100359e0`, `10048980`, `1005b0a0`, `10004750`, `10062250`, `10053b60`, `10068de0`, `10069c20`, `100615e0`, `100507a0`, `10013ae0`, `100048e0`, `10004910`, `1008b310`, `10004650`, `100043e0`, `10004530`, `1000ade0`, `10040a30`, `1002dd20`, `10004a70`, `10004d40`, `100047f0`, `10060900`, `1002d8c0`, `10089180`, `10004390`, `10025550`, `10024e10`, `10052b70`, `10118ec0`, `10005000`, `100249e0`, `100042c0`, `100048b0`, `100e7200`, `1004aa50`, `101403d0`, `1008b0a0`, `100481e0`, `100425c0`, `10061c80`, `10047ca0`, `100636f0`, `100053b0`, `10053170`, `100899c0`, `100896f0`, `10013e70`, `1000d970`, `100046b0`, `1006e4a0`, `10004ca0`, `1006bc90`, `1003eca0`, `1008a510`, `1005c670`, `10021560`, `10043f90`, `101407c0`, `10005450`, `1003a5a0`, `10002e60`, `10043600`, `100045a0`, `100681c0`, `100488c0`, `1005c5b0`, `10069e10`, `1000a1e0`, `10046860`, `100467c0`, `100069b0`, `10007870`, `10044e10`, `10028dc0`, `10004450`, `1003f5d0`, `10045b10`, `100692b0`, `10054520`, `10054bc0`, `10066810`, `1008acd0`, `1005cca0`, `10005880`, `100341c0`, `1002d480`, `1004faa0`, `1006a9a0`, `10034940`, `10012db0`, `1001a540`, `10001020`, `1005c200`, `10025470`, `1004be50`, `10088900`, `10070470`, `1008c070`, `10004340`, `10004ba0`, `1006ef30`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** `stored_double_to_signed(long double, bool sse2)` in `src/game/numeric.cpp` (shared by `screen_fixed` and `ActorLevel`).

### `acknex.dll:1005aee0` — `resolve_bone_token`

- **Purpose:** Resolve one-based small integer token or case-insensitive exact full bone name to zero-based bone index. Requires model and primary pose pointer.
- **Candidate signature (return/parameters):** `resolve_bone_token — cdecl stack(entity,bone_token); integer EAX result, -1 on absent model/primary pose or out of range/not found.`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1005bca0`, `1005b0a0`, `1005b010`, `1005b060`
- **Known callees:** `10059750`, `10153d55`
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

### `acknex.dll:1005b0a0` — `mutate_bone_pose`

- **Purpose:** Mutate selected pose local bone matrix around cumulative bind pivot, or reset bone/branch.
- **Candidate signature (return/parameters):** `mutate_bone_pose — cdecl stack(entity,bone_token,float3_argument_or_null,mode); success EAX=0x400, resolver failure EAX=0. Float3 passed by public wrappers after Q10-to-float conversion10043fd0.`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1000a5c0`, `1000a600`, `1000a500`, `1000a580`, `1000a540`, `1000a620`
- **Known callees:** `10093316`, `100933e8`, `100933e2`, `10153b20`, `10093328`, `100933ee`, `1005aee0`, `100457f0`, `100933d0`
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

### `acknex.dll:1005bca0` — `query_named_bone`

- **Purpose:** Resolve named bone and invoke common query; return supplied output pointer or0 on unresolved name.
- **Candidate signature (return/parameters):** `query_named_bone — cdecl stack(output_fixed3,entity,bone_token,query_mode); call1005b880(output,entity,index,mode,0).`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10005770`, `100057a0`
- **Known callees:** `1005aee0`, `1005b880`
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

### `acknex.dll:1005b880` — `query_entity_vertex_or_bone`

- **Purpose:** Common vertex/normal/local-to-world and bone position/angle query.
- **Candidate signature (return/parameters):** `query_entity_vertex_or_bone — cdecl stack(output_fixed3,entity,index_or_vertex_q10,mode,input_fixed3_or_null); EAX output pointer or0 for null output/entity, absent model, or out-of-range bone.`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `100056b0`, `10005730`, `100056f0`, `100056d0`, `1005bca0`
- **Known callees:** `1005e4a0`, `10059750`, `1004af80`, `1004b3b0`, `1004b980`, `10059670`, `100457f0`, `10043f90`, `1005b780`, `10059ba0`, `1004b0a0`, `10043fd0`, `1003dfd0`, `1003f120`, `1005b800`, `100596a0`, `1004b420`, `1005b590`
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

### `acknex.dll:1005b590` — `deform_runtime_vertex`

- **Purpose:** CPU position/normal skinning of one runtime source vertex; updates model deformed bounds only in transformed path.
- **Candidate signature (return/parameters):** `deform_runtime_vertex — fastcall ECX=output6float,EDX=input_runtime_vertex; stack(weight_record_pointer,count); ret8. Source rigid bone is i32+0x28 (not float).`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1005b880`, `1005d000`
- **Known callees:** `100933be`, `100933ac`, `1004b250`
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

### `acknex.dll:10050d30` — `select_gpu_bone_palette`

- **Purpose:** Exact GPU bone palette selector.
- **Candidate signature (return/parameters):** `select_gpu_bone_palette — cdecl stack(entity); EAX bool`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `1005d340`, `10054f00`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

### `acknex.dll:1005b4f0` — `copy_primary_bone_palette`

- **Purpose:** Copy primary derived bone matrices into GPU effect palette without transpose or inverse.
- **Candidate signature (return/parameters):** `copy_primary_bone_palette — fastcall ECX=output contiguous64-byte matrices,EDX=entity;stack(count);ret4.`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** `10054f00`
- **Known callees:** None direct (not proof of no indirect calls)
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

### `supercan-overlay.bin:003b0c45` — `nesne_menu_Can`

- **Purpose:** Initialize the menu actor and backpack, hair and face accessories; while Game_Level_Active, reset bones, steer the head, submit additive looping otur animation, advance Q10 phase from time_step and menu_can_animhiz, attach accessories to Spine1/Head and wait one tick.
- **Candidate signature (return/parameters):** `unknown_return nesne_menu_Can(void) — compiled PIC EBX=image base+0x45; descriptor incoming argument bytes=0; snapshot/local frame=720 bytes; RET; semantic return type unknown.`
- **Confidence:** CONFIRMED for purpose; exact ABI remains a candidate.
- **Known callers:** None direct (not proof of no indirect calls)
- **Known callees:** `003afacd`
- **Native equivalent:** Recovered static interface only; no native runtime implementation.

## Observed cross-binary and indirect relationships

- `supercan.exe:00401000` → import thunk `0040107e` → `acknex.dll:1003db80` (`engine_open`).
- Starter loop `00401060` → thunk `00401078` → `acknex.dll:1003cc40` (`engine_frame`) → `1001b630` (frame body).
- Starter shutdown `00401069` → thunk `00401072` → `acknex.dll:1003ccf0` (`engine_close`).
- Engine compiled-file load `10010890` → header scanner `1002ee90` → shared decoder `10020f50`; allocation goes to global `1020c6b0`/`1020c7dc`.
- Compiled named-function enumeration `100fe2e0` → registration `10010ac0` → `main` selected at image offset **`005bb0bd`**. The decoded image's initial JMP independently reaches the same offset.
- WRS registration `1002a4a0` → indexer `10029ef0` → decoder `10020f50`; WRS4 directory records are 40 bytes, runtime resource index entries 48 bytes.
- WMB loading `1006ef30` → object converter `1006e4a0` → instantiation `100425c0` → entity creator `1003f1f0` → geometry cache/loader `1006f750` → `1006f4d0` → common resource reader `1002a790`.
- D3D initializer `1007dec0` → imported `Direct3DCreate9(32)`; device creation `1007db60` → `IDirect3D9` vtable +0x40.
- Physics `physX_load:10004c40` → SDK initialization `1000ff30` → imported `NxCreatePhysicsSDK(0x02080300,...)`.
- Physics `physX_run:10004c10` → simulation `10010a50`; `physX_destroy:10004cd0` → teardown `100102f0`.
- Physics character movement exports `10006a00`/`10006b90` → `1000fb00` → controller helper `10003760`; `pXcon_*` instead denotes constraints/joints.
- Physics contact/trigger callbacks → engine callback bridge `10012a50` → bound `engine_callscript4`; this edge is resolved from plugin registration, not a PE import.
- WMB palette `1006b700 → 1006a780 → 100335d0 → 10032ce0 → 10032ca0`, followed by D3D9 device vtable+`11c` (`SetPaletteEntries`, index71).

## Globals and recovered class boundaries

| Binary/address | Observed role | Confidence |
|---|---|---|
| acknex `1020bbc0`, extent `0xaf0` | Engine variable/function pointer table returned by open | CONFIRMED |
| acknex `1022ab80`, extent `0x11a8` | Startup/window/application state cleared by open | CONFIRMED |
| acknex `1022ab94` | Command-line string buffer | CONFIRMED |
| acknex `1022af94` | Engine startup/frame/exit state bits | HIGH CONFIDENCE |
| acknex `10228268` | Archive handle records, stride40 | CONFIRMED |
| acknex `10228274` | Resource index, stride48 | CONFIRMED |
| acknex `102152b0` | Shared LZSS ring (4096 bytes), initial first4078 spaces | CONFIRMED |
| acknex `1020c6b0` / `1020c7dc` | Allocated compiled image/code base pointers | CONFIRMED |
| acknex `10210874` / `10210878` | Compiled image length / selected main offset | CONFIRMED |
| acknex `10229a54` | Loaded/fixed-up starter WDF | CONFIRMED |
| acknex `10192f68` | RTTI `CD3DApplication` vtable | CONFIRMED |
| acknex D3D object +`204` / +`208` | IDirect3D9 / device pointers | CONFIRMED |
| ackphysX `10029eac` | Registered host engine API table | CONFIRMED |
| ackphysX `1002ac38` / `1002ac3c` | PhysX SDK / scene pointers | CONFIRMED |
| ackphysX `1002ac2c` / `1002ac40` | Controller manager / allocator | CONFIRMED |
| ackphysX entity +`270` | Actor-pointer cache | HIGH CONFIDENCE |

`vtables.json` exports 73 RTTI-identified engine tables and 40 physics-bridge tables, with raw consecutive function slots. Confirmed class names include `CD3DApplication`, `CTextureRenderer`, `CIncludeManager`, `DXFrame` and physics descriptor/callback classes. These names and virtual slot addresses do not establish complete original class definitions, member layouts or native implementations.

## Concrete next targets

Packed binding/relocation and the native continuation contract are recovered in `compiled-bindings.json` and `coroutine-abi.json`; they are no longer hypothetical next steps. The full movement chain `can_tunel_player:0059a563 → can_tunel_wait:0059a3aa → pfcan_main_roket:00580eeb` now has descriptor-complete source/CFG evidence, including all seven continuations and late collision/PhysX paths. `player_fizik_ekle:0041c5c4` initializes fields rather than creating an actor. The concrete movement implementation prerequisite is source-equivalent collision, registered actor/controller state, guide geometry and original scheduler/time semantics, not a generic movement loop.

Original menu startup is `main → oyun_anamenu_start:003fb510 → menu_sayfa_anamenu:003c69e2`, creating callback-driven page models. Its actual actor driver `nesne_menu_Can:003b0c45` resets bones, steers head/spine, submits `"otur"` before advancing phase, and obtains accessory transforms from named bones. The next native graphics boundary is the original named-clip/pose selector and sparse-face interpolation, then the recovered bone/hierarchy/strongest-four CPU/GPU deformation interface—not simply rendering all authored WMB records or using all authored influence lanes. Reader normal provenance must be followed per actual canonical/fallback route. Private contracts separate selection, actor deformation and application face/menu consumers.

Camera reconstruction must retain original mode/path data, fixed-point conversions and actual Catmull-Rom calls. The integration owner's original offline reference now reaches the first forest level and visibly responds to right-arrow input; this does not establish calibrated numeric behavior or native parity. Unresolved import targets/source types remain explicitly qualified; no launcher guard is patched.

No faithful native gameplay implementation is claimed by this database. Original source/decompilation remains local and uncommitted.

The bounded original-import call graph is `analysis/ghidra/exports/supercan-overlay.bin/indirect-callgraph.jsonl`. An observed run identified **189 actual CALL sites**:96 in `main`,3 in `can_tunel_player`,90 in `camera_path_loop`. Every row validates the original PIC prologue's `EBX=image+0x45` equation and an existing Ghidra instruction boundary; supported forms are direct `CALL [EBX+disp32]` and adjacent `MOV EAX,[EBX+disp32]; CALL EAX`. Target confidence is distinct:185 registered targets CONFIRMED,2 qualified export candidates HIGH CONFIDENCE,2 targets UNKNOWN. This is not the older decompiler-data-reference list, which explicitly did not establish calls. Other call forms/functions remain outside this bounded graph's coverage.


## Typed slot and visibility boundaries

Original metadata independently confirms ENTITY fields `pan+1c`, `flags+34`, `emask+60`, `skill[]+94`, `event+240`; 22 literal structure layouts and aliases are exported without invented array extents/sizeof. Representative decoded slots are `my:0028c541` (pointer to engine ENTITY-pointer storage), `nullvector:0028c595`, `camera:00266221`, `tunel_can_box:0028df61`, and `tunel_can_fizik:0028df65`. Metadata storage type `LONG` on an import/function slot is not a callable C signature.

Do not infer visibility from a similarly numbered flag in another structure: ordinary entity selection `acknex:10060e50` rejects `(ENTITY.flags&40100)==100`; explicit/layer draw `100636f0` requires bit100 clear. Bit10 alone is not that exclusion. Proven spatial-node resolver `10065790` and constructor `100425c0` establish the ENTITY pointer/field provenance; VIEW flags at+1c, MATERIAL flags at+f0 and geometry descriptor flags are different namespaces. Material callbacks can further reject submission. These observations do not justify hide-ID heuristics or declaring the all-authored-entity native inspector an original menu.

