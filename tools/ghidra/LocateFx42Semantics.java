// Read-only supplied-native42 target evidence, not a bytecode/container parser.
// Parent only: analyzeHeadless PROJECT_DIR PROJECT -process PROGRAM -noanalysis
//   -readOnly -scriptPath tools/ghidra -postScript LocateFx42Semantics.java
//   locate Game/d3dx9_42.dll PRIVATE_OUTPUT
// Then repeat with: export Game/d3dx9_42.dll PRIVATE_OUTPUT ADDRESS [ADDRESS ...]
// Referenced dispatch/output tables: data Game/d3dx9_42.dll PRIVATE_OUTPUT ADDRESS ...
// Choose addresses from actual locator/machine references; roles remain unassigned.
// Export reuses ExportMachineEvidence / ExportPrerequisites (C-only syntax tree off).
// Exact owned-only provider source: sprite-dds-metadata-source BINARY PRIVATE_OUTPUT
// Finite preflight/failed-child source: sprite-dds-preflight-cleanup-source BINARY PRIVATE_OUTPUT
// Missing exact entry fails closed; this mode never grants analysis/metadata repair.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.scalar.Scalar;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;

public class LocateFx42Semantics extends GhidraScript {
    private static final String SHA256 = "f8b9cfab7fffbc8f98e41aa439d72921dc180634a1febca2a9d41a0df35d3472";
    private static final int SIZE = 1892184;
    private static final String DDS_METADATA_ENTRY = "100ba5d3";
    private byte[] original;
    private final List<long[]> mappedOriginal = new ArrayList<>();
    private static final int MAX_HITS = 1024, MAX_REFS = 8192, MAX_FUNCTIONS = 512;
    private static final Set<String> ROOTS = new LinkedHashSet<>(Arrays.asList(
        "D3DXCreateEffect", "D3DXCreateEffectEx", "D3DXCreateEffectPool",
        "D3DXCreateEffectFromFileA", "D3DXCreateEffectFromFileW",
        "D3DXCreateEffectFromFileExA", "D3DXCreateEffectFromFileExW",
        "D3DXCreateEffectFromResourceA", "D3DXCreateEffectFromResourceW",
        "D3DXCreateEffectFromResourceExA", "D3DXCreateEffectFromResourceExW",
        "D3DXFindShaderComment", "D3DXGetShaderConstantTable", "D3DXGetShaderConstantTableEx"));
    private final Map<Long, String> literals = new LinkedHashMap<>();
    private final Map<Address, Function> seeds = new LinkedHashMap<>();
    private final Set<String> uniqueReferences = new LinkedHashSet<>();
    private int referenceVisits;

    private Map<String, Object> row(Object... values) {
        Map<String, Object> result = new LinkedHashMap<>();
        for (int i = 0; i < values.length; i += 2) result.put((String)values[i], values[i + 1]);
        return result;
    }
    private String addr(Address value) { return value == null ? null : value.toString(); }
    private String hex(byte[] bytes) {
        StringBuilder result = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) result.append(String.format("%02x", b & 255));
        return result.toString();
    }
    private Function containing(Address address) {
        return currentProgram.getFunctionManager().getFunctionContaining(address);
    }
    private String owner(Address address) {
        Function f = containing(address);
        return f == null ? null : addr(f.getEntryPoint());
    }
    private void seed(Address address) {
        Function f = containing(address);
        if (f != null) seeds.put(f.getEntryPoint(), f);
        if (seeds.size() > MAX_FUNCTIONS) throw new IllegalStateException("Function bound exceeded");
    }
    private Map<String, Object> ref(Reference r) {
        ++referenceVisits;
        String key = addr(r.getFromAddress()) + "|" + addr(r.getToAddress()) + "|" +
            r.getOperandIndex() + "|" + r.getReferenceType() + "|" + r.getSource();
        if (uniqueReferences.add(key) && uniqueReferences.size() > MAX_REFS)
            throw new IllegalStateException("Unique reference bound exceeded at " + key);
        return row("from", addr(r.getFromAddress()), "to", addr(r.getToAddress()),
            "type", r.getReferenceType().toString(), "operand_index", r.getOperandIndex(),
            "source_function", owner(r.getFromAddress()), "target_function", owner(r.getToAddress()));
    }
    private List<Object> incoming(Address address, boolean addSeeds) throws Exception {
        List<Object> result = new ArrayList<>();
        ReferenceIterator refs = currentProgram.getReferenceManager().getReferencesTo(address);
        while (refs.hasNext()) {
            monitor.checkCancelled();
            Reference r = refs.next();
            result.add(ref(r));
            if (addSeeds) seed(r.getFromAddress());
        }
        return result;
    }
    private void boundedHit(List<Object> hits, Object hit) {
        if (hits.size() >= MAX_HITS) throw new IllegalStateException("Literal hit bound exceeded");
        hits.add(hit);
    }
    private Map<String, Object> guard(Path binary) throws Exception {
        original = null;
        mappedOriginal.clear();
        if (Files.size(binary) != SIZE) throw new IllegalArgumentException("Not the supplied native42 size");
        byte[] bytes = Files.readAllBytes(binary);
        String digest = hex(MessageDigest.getInstance("SHA-256").digest(bytes));
        if (!SHA256.equals(digest)) throw new IllegalArgumentException("Supplied native42 SHA256 mismatch");
        ByteBuffer pe = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
        if (pe.getShort(0) != (short)0x5a4d) throw new IllegalArgumentException("Not MZ");
        int nt = pe.getInt(0x3c);
        if (nt < 0 || nt > bytes.length - 256 || pe.getInt(nt) != 0x4550 ||
            (pe.getShort(nt + 4) & 65535) != 0x14c || (pe.getShort(nt + 24) & 65535) != 0x10b)
            throw new IllegalArgumentException("Not x86 PE32");
        long imageBase = Integer.toUnsignedLong(pe.getInt(nt + 52));
        if (imageBase != 0x10000000L || currentProgram.getImageBase().getOffset() != imageBase ||
            currentProgram.getDefaultPointerSize() != 4 || currentProgram.getLanguage().isBigEndian() ||
            !SHA256.equalsIgnoreCase(currentProgram.getExecutableSHA256()))
            throw new IllegalArgumentException("Imported program identity/PE32/base does not match native42");
        // Check mapped section bytes as well: import metadata alone cannot exclude patches.
        int sectionCount = pe.getShort(nt + 6) & 65535;
        int sections = nt + 24 + (pe.getShort(nt + 20) & 65535);
        if (sectionCount > 96 || sections < 0 || sections > bytes.length - sectionCount * 40)
            throw new IllegalArgumentException("Invalid PE sections");
        long checked = 0;
        for (int i = 0; i < sectionCount; ++i) {
            monitor.checkCancelled();
            int s = sections + i * 40;
            long virtualSize = Integer.toUnsignedLong(pe.getInt(s + 8));
            long rva = Integer.toUnsignedLong(pe.getInt(s + 12));
            long rawSize = Integer.toUnsignedLong(pe.getInt(s + 16));
            long offset = Integer.toUnsignedLong(pe.getInt(s + 20));
            long count = Math.min(rawSize, virtualSize == 0 ? rawSize : virtualSize);
            if (offset > bytes.length || count > bytes.length - offset)
                throw new IllegalArgumentException("Invalid section file extent");
            for (long j = 0; j < count; j += 16384) {
                int n = (int)Math.min(16384, count - j);
                byte[] mapped = new byte[n];
                if (currentProgram.getMemory().getBytes(toAddr(imageBase + rva + j), mapped) != n)
                    throw new IllegalArgumentException("Imported section is not mapped");
                for (int k = 0; k < n; ++k)
                    if (mapped[k] != bytes[(int)(offset + j + k)])
                        throw new IllegalArgumentException("Imported bytes differ from native42 at RVA " + Long.toHexString(rva + j + k));
                checked += n;
            }
            mappedOriginal.add(new long[] { imageBase + rva, count, offset });
        }
        original = bytes;
        return row("path", binary.toString(), "sha256", digest, "size", bytes.length,
            "format", "x86_PE32", "image_base", String.format("%08x", imageBase),
            "program", currentProgram.getName(), "mapped_section_bytes_checked", checked);
    }
    private Map<String, Object> functionRow(Function f) throws Exception {
        List<Object> edges = new ArrayList<>(), dataRefs = new ArrayList<>();
        InstructionIterator instructions = currentProgram.getListing().getInstructions(f.getBody(), true);
        while (instructions.hasNext()) {
            monitor.checkCancelled();
            Instruction ins = instructions.next();
            for (Reference r : currentProgram.getReferenceManager().getReferencesFrom(ins.getAddress())) {
                if (r.getReferenceType().isCall() || r.getReferenceType().isJump()) edges.add(ref(r));
                else if (r.getReferenceType().isData()) dataRefs.add(ref(r));
            }
        }
        return row("entry", addr(f.getEntryPoint()), "name", f.getName(),
            "body_bytes", f.getBody().getNumAddresses(), "thunk", f.isThunk(),
            "incoming_entry_references", incoming(f.getEntryPoint(), false),
            "observed_call_or_jump_references", edges, "observed_data_references", dataRefs,
            "semantic_role", "unassigned_until_machine_review");
    }
    private void require(boolean condition, String failure) {
        if (!condition) throw new IllegalArgumentException(failure);
    }
    private String sha(byte[] bytes) throws Exception {
        return hex(MessageDigest.getInstance("SHA-256").digest(bytes));
    }
    private List<Object> ranges(AddressSetView body) {
        List<Object> result = new ArrayList<>();
        for (AddressRange range : body.getAddressRanges())
            result.add(row("min", addr(range.getMinAddress()), "max", addr(range.getMaxAddress())));
        return result;
    }
    private long originalFileOffset(Address at, int count) {
        long start = at.getOffset();
        require(original != null && at.getAddressSpace().equals(currentProgram.getAddressFactory().getDefaultAddressSpace()) &&
            count > 0 && start >= 0 && start + count <= 0x100000000L, "Invalid original-backed extent at " + at);
        for (long[] extent : mappedOriginal) {
            if (start < extent[0] || start + count > extent[0] + extent[1]) continue;
            long offset = extent[2] + start - extent[0];
            require(offset >= 0 && offset + count <= original.length, "Original-backed file extent exceeds guarded PE at " + at);
            return offset;
        }
        throw new IllegalArgumentException("Current-owned extent is not completely original-backed: " + at + "/" + count);
    }
    private byte[] originalBackedBytes(Address at, int count) throws Exception {
        long offset = originalFileOffset(at, count);
        byte[] raw = new byte[count];
        require(currentProgram.getMemory().getBytes(at, raw) == count, "Incomplete mapped current-owned bytes at " + at);
        for (int i = 0; i < count; ++i)
            require(raw[i] == original[(int)offset + i], "Current-owned byte differs from original PE at " + at.add(i));
        return raw;
    }
    private Map<String, Object> storedAbi(Function f) {
        List<Object> parameters = new ArrayList<>();
        for (Parameter p : f.getParameters())
            parameters.add(row("name", p.getName(), "type", p.getDataType().getPathName(),
                "storage", p.getVariableStorage().toString(), "bytes", p.getLength()));
        return row("calling_convention", f.getCallingConventionName(),
            "return_type", f.getReturnType().getPathName(), "parameters", parameters);
    }
    private void requireCompleteMachine(Function f, Path path) throws Exception {
        Gson json = new GsonBuilder().serializeNulls().create();
        try (java.io.BufferedReader reader = Files.newBufferedReader(path)) {
            String line = reader.readLine();
            require(line != null, "Missing machine function header");
            JsonObject header = JsonParser.parseString(line).getAsJsonObject();
            require(header.get("kind").getAsString().equals("function") &&
                header.get("entry").getAsString().equals(addr(f.getEntryPoint())) &&
                header.get("program").getAsString().equals(currentProgram.getName()) &&
                header.get("body_owned_bytes").getAsLong() == f.getBody().getNumAddresses() &&
                header.get("body_ranges").equals(json.toJsonTree(ranges(f.getBody()))),
                "Machine selection/body differs from exact existing provider entry");
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                monitor.checkCancelled();
                Instruction ins = it.next();
                line = reader.readLine();
                require(line != null, "Missing machine instruction at " + ins.getAddress());
                JsonObject record = JsonParser.parseString(line).getAsJsonObject();
                require(record.get("kind").getAsString().equals("instruction") &&
                    record.get("address").getAsString().equals(addr(ins.getAddress())) &&
                    record.get("length").getAsInt() == ins.getLength() &&
                    record.get("raw_bytes_hex").getAsString().equals(hex(ins.getBytes())) &&
                    record.get("flow_override").getAsString().equals(ins.getFlowOverride().toString()) &&
                    record.get("current_flow_type").getAsString().equals(ins.getFlowType().toString()) &&
                    record.get("default_flow_type").getAsString().equals(ins.getPrototype().getFlowType(ins.getInstructionContext()).toString()) &&
                    record.get("fallthrough").equals(json.toJsonTree(addr(ins.getFallThrough()))) &&
                    record.get("default_fallthrough").equals(json.toJsonTree(addr(ins.getDefaultFallThrough()))) &&
                    record.get("flows").isJsonArray() && record.get("default_flows").isJsonArray() &&
                    record.get("operand_objects").isJsonArray() && record.get("references_from").isJsonArray(),
                    "Incomplete/different machine record at " + ins.getAddress());
            }
            require(reader.readLine() == null, "Machine contains records beyond the one exact current-owned function");
        }
    }
    private Map<String, Object> spriteDdsFunctionSource(String requested, Map<String, Object> identity, Path out, boolean rejectThunk) throws Exception {
        Map<String, Object> coverage = new LinkedHashMap<>();
        Map<String, Object> definition = row("requested_entry", requested, "status", "NOT_CHECKED",
            "function_created", false, "containing_function_substituted", false);
        Map<String, Object> evidence = row("explicit_full_C_and_machine_entries", Collections.singletonList(requested),
            "existing_function_definitions", Collections.singletonList(definition),
            "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "all current-owned ranges/instructions only, not whole original CFG, native ABI, returning callee, provider output/error/cleanup semantics or Sprite owner/factory proof; stored ABI/NoReturn/flow/override values are current annotations",
            "callee_caller_data_literal_RAM_catalog_or_other_provider_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "unowned_bytes_exported", false,
            "original_or_provider_execution", false, "missing_target_grants_analysis_repair", false);
        Map<String, Object> manifest = row("schema", 1, "mode", "sprite-dds-metadata-source",
            "program_guard", identity, "success", false, "evidence", evidence, "failure", null);
        String stage = "exact_existing_function_selection";
        try {
            Address entry = toAddr(requested);
            Function f = currentProgram.getFunctionManager().getFunctionAt(entry);
            definition.put("status", f == null ? "ABSENCE" : f.isExternal() ? "EXTERNAL_REJECTED" :
                !f.getEntryPoint().equals(entry) ? "ENTRY_MISMATCH_REJECTED" :
                rejectThunk && f.isThunk() ? "THUNK_REJECTED" : "EXISTING_INTERNAL_FUNCTION_AT_ENTRY");
            require(f != null, "ABSENCE: no exact existing FunctionAt(" + requested + "); no substitution or analysis repair permitted");
            require(!f.isExternal() && f.getEntryPoint().equals(entry), "Not the exact internal existing provider entry");
            require(!rejectThunk || !f.isThunk(), "THUNK_REJECTED: exact preflight/cleanup source must be nonthunk");
            stage = "current_owned_original_byte_coverage";
            List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>(), frontiers = new ArrayList<>();
            coverage.putAll(row("entry", requested, "name", f.getName(), "stored_abi", storedAbi(f),
                "stored_no_return_annotation", f.hasNoReturn(), "existing_is_thunk", f.isThunk(),
                "body_ranges", ranges(f.getBody()), "body_owned_bytes", f.getBody().getNumAddresses(),
                "raw_body_range_hashes", rawRanges, "owned_instruction_hashes", instructionHashes,
                "native_CALL_fallthrough_outside_current_owned_body", frontiers, "owned_instruction_gap_free", false));
            AddressSet instructionBytes = new AddressSet();
            int count = 0;
            String coverageFailure = null;
            try {
                require(f.getBody().contains(entry), "Exact function body does not own its entry");
                require(f.getBody().getNumAddresses() > 0 && f.getBody().getNumAddresses() <= 1048576,
                    "Empty current-owned provider body or 1MiB export bound exceeded");
                for (AddressRange range : f.getBody().getAddressRanges()) {
                    monitor.checkCancelled();
                    long length = range.getLength();
                    require(length > 0 && length <= 1048576, "Invalid current-owned provider range extent");
                    byte[] raw = originalBackedBytes(range.getMinAddress(), (int)length);
                    rawRanges.add(row("min", addr(range.getMinAddress()), "max", addr(range.getMaxAddress()),
                        "bytes", length, "original_file_offset", originalFileOffset(range.getMinAddress(), (int)length),
                        "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
                }
                InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
                while (it.hasNext()) {
                    monitor.checkCancelled();
                    Instruction ins = it.next();
                    require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()),
                        "Provider instruction exceeds current-owned body at " + ins.getAddress());
                    byte[] raw = ins.getBytes();
                    require(raw.length == ins.getLength() &&
                        Arrays.equals(raw, originalBackedBytes(ins.getAddress(), ins.getLength())),
                        "Provider instruction differs from original backing at " + ins.getAddress());
                    instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                    ++count;
                    instructionHashes.add(row("address", addr(ins.getAddress()), "length", ins.getLength(),
                        "raw_sha256", sha(raw), "stored_flow_override", ins.getFlowOverride().toString(),
                        "current_flow_type", ins.getFlowType().toString(),
                        "native_default_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                        "all_raw_bytes_equal_original_backing", true));
                    if (ins.getPrototype().getFlowType(ins.getInstructionContext()).isCall()) {
                        Address nativeNext = ins.getMaxAddress().addNoWrap(1);
                        if (!f.getBody().contains(nativeNext))
                            frontiers.add(row("owned_CALL_instruction", addr(ins.getAddress()),
                                "native_potential_fallthrough", addr(nativeNext),
                                "stored_flow_override", ins.getFlowOverride().toString(),
                                "default_fallthrough", addr(ins.getDefaultFallThrough()),
                                "effective_fallthrough", addr(ins.getFallThrough()),
                                "qualification", "current annotations may omit a returning CALL continuation even with false function NoReturn; no callee ABI/return or unowned continuation bytes proved, exported or repaired"));
                    }
                }
            } catch (Exception error) {
                coverageFailure = error.toString();
            }
            AddressSet gaps = new AddressSet(f.getBody());
            gaps.delete(instructionBytes);
            boolean entryInstruction = currentProgram.getListing().getInstructionAt(entry) != null;
            boolean complete = coverageFailure == null && count > 0 && gaps.isEmpty() && entryInstruction;
            coverage.putAll(row("instruction_ranges", ranges(instructionBytes),
                "instruction_bytes", instructionBytes.getNumAddresses(), "instruction_count", count,
                "non_instruction_body_ranges", ranges(gaps), "instruction_at_exact_entry", entryInstruction,
                "owned_instruction_gap_free", complete, "coverage_failure", coverageFailure));
            require(coverageFailure == null, "Original-byte/current-owned coverage failure: " + coverageFailure);
            require(count > 0, "No current-owned provider instructions");
            require(entryInstruction, "Missing instruction at exact provider entry");
            require(gaps.isEmpty(), "Current-owned provider instruction union has non-instruction gaps: " + ranges(gaps));
            stage = "complete_exact_owned_machine_export";
            // Selection and gap-free original-backed coverage are established before the legacy machine helper.
            // Its output must match this exact function and every owned instruction, with no extra records.
            runScript("ExportMachineEvidence.java", new String[] { out.toString(), requested });
            Path machine = out.resolve(currentProgram.getName()).resolve("machine/" + requested + ".jsonl");
            requireCompleteMachine(f, machine);
            coverage.put("machine", machine.toString());
            coverage.put("machine_sha256", sha(Files.readAllBytes(machine)));
            stage = "fresh_full_exact_function_C";
            Path source = out.resolve(currentProgram.getName()).resolve("decompiled/" + requested + ".c");
            DecompInterface decompiler = new DecompInterface();
            try {
                decompiler.toggleSyntaxTree(false);
                require(decompiler.openProgram(currentProgram), "Unable to open exact provider program for decompile");
                DecompileResults result = decompiler.decompileFunction(f, 180, monitor);
                evidence.put("decompile", row("entry", requested, "success", result.decompileCompleted(),
                    "error", result.getErrorMessage(), "timeout_seconds", 180, "syntax_tree", false));
                require(result.decompileCompleted() && result.getDecompiledFunction() != null,
                    "Full exact-function C failed: " + result.getErrorMessage());
                String c = result.getDecompiledFunction().getC();
                require(c != null && !c.isEmpty(), "Empty exact-function C");
                Files.createDirectories(source.getParent());
                Files.writeString(source, c);
            } finally {
                decompiler.dispose();
            }
            evidence.put("functions", Collections.singletonList(row("entry", requested,
                "source", source.toString(), "source_bytes", Files.size(source), "source_sha256", sha(Files.readAllBytes(source)),
                "machine", machine.toString(), "machine_sha256", coverage.get("machine_sha256"),
                "full_source_success", true, "syntax_tree", false, "source_truncation", false,
                "source_revision", "fresh exact-function C and complete current-owned original-backed machine; not full original CFG")));
            evidence.put("function_source_complete", true);
            manifest.put("success", true);
        } catch (Exception error) {
            manifest.put("failure", row("stage", stage, "reason", error.toString(), "fail_closed", true));
        }
        return manifest;
    }
    private void spriteDdsSource(Path binary, Path out, String mode) throws Exception {
        Files.createDirectories(out);
        boolean wrapper = mode.equals("sprite-dds-metadata-source");
        String[] entries = wrapper ? new String[] { DDS_METADATA_ENTRY } :
            mode.equals("sprite-dds-reader-lifetime-source") ? new String[] { "100cb90d", "100cb92b", "100d023b" } :
            mode.equals("sprite-dds-header-format-source") ? new String[] { "100ce48c", "100ba5ad" } :
            mode.equals("sprite-dds-preflight-cleanup-source") ? new String[] { "100ceb6d", "100cd877", "100cb98b" } :
            new String[] { "100ba385" };
        List<Object> definitions = new ArrayList<>(), sources = new ArrayList<>();
        Map<String, Object> coverage = new LinkedHashMap<>(), failures = new LinkedHashMap<>();
        for (String entry : entries)
            definitions.add(row("requested_entry", entry, "status", "NOT_CHECKED",
                "function_created", false, "containing_function_substituted", false));
        Map<String, Object> evidence = row("explicit_full_C_and_machine_entries", Arrays.asList(entries),
            "existing_function_definitions", definitions, "current_owned_coverage", coverage,
            "functions", sources, "entry_failures", failures, "function_source_complete", false,
            "source_completeness_scope", "all current-owned ranges/instructions only, not whole original CFG, ABI, callee semantics or provider equivalence; stored ABI/NoReturn/flow/override values remain annotations",
            "callee_caller_data_literal_RAM_catalog_or_other_provider_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "unowned_bytes_exported", false,
            "original_or_provider_execution", false, "missing_target_grants_analysis_repair", false);
        Map<String, Object> manifest = row("schema", 1, "mode", mode,
            "program_guard", null, "success", false, "evidence", evidence, "failure", null);
        try {
            Map<String, Object> identity = guard(binary);
            identity.put("imported_executable_sha256", currentProgram.getExecutableSHA256());
            identity.put("whole_file_sha256_and_size_verified", true);
            identity.put("mapped_section_bytes_equal_original", true);
            manifest.put("program_guard", identity);
            if (wrapper) {
                manifest = spriteDdsFunctionSource(DDS_METADATA_ENTRY, identity, out, false);
            } else {
                definitions.clear();
                for (String entry : entries) {
                    Map<String, Object> result = spriteDdsFunctionSource(entry, identity, out,
                        mode.equals("sprite-dds-preflight-cleanup-source"));
                    Map<String, Object> perEntry = (Map<String, Object>)result.get("evidence");
                    List<?> selected = (List<?>)perEntry.get("existing_function_definitions");
                    definitions.add(selected.get(0));
                    Map<String, Object> owned = (Map<String, Object>)perEntry.get("current_owned_coverage");
                    owned.put("entry", entry);
                    owned.put("function_source_complete", perEntry.get("function_source_complete"));
                    owned.put("source_selection", selected.get(0));
                    owned.put("failure", result.get("failure"));
                    owned.put("decompile", perEntry.get("decompile"));
                    coverage.put(entry, owned);
                    if (perEntry.containsKey("functions")) sources.addAll((List<?>)perEntry.get("functions"));
                    if (!Boolean.TRUE.equals(result.get("success"))) failures.put(entry, result.get("failure"));
                }
                boolean complete = failures.isEmpty() && sources.size() == entries.length;
                evidence.put("function_source_complete", complete);
                manifest.put("success", complete);
                if (!complete) manifest.put("failure", row("stage", "exact_selected_current_owned_sources",
                    "reason", "One or more exact source entries failed; see entry_failures", "fail_closed", true));
            }
        } catch (Exception error) {
            manifest.put("failure", row("stage", "original42_program_guard_or_source_envelope",
                "reason", error.toString(), "fail_closed", true));
        } finally {
            Files.writeString(out.resolve(mode + "-output.json"),
                new GsonBuilder().serializeNulls().setPrettyPrinting().create().toJson(manifest));
        }
    }
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length > 0 && (args[0].equals("sprite-dds-metadata-source") ||
                args[0].equals("sprite-dds-reader-lifetime-source") || args[0].equals("sprite-dds-header-format-source") ||
                args[0].equals("sprite-dds-format-info-source") || args[0].equals("sprite-dds-preflight-cleanup-source"))) {
            require(args.length == 3, args[0] + " BINARY PRIVATE_OUTPUT; no address or expansion arguments");
            spriteDdsSource(Paths.get(args[1]), Paths.get(args[2]), args[0]);
            return;
        }
        if (args.length < 3 || !(args[0].equals("locate") || args[0].equals("export") || args[0].equals("data")))
            throw new IllegalArgumentException("locate|export|data BINARY PRIVATE_OUTPUT [ADDRESS ...]");
        Map<String, Object> identity = guard(Paths.get(args[1]));
        Path out = Paths.get(args[2]);
        Files.createDirectories(out);
        if (args[0].equals("data")) {
            if (args.length < 4 || args.length > 35) throw new IllegalArgumentException("Data needs 1..32 observed addresses");
            List<Object> snapshots = new ArrayList<>();
            for (int i = 3; i < args.length; ++i) {
                Address at = toAddr(args[i]);
                MemoryBlock block = currentProgram.getMemory().getBlock(at);
                if (block == null || !block.isInitialized() || block.isOverlay())
                    throw new IllegalArgumentException("No mapped native data at " + args[i]);
                int count = (int)Math.min(256, block.getEnd().subtract(at) + 1);
                byte[] bytes = new byte[count];
                if (currentProgram.getMemory().getBytes(at, bytes) != count)
                    throw new IllegalArgumentException("Incomplete native data snapshot");
                ByteBuffer words = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
                List<Object> pointers = new ArrayList<>(), refs = new ArrayList<>();
                for (int offset = 0; offset + 4 <= count; offset += 4) {
                    Address slot = at.add(offset);
                    refs.add(row("address", addr(slot), "references_to", incoming(slot, false)));
                    long value = Integer.toUnsignedLong(words.getInt(offset));
                    Function target = currentProgram.getFunctionManager().getFunctionAt(toAddr(value));
                    if (target != null && !target.isExternal())
                        pointers.add(row("slot", addr(slot), "raw_dword", String.format("%08x", value),
                            "existing_function_entry", addr(target.getEntryPoint())));
                }
                snapshots.add(row("address", addr(at), "block", block.getName(), "size", count,
                    "raw_bytes_hex", hex(bytes), "slot_references", refs, "possible_function_pointers", pointers,
                    "semantic_role", "unassigned; pointer equality alone does not prove dispatch"));
            }
            Files.writeString(out.resolve("original42-semantic-data.json"), new GsonBuilder().serializeNulls().setPrettyPrinting().create()
                .toJson(row("schema", 1, "identity", identity, "snapshots", snapshots)));
            return;
        }
        if (args[0].equals("export")) {
            if (args.length < 4 || args.length > 35) throw new IllegalArgumentException("Export needs 1..32 observed addresses");
            LinkedHashSet<String> entries = new LinkedHashSet<>();
            long bodyBytes = 0;
            for (int i = 3; i < args.length; ++i) {
                Function f = containing(toAddr(args[i]));
                if (f == null || f.isExternal()) throw new IllegalArgumentException("No internal existing function at " + args[i]);
                if (entries.add(addr(f.getEntryPoint()))) bodyBytes += f.getBody().getNumAddresses();
            }
            if (bodyBytes > 1048576) throw new IllegalArgumentException("Export body-byte bound exceeded");
            String[] exportArgs = new String[entries.size() + 1];
            exportArgs[0] = out.toString();
            int n = 1; for (String entry : entries) exportArgs[n++] = entry;
            runScript("ExportMachineEvidence.java", exportArgs);
            runScript("ExportPrerequisites.java", exportArgs);
            Files.writeString(out.resolve("original42-semantic-export.json"), new GsonBuilder().setPrettyPrinting().create()
                .toJson(row("schema", 1, "identity", identity, "function_entries", entries,
                    "body_bytes", bodyBytes, "semantic_claims", "none; inspect machine and C exports")));
            return;
        }
        if (args.length != 3) throw new IllegalArgumentException("Locate does not accept guessed addresses");
        literals.put(0x53455250L, "PRES"); literals.put(0x434c5846L, "FXLC");
        literals.put(0x54494c43L, "CLIT"); literals.put(0x49535250L, "PRSI");
        literals.put(0x42415443L, "CTAB");
        Map<Long, String> signatures = new LinkedHashMap<>();
        signatures.put(0x7ff00000L, "FXLC_opcode_mask");
        signatures.put(0x46580000L, "FXLC_version_signature");
        signatures.put(0x54580100L, "PRES_version_signature");
        List<Object> exports = new ArrayList<>(), scalarHits = new ArrayList<>(), dataHits = new ArrayList<>();
        Set<String> observedRoots = new LinkedHashSet<>();
        SymbolIterator symbols = currentProgram.getSymbolTable().getAllSymbols(true);
        while (symbols.hasNext()) {
            Symbol symbol = symbols.next();
            if (!ROOTS.contains(symbol.getName()) || !currentProgram.getSymbolTable().isExternalEntryPoint(symbol.getAddress())) continue;
            observedRoots.add(symbol.getName()); seed(symbol.getAddress());
            exports.add(row("name", symbol.getName(), "address", addr(symbol.getAddress()),
                "function", owner(symbol.getAddress()), "source", symbol.getSource().toString()));
        }
        InstructionIterator instructions = currentProgram.getListing().getInstructions(true);
        long instructionCount = 0;
        while (instructions.hasNext()) {
            monitor.checkCancelled();
            Instruction ins = instructions.next(); ++instructionCount;
            for (int op = 0; op < ins.getNumOperands(); ++op) {
                for (Object object : ins.getOpObjects(op)) {
                    if (!(object instanceof Scalar)) continue;
                    Scalar scalar = (Scalar)object;
                    long value = scalar.getUnsignedValue();
                    String name = literals.containsKey(value) ? literals.get(value) : signatures.get(value);
                    if (name == null) continue;
                    seed(ins.getAddress());
                    boundedHit(scalarHits, row("address", addr(ins.getAddress()), "function", owner(ins.getAddress()),
                        "operand_index", op, "scalar_bits", scalar.bitLength(), "value", String.format("%08x", value),
                        "locator", name, "text", ins.toString(), "raw_bytes_hex", hex(ins.getBytes())));
                }
            }
        }
        if (instructionCount == 0) throw new IllegalArgumentException("Parent must analyze native42 before locating targets");
        // FourCC data locators only in non-executable initialized program memory.
        // Every retained hit has real program references; no corpus byte search is performed.
        for (MemoryBlock block : currentProgram.getMemory().getBlocks()) {
            if (!block.isInitialized() || block.isExecute() || block.isOverlay()) continue;
            for (long offset = 0; offset + 4 <= block.getSize(); offset += 4) {
                monitor.checkCancelled();
                Address at = block.getStart().add(offset);
                long value = Integer.toUnsignedLong(currentProgram.getMemory().getInt(at));
                if (!literals.containsKey(value)) continue;
                List<Object> refs = incoming(at, true);
                if (refs.isEmpty()) continue;
                boundedHit(dataHits, row("address", addr(at), "block", block.getName(),
                    "locator", literals.get(value), "value", String.format("%08x", value), "references_to", refs));
            }
        }
        Map<Address, Function> candidates = new LinkedHashMap<>(seeds);
        // One-hop frontier identities only; do not inspect all shared-runtime neighbors.
        for (Function f : seeds.values()) {
            for (Function c : f.getCalledFunctions(monitor)) if (!c.isExternal()) candidates.put(c.getEntryPoint(), c);
            for (Function c : f.getCallingFunctions(monitor)) if (!c.isExternal()) candidates.put(c.getEntryPoint(), c);
        }
        if (candidates.size() > MAX_FUNCTIONS) throw new IllegalStateException("Candidate graph bound exceeded");
        List<Object> functions = new ArrayList<>();
        for (Function f : candidates.values()) {
            if (seeds.containsKey(f.getEntryPoint())) functions.add(functionRow(f));
            else functions.add(row("entry", addr(f.getEntryPoint()), "name", f.getName(),
                "body_bytes", f.getBody().getNumAddresses(), "thunk", f.isThunk(),
                "evidence_scope", "observed_one_hop_frontier_identity; select for detailed export",
                "semantic_role", "unassigned_until_machine_review"));
        }
        Set<String> missing = new LinkedHashSet<>(ROOTS); missing.removeAll(observedRoots);
        Files.writeString(out.resolve("original42-semantic-targets.json"), new GsonBuilder().serializeNulls().setPrettyPrinting().create()
            .toJson(row("schema", 1, "identity", identity, "exports", exports, "unobserved_root_names", missing,
                "decoded_instructions_scanned", instructionCount, "instruction_scalar_hits", scalarHits,
                "referenced_data_literals", dataHits, "functions", functions,
                "graph_depth", "complete seed references; one observed caller/callee hop identities only",
                "unique_references", uniqueReferences.size(), "reference_visits", referenceVisits,
                "limitations", Arrays.asList("No new disassembly/function creation", "Unanalyzed code can produce missing targets",
                    "Indirect dispatch requires machine/data-reference follow-up", "Locators do not assign PRSI fields or arithmetic semantics"))));
        println("Guarded native42 targets exported: " + candidates.size() + " observed functions");
    }
}
