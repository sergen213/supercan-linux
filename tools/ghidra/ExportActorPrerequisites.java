// Exact original actor prerequisite evidence; image bytes are never written.
// Parent only: -noanalysis -postScript ExportActorPrerequisites.java MODE BINARY OUTPUT
// Modes repair|engine|engine-supplement|actor-concrete|actor-concrete-supplement|actor-concrete-next|actor-concrete-leaf|actor-concrete-services|actor-services-next|actor-text-regions|actor-text-delimiter|sprite-resource-owner-source|sprite-resource-backend-source|sprite-dds-boundary-source|sprite-resource-retirement-source|sprite-resource-retirement-leaf-source|sprite-arena-lifetime-source|sprite-decimal-converter-source|sprite-count-algorithm-source|continuation|clock-input|clock-input-data|clock-input-followup|clock-input-definition-flow|clock-input-selected-rows|clock-input-wait-leaves|clock-input-wait-thunk|overlay|overlay-data; only repair writes project metadata.
// Additional strict source-only modes: sprite-cache-copy-source|sprite-vector-bulk-source BINARY PRIVATE_OUTPUT.
// overlay-data is an optional raw-storage artifact, not needed for actor source closure.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.Array;
import ghidra.program.model.pcode.*;
import ghidra.program.model.symbol.*;
import com.google.gson.*;
import java.nio.*;
import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;

public class ExportActorPrerequisites extends GhidraScript {
    private static final String ENGINE_SHA = "83b39f0e1136b5d4664036f1b5360ece041a51b5c1ab417e4ec82cd8b3bc71d3";
    private static final String OVERLAY_SHA = "964e8d7007d7c0bf715bb6b0e03316bd2975c46fdc1adb963e92d94359ea848d";
    private static final int OVERLAY_SIZE = 10645504;
    private static final long MODEL = 0x32822c, MODEL_END = 0x32a454;
    private static final String[] ENGINE = {"100162a0", "100163a0", "10045700",
        "10083ab0", "10083d90", "10083ce0", "10083dd0", "10084400", "100843f0",
        "10084050", "10085ac0", "10087c70", "1003f370", "10045750"};
    private static final String[] COMPANIONS = {"10044090", "10041d20", "1003fa80", "10045960",
        "1006e4a0", "10042d80", "1006aee0", "1006f750", "1006f4d0", "1002a790"};
    private static final long[] LITERALS = {0x10192af0L, 0x10194c40L, 0x101f4e9cL,
        0x101f4ea0L, 0x101f4ea4L, 0x101945b8L};
    private final Gson json = new GsonBuilder().serializeNulls().setPrettyPrinting().create();
    private byte[] original;
    private Path output, programOutput;
    private Map<String,Object> programGuard;

    private void require(boolean condition, String message) {
        if (!condition) throw new IllegalArgumentException(message);
    }
    private Map<String,Object> row(Object... fields) {
        Map<String,Object> result = new LinkedHashMap<>();
        for (int i = 0; i < fields.length; i += 2) result.put((String)fields[i], fields[i + 1]);
        return result;
    }
    private String address(Address a) { return a == null ? null : a.toString(); }
    private String hex(byte[] bytes) { return HexFormat.of().formatHex(bytes); }
    private byte[] bytes(long at, int count) throws Exception {
        byte[] result = new byte[count];
        require(currentProgram.getMemory().getBytes(toAddr(at), result) == count,
            "Incomplete mapped bytes at " + Long.toHexString(at));
        return result;
    }
    private String sha(byte[] bytes) throws Exception {
        return hex(MessageDigest.getInstance("SHA-256").digest(bytes));
    }
    private void compare(long at, int fileOffset, int count) throws Exception {
        require(fileOffset >= 0 && count >= 0 && fileOffset <= original.length - count,
            "Invalid original file extent");
        for (int offset = 0; offset < count;) {
            monitor.checkCancelled();
            int n = Math.min(65536, count - offset);
            byte[] mapped = bytes(at + offset, n);
            for (int i = 0; i < n; ++i)
                require(mapped[i] == original[fileOffset + offset + i],
                    "Original mapped-byte mismatch at " + Long.toHexString(at + offset + i));
            offset += n;
        }
    }
    private Map<String,Object> guard(Path binary, boolean overlay) throws Exception {
        original = Files.readAllBytes(binary);
        String expected = overlay ? OVERLAY_SHA : ENGINE_SHA;
        require(expected.equals(sha(original)), "Original file SHA256 mismatch");
        require(currentProgram.getDefaultPointerSize() == 4 &&
            !currentProgram.getLanguage().isBigEndian() &&
            currentProgram.getLanguage().getLanguageDescription().getSize() == 32 &&
            currentProgram.getRegister("ESP") != null, "Expected little-endian x86-32 program");
        List<Object> extents = new ArrayList<>();
        if (overlay) {
            require(original.length == OVERLAY_SIZE &&
                currentProgram.getName().equals("supercan-overlay.bin") &&
                currentProgram.getImageBase().getOffset() == 0 &&
                currentProgram.getMemory().getMinAddress().getOffset() == 0 &&
                currentProgram.getMemory().getMaxAddress().getOffset() == OVERLAY_SIZE - 1,
                "Expected complete decoded image at zero offset");
            compare(0, 0, OVERLAY_SIZE);
            extents.add(row("address", "00000000", "file_offset", 0, "bytes", OVERLAY_SIZE));
        } else {
            ByteBuffer pe = ByteBuffer.wrap(original).order(ByteOrder.LITTLE_ENDIAN);
            require(original.length >= 256 && pe.getShort(0) == (short)0x5a4d, "Expected MZ");
            int nt = pe.getInt(0x3c);
            require(nt >= 0 && nt <= original.length - 256 && pe.getInt(nt) == 0x4550 &&
                (pe.getShort(nt + 4) & 65535) == 0x14c &&
                (pe.getShort(nt + 24) & 65535) == 0x10b, "Expected x86 PE32");
            long base = Integer.toUnsignedLong(pe.getInt(nt + 52));
            require(base == 0x10000000L && currentProgram.getImageBase().getOffset() == base &&
                ENGINE_SHA.equalsIgnoreCase(currentProgram.getExecutableSHA256()) &&
                currentProgram.getName().equals("acknex.dll"), "Imported acknex identity differs");
            int count = pe.getShort(nt + 6) & 65535;
            int sectionTable = nt + 24 + (pe.getShort(nt + 20) & 65535);
            long headers = Integer.toUnsignedLong(pe.getInt(nt + 84));
            require(count > 0 && count <= 96 && sectionTable >= 0 &&
                sectionTable <= original.length - count * 40 && headers >= sectionTable + count * 40 &&
                headers <= original.length, "Invalid PE header/section coverage");
            compare(base, 0, (int)headers);
            extents.add(row("kind", "headers", "address", address(toAddr(base)),
                "file_offset", 0, "bytes", headers));
            for (int i = 0; i < count; ++i) {
                int s = sectionTable + i * 40;
                long rva = Integer.toUnsignedLong(pe.getInt(s + 12));
                long rawSize = Integer.toUnsignedLong(pe.getInt(s + 16));
                long virtualSize = Integer.toUnsignedLong(pe.getInt(s + 8));
                long offset = Integer.toUnsignedLong(pe.getInt(s + 20));
                long mappedCount = Math.min(rawSize, virtualSize == 0 ? rawSize : virtualSize);
                require(offset <= original.length && rawSize <= original.length - offset &&
                    base + rva + mappedCount <= 0x100000000L, "Invalid PE raw section extent");
                compare(base + rva, (int)offset, (int)mappedCount);
                extents.add(row("kind", "section", "section_index", i, "address", address(toAddr(base + rva)),
                    "file_offset", offset, "raw_size", rawSize, "virtual_size", virtualSize,
                    "mapped_bytes_checked", mappedCount, "unmapped_padding_file_sha_guarded", rawSize - mappedCount));
            }
        }
        return row("binary", binary.toString(), "sha256", expected, "size", original.length,
            "program", currentProgram.getName(), "imported_sha256", currentProgram.getExecutableSHA256(),
            "image_base", address(currentProgram.getImageBase()), "mapped_original_extents", extents,
            "all_required_mapped_bytes_equal_original", true);
    }
    private Function function(long at, boolean entry) {
        Function f = entry ? getFunctionAt(toAddr(at)) : getFunctionContaining(toAddr(at));
        require(f != null && !f.isExternal(), "Missing internal function at " + Long.toHexString(at));
        return f;
    }
    private List<Object> ranges(AddressSetView set) {
        List<Object> result = new ArrayList<>();
        for (AddressRange r : set.getAddressRanges())
            result.add(row("min", address(r.getMinAddress()), "max", address(r.getMaxAddress())));
        return result;
    }
    private List<String> pcode(PcodeOp[] operations) {
        List<String> result = new ArrayList<>();
        for (PcodeOp op : operations) result.add(op.toString());
        return result;
    }
    private Map<String,Object> instruction(Instruction ins) throws Exception {
        require(ins != null, "Missing instruction");
        return row("address", address(ins.getAddress()), "length", ins.getLength(),
            "raw_bytes_hex", hex(ins.getBytes()), "text", ins.toString(),
            "flow_override", ins.getFlowOverride().toString(), "fallthrough", address(ins.getFallThrough()),
            "prototype_fallthrough", address(ins.getPrototype().getFallThrough(ins.getInstructionContext())),
            "raw_pcode", pcode(ins.getPcode(false)), "effective_pcode", pcode(ins.getPcode(true)));
    }
    private Instruction directCall(long at, String expected, long target) throws Exception {
        Instruction ins = getInstructionAt(toAddr(at));
        byte[] raw = bytes(at, 5);
        require(ins != null && ins.getLength() == 5 && raw[0] == (byte)0xe8 &&
            (expected == null || expected.equals(hex(raw))) &&
            at + 5 + ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).getInt(1) == target,
            "Raw E8 target/bytes differ at " + Long.toHexString(at));
        require(ins.getPrototype().getFlowType(ins.getInstructionContext()).isCall() &&
            Arrays.equals(ins.getDefaultFlows(), new Address[]{toAddr(target)}) &&
            toAddr(at + 5).equals(ins.getPrototype().getFallThrough(ins.getInstructionContext())),
            "Native CALL/default fallthrough differs at " + Long.toHexString(at));
        int calls = 0;
        for (PcodeOp op : ins.getPcode(false)) if (op.getOpcode() == PcodeOp.CALL) {
            ++calls;
            require(op.getInput(0).getAddress().equals(toAddr(target)), "Native CALL pcode target differs");
        }
        require(calls == 1, "Expected one native CALL pcode operation");
        return ins;
    }
    private void push32(Instruction ins) {
        Address esp = currentProgram.getRegister("ESP").getAddress();
        boolean decrement = false, store = false;
        for (PcodeOp op : ins.getPcode(false)) {
            if (op.getOpcode() == PcodeOp.INT_SUB && op.getOutput().getAddress().equals(esp) &&
                op.getInput(0).getAddress().equals(esp) && op.getInput(1).isConstant() &&
                op.getInput(1).getOffset() == 4) decrement = true;
            if (op.getOpcode() == PcodeOp.STORE && op.getInput(2).getSize() == 4) store = true;
        }
        require(decrement && store, "Caller PUSH does not prove four-byte stack storage");
    }
    private void samePcode(PcodeOp[] a, PcodeOp[] b) {
        require(a.length == b.length, "Restored CALL pcode length differs");
        for (int i = 0; i < a.length; ++i)
            require(a[i].getOpcode() == b[i].getOpcode() && Objects.equals(a[i].getOutput(), b[i].getOutput()) &&
                Arrays.equals(a[i].getInputs(), b[i].getInputs()), "Restored CALL pcode differs");
    }
    private AddressSet recover(long start, long end) throws Exception {
        AddressSet bounds = new AddressSet(toAddr(start), toAddr(end)), body = new AddressSet();
        Set<Address> visited = new HashSet<>();
        Deque<Address> pending = new ArrayDeque<>();
        pending.add(toAddr(start));
        while (!pending.isEmpty()) {
            monitor.checkCancelled();
            Address at = pending.removeFirst();
            require(bounds.contains(at), "Cleanup CFG escapes original bounds at " + at);
            if (!visited.add(at)) continue;
            Instruction ins = getInstructionAt(at);
            if (ins == null) {
                require(currentProgram.getListing().getUndefinedDataAt(at) != null,
                    "Cleanup frontier conflicts with defined data at " + at);
                for (Symbol symbol : currentProgram.getSymbolTable().getSymbols(at))
                    require(symbol.getSource() == SourceType.DEFAULT, "Cleanup frontier has user/import annotation");
                DisassembleCommand command = new DisassembleCommand(at, bounds, true);
                command.enableCodeAnalysis(false);
                require(command.applyTo(currentProgram, monitor), "Bounded cleanup disassembly failed");
                ins = getInstructionAt(at);
            }
            require(ins != null && bounds.contains(ins.getMinAddress(), ins.getMaxAddress()),
                "Cleanup instruction crosses original bounds");
            body.add(ins.getMinAddress(), ins.getMaxAddress());
            if (ins.getFallThrough() != null) pending.add(ins.getFallThrough());
            if (ins.getFlowType().isJump()) {
                require(!ins.getFlowType().isComputed(), "Unresolved cleanup CFG jump");
                for (Address target : ins.getFlows()) pending.add(target);
            }
        }
        int returns = 0;
        InstructionIterator instructions = currentProgram.getListing().getInstructions(body, true);
        while (instructions.hasNext()) {
            Instruction ins = instructions.next();
            if (!ins.getFlowType().isTerminal()) continue;
            byte[] raw = ins.getBytes();
            require((raw.length == 1 && raw[0] == (byte)0xc3) ||
                (raw.length == 3 && raw[0] == (byte)0xc2), "Unexpected cleanup terminal instruction");
            ++returns;
        }
        require(returns > 0, "Cleanup CFG does not reach an actual raw RET");
        return body;
    }
    private boolean completeMachine(Function f) throws Exception {
        return completeMachine(f, programOutput.resolve("machine").resolve(address(f.getEntryPoint()) + ".jsonl"));
    }
    private boolean completeMachine(Function f, Path path) throws Exception {
        if (!Files.isRegularFile(path)) return false;
        try (java.io.BufferedReader reader = Files.newBufferedReader(path)) {
            String line = reader.readLine();
            if (line == null) return false;
            JsonObject header = JsonParser.parseString(line).getAsJsonObject();
            if (!header.get("entry").getAsString().equals(address(f.getEntryPoint())) ||
                !header.get("program").getAsString().equals(currentProgram.getName()) ||
                header.get("body_owned_bytes").getAsLong() != f.getBody().getNumAddresses() ||
                !header.get("body_ranges").equals(json.toJsonTree(ranges(f.getBody())))) return false;
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                monitor.checkCancelled();
                Instruction ins = it.next();
                line = reader.readLine();
                if (line == null) return false;
                JsonObject record = JsonParser.parseString(line).getAsJsonObject();
                if (!record.get("kind").getAsString().equals("instruction") ||
                    !record.get("address").getAsString().equals(address(ins.getAddress())) ||
                    record.get("length").getAsInt() != ins.getLength() ||
                    !record.get("raw_bytes_hex").getAsString().equals(hex(ins.getBytes())) ||
                    !record.get("flow_override").getAsString().equals(ins.getFlowOverride().toString()) ||
                    !record.get("fallthrough").equals(json.toJsonTree(address(ins.getFallThrough())))) return false;
            }
            return reader.readLine() == null;
        } catch (JsonParseException | IllegalStateException | NullPointerException e) { return false; }
    }
    private String[] arguments(Collection<Function> selected) {
        List<String> args = new ArrayList<>();
        args.add(output.toString());
        for (Function f : selected) args.add(address(f.getEntryPoint()));
        return args.toArray(new String[0]);
    }
    private List<Object> export(Collection<Function> selected) throws Exception {
        runScript("ExportPrerequisites.java", arguments(selected));
        JsonArray records = JsonParser.parseString(Files.readString(programOutput.resolve("prerequisites.json"))).getAsJsonArray();
        List<Object> result = new ArrayList<>();
        for (Function f : selected) {
            JsonObject decompile = null;
            for (JsonElement item : records) {
                JsonObject record = item.getAsJsonObject();
                if (record.has("function") && record.get("function").getAsString().equals(address(f.getEntryPoint())))
                    decompile = record;
            }
            Path c = programOutput.resolve("decompiled").resolve(address(f.getEntryPoint()) + ".c");
            require(decompile != null && decompile.get("success").getAsBoolean() &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Full-source decompile failed at " + f.getEntryPoint());
            require(completeMachine(f), "Incomplete machine companion at " + f.getEntryPoint());
            AddressSet instructionBytes = new AddressSet();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            int count = 0;
            while (it.hasNext()) {
                Instruction ins = it.next(); ++count;
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Instruction exceeds exported body");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            }
            require(count > 0, "Exported function has no owned machine instructions");
            result.add(row("entry", address(f.getEntryPoint()), "name", f.getName(),
                "body_ranges", ranges(f.getBody()), "body_owned_bytes", f.getBody().getNumAddresses(),
                "instruction_ranges", ranges(instructionBytes), "instruction_bytes", instructionBytes.getNumAddresses(),
                "non_instruction_body_ranges", ranges(f.getBody().subtract(instructionBytes)),
                "instruction_count", count, "source", c.toString(), "source_bytes", Files.size(c),
                "source_sha256", sha(Files.readAllBytes(c)), "decompile", decompile,
                "machine", programOutput.resolve("machine").resolve(address(f.getEntryPoint()) + ".jsonl").toString(),
                "machine_sha256", sha(Files.readAllBytes(programOutput.resolve("machine").resolve(address(f.getEntryPoint()) + ".jsonl"))),
                "full_source_success", true, "syntax_tree", false, "source_truncation", false));
        }
        return result;
    }
    private Long constant(Varnode node, Map<Varnode,Long> values) {
        if (node.isConstant()) return Long.valueOf(node.getOffset());
        return values.get(node);
    }
    private void directRamAccess(List<Object> result, long at, Varnode node, String access,
            String pcodeOperand, Instruction ins, PcodeOp op, int operandIndex) throws Exception {
        if (node == null || !node.isAddress() || !node.getAddress().equals(toAddr(at))) return;
        int width = node.getSize();
        require(width > 0 && width <= 16, "Unexpected direct RAM memory-access width");
        result.add(row("address", address(node.getAddress()), "width_bytes", width,
            "raw_bytes_hex", hex(bytes(at, width)), "access", access,
            "instruction", instruction(ins), "operand_index", operandIndex,
            "pcode_operand", pcodeOperand, "width_proof", op.toString(),
            "width_provenance", "actual direct RAM varnode size; not a pointer constant or inferred float type"));
    }
    private List<Object> literal(long at) throws Exception {
        List<Object> result = new ArrayList<>();
        ReferenceIterator refs = currentProgram.getReferenceManager().getReferencesTo(toAddr(at));
        while (refs.hasNext()) {
            monitor.checkCancelled();
            Reference ref = refs.next();
            Instruction ins = getInstructionAt(ref.getFromAddress());
            if (ins == null || !ref.getReferenceType().isData()) continue;
            Map<Varnode,Long> values = new HashMap<>();
            for (PcodeOp op : ins.getPcode(false)) {
                for (int input = 0; input < op.getNumInputs(); ++input)
                    directRamAccess(result, at, op.getInput(input), "implicit_read", "input:" + input,
                        ins, op, ref.getOperandIndex());
                directRamAccess(result, at, op.getOutput(), "implicit_write", "output",
                    ins, op, ref.getOperandIndex());
                Long value = null;
                if (op.getOpcode() == PcodeOp.COPY) value = constant(op.getInput(0), values);
                if (op.getOpcode() == PcodeOp.INT_ADD || op.getOpcode() == PcodeOp.INT_SUB) {
                    Long a = constant(op.getInput(0), values), b = constant(op.getInput(1), values);
                    if (a != null && b != null) value = op.getOpcode() == PcodeOp.INT_ADD ? a + b : a - b;
                }
                if (op.getOpcode() == PcodeOp.LOAD || op.getOpcode() == PcodeOp.STORE) {
                    Long pointer = constant(op.getInput(1), values);
                    if (pointer != null && pointer == at) {
                        int width = op.getOpcode() == PcodeOp.LOAD ? op.getOutput().getSize() : op.getInput(2).getSize();
                        require(width > 0 && width <= 16, "Unexpected machine literal width");
                        result.add(row("address", address(toAddr(at)), "width_bytes", width,
                            "raw_bytes_hex", hex(bytes(at, width)), "access", op.getMnemonic(),
                            "instruction", instruction(ins), "operand_index", ref.getOperandIndex(),
                            "width_proof", op.toString()));
                    }
                }
                if (op.getOutput() != null) {
                    values.remove(op.getOutput());
                    if (value != null) values.put(op.getOutput(), value);
                }
            }
        }
        require(!result.isEmpty(), "No actual machine memory-width proof at " + Long.toHexString(at));
        return result;
    }
    private List<Object> requiredLiteral(long at, int width, String... consumers) throws Exception {
        Set<String> expected = new LinkedHashSet<>(Arrays.asList(consumers));
        Set<String> observed = new LinkedHashSet<>();
        List<Object> result = new ArrayList<>();
        for (Object record : literal(at)) {
            Map<?,?> proof = (Map<?,?>)record;
            Map<?,?> ins = (Map<?,?>)proof.get("instruction");
            String from = (String)ins.get("address");
            if (!expected.contains(from)) continue;
            require(((Number)proof.get("width_bytes")).intValue() == width,
                "Actual memory width differs at required literal consumer " + from);
            observed.add(from);
            result.add(record);
        }
        require(observed.equals(expected), "Missing actual-width proof for required literal consumers");
        return result;
    }
    private List<Object> inlineLiterals(Collection<Function> functions) throws Exception {
        List<Object> result = new ArrayList<>();
        for (Function f : functions) {
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                monitor.checkCancelled();
                Instruction call = it.next();
                if (call.getLength() != 5 || !hex(call.getBytes()).equals("e808000000")) continue;
                long at = call.getAddress().getOffset();
                directCall(at, "e808000000", at + 13);
                Instruction pop = getInstructionAt(toAddr(at + 13));
                require(pop != null && hex(pop.getBytes()).equals("58"), "Inline literal lacks raw POP EAX");
                require(call.getFlowOverride() == FlowOverride.BRANCH, "Inline literal flow not previously repaired");
                Instruction consumer = getInstructionAt(pop.getMaxAddress().add(1));
                require(consumer != null, "Inline literal lacks machine consumer");
                Instruction access = null;
                PcodeOp load = null;
                // The original compiler uses [EAX] either in its first or second x87 operation.
                for (int i = 0; i < 2 && consumer != null; ++i) {
                    for (PcodeOp op : consumer.getPcode(false)) if (op.getOpcode() == PcodeOp.LOAD) {
                        boolean eax = false;
                        for (int operand = 0; operand < consumer.getNumOperands(); ++operand) {
                            Object[] objects = consumer.getOpObjects(operand);
                            if (objects.length == 1 && objects[0].equals(currentProgram.getRegister("EAX"))) eax = true;
                        }
                        if (eax) { access = consumer; load = op; }
                    }
                    consumer = getInstructionAt(consumer.getMaxAddress().add(1));
                }
                require(load != null && load.getOutput().getSize() == 8, "Inline literal has no exact eight-byte machine load proof");
                result.add(row("address", address(toAddr(at + 5)), "width_bytes", load.getOutput().getSize(),
                    "raw_bytes_hex", hex(bytes(at + 5, load.getOutput().getSize())),
                    "owner", address(f.getEntryPoint()), "get_pc_call", instruction(call),
                    "pop_return_address", instruction(pop), "consumer", instruction(access),
                    "width_proof", load.toString()));
            }
        }
        return result;
    }
    private Map<String,Object> picBaseProof(Function f) throws Exception {
        long entry = f.getEntryPoint().getOffset();
        byte[] raw = bytes(entry, 18);
        require(hex(Arrays.copyOf(raw, 14)).equals("55535657e800000000588bd881eb"),
            "Original overlay PIC prologue differs");
        long immediate = Integer.toUnsignedLong(ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).getInt(14));
        require(entry + 9 - immediate == 0x45 &&
            Integer.toUnsignedLong(currentProgram.getMemory().getInt(toAddr(5))) == 0x45,
            "Original PIC/data-header base equation differs");
        List<Object> instructions = new ArrayList<>();
        for (long offset : new long[]{4, 9, 10, 12})
            instructions.add(instruction(getInstructionAt(toAddr(entry + offset))));
        return row("entry", address(f.getEntryPoint()), "raw_prologue_hex", hex(raw),
            "get_pc_return_offset", address(toAddr(entry + 9)), "sub_immediate", immediate,
            "decoded_data_base", "00000045", "runtime_equation", "EBX = loaded_image_base + 0x45",
            "instructions", instructions);
    }
    private List<Object> picReads(long at, Function owner) throws Exception {
        SortedMap<Address,Object> result = new TreeMap<>();
        ReferenceIterator refs = currentProgram.getReferenceManager().getReferencesTo(toAddr(at));
        while (refs.hasNext()) {
            Reference ref = refs.next();
            Instruction ins = getInstructionAt(ref.getFromAddress());
            if (ins == null || !ref.getReferenceType().isData() ||
                !owner.getBody().contains(ins.getMinAddress(), ins.getMaxAddress())) continue;
            byte[] raw = ins.getBytes();
            require(raw.length == 6 && raw[0] == (byte)0x8b && (raw[1] & 0xc7) == 0x83 &&
                0x45L + ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).getInt(2) == at,
                "Observed PIC table reference is not its original EBX-relative load");
            Map<Varnode,Long> values = new HashMap<>();
            PcodeOp proof = null;
            for (PcodeOp op : ins.getPcode(false)) {
                Long value = null;
                if (op.getOpcode() == PcodeOp.COPY) value = constant(op.getInput(0), values);
                if (op.getOpcode() == PcodeOp.INT_ADD) {
                    Varnode a = op.getInput(0);
                    Long left = a.isRegister() && a.getSize() == 4 &&
                        a.getAddress().equals(currentProgram.getRegister("EBX").getAddress()) ?
                        Long.valueOf(0x45) : constant(a, values);
                    Long right = constant(op.getInput(1), values);
                    if (left != null && right != null) value = Long.valueOf(left + right);
                }
                if (op.getOpcode() == PcodeOp.LOAD) {
                    Long pointer = constant(op.getInput(1), values);
                    if (pointer != null && pointer.longValue() == at) {
                        require(op.getOutput().getSize() == 4, "PIC table load does not prove DWORD width");
                        proof = op;
                    }
                }
                if (op.getOutput() != null) {
                    values.remove(op.getOutput());
                    if (value != null) values.put(op.getOutput(), value);
                }
            }
            require(proof != null, "No actual PIC memory-load width/address proof");
            result.put(ins.getAddress(), row("instruction", instruction(ins), "width_bytes", 4,
                "width_proof", proof.toString(), "decoded_slot", address(toAddr(at)),
                "address_proof", "guarded EBX=loaded_image_base+0x45; original disp32 and actual LOAD pcode"));
        }
        require(!result.isEmpty(), "No actual table consumer at " + Long.toHexString(at));
        return new ArrayList<>(result.values());
    }
    private Map<String,Object> overlayRawSpan(long start, int count) throws Exception {
        byte[] raw = bytes(start, count);
        ByteBuffer words = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN);
        List<Object> decoded = new ArrayList<>();
        for (int offset = 0; offset < count; offset += 4)
            decoded.add(row("address", address(toAddr(start + offset)), "width_bytes", 4,
                "raw_bytes_hex", hex(Arrays.copyOfRange(raw, offset, offset + 4)),
                "raw_unsigned_le_word", Integer.toUnsignedLong(words.getInt(offset))));
        return row("start", address(toAddr(start)), "end_inclusive", address(toAddr(start + count - 1)),
            "bytes", count, "raw_bytes_hex", hex(raw), "raw_sha256", sha(raw), "unaligned_le_words", decoded,
            "raw_storage_is_not_substituted_for_serialized_initializer_values", true);
    }
    private Map<String,Object> overlayData() throws Exception {
        Path previousPath = programOutput.resolve("actor-overlay-source-output.json");
        JsonObject previous = JsonParser.parseString(Files.readString(previousPath)).getAsJsonObject();
        require(previous.get("success").getAsBoolean() &&
            previous.getAsJsonObject("program_guard").get("sha256").getAsString().equals(OVERLAY_SHA),
            "Supplementary data requires the existing successful guarded overlay export");
        JsonObject prior = previous.getAsJsonObject("evidence");
        List<Object> reused = new ArrayList<>();
        for (JsonElement item : prior.getAsJsonArray("functions")) {
            JsonObject source = item.getAsJsonObject();
            Function f = function(Long.parseUnsignedLong(source.get("entry").getAsString(), 16), true);
            Path machine = Paths.get(source.get("machine").getAsString());
            Path c = Paths.get(source.get("source").getAsString());
            require(source.get("full_source_success").getAsBoolean() && completeMachine(f, machine) &&
                sha(Files.readAllBytes(machine)).equals(source.get("machine_sha256").getAsString()) &&
                sha(Files.readAllBytes(c)).equals(source.get("source_sha256").getAsString()),
                "Existing guarded overlay source/machine revision differs");
            reused.add(source);
        }
        Function model = function(MODEL, true), caller = function(0x32b9fbL, true);
        require(reused.size() == 2 && prior.getAsJsonArray("caller_stack_raw_abi_evidence").size() == 2,
            "Existing overlay manifest lacks the complete model/two-caller evidence");
        Path bindingsPath = Paths.get(prior.get("compiled_bindings").getAsString());
        String bindingHash = sha(Files.readAllBytes(bindingsPath));
        require(bindingHash.equals(prior.get("compiled_bindings_sha256").getAsString()),
            "Initializer provenance differs from guarded overlay source revision");
        JsonObject bindings = JsonParser.parseString(Files.readString(bindingsPath)).getAsJsonObject();
        require(bindings.getAsJsonObject("image").get("sha256").getAsString().equals(OVERLAY_SHA) &&
            bindings.getAsJsonObject("header_fields").get("5").getAsLong() == 0x45,
            "Initializer image/base provenance differs");
        JsonArray variables = bindings.getAsJsonArray("metadata_variables");
        JsonArray members = bindings.getAsJsonArray("metadata_structures").get(2).getAsJsonObject()
            .getAsJsonObject("VarInfo_Map").getAsJsonArray("VarInfo_Item");
        JsonObject skill = members.get(43).getAsJsonObject(), material = members.get(23).getAsJsonObject();
        require(skill.get("Name").getAsString().equals("skill") && skill.get("Pos").getAsString().equals("00000094") &&
            material.get("Name").getAsString().equals("material") && material.get("Pos").getAsString().equals("00000228"),
            "Original structure member initializer resolution differs");
        List<Object> rows = new ArrayList<>(), order = new ArrayList<>(), spans = new ArrayList<>();
        List<Long> firstConsumers = new ArrayList<>();
        Set<Integer> indices = new LinkedHashSet<>();
        for (int i = 0; i < 47; ++i) {
            int index = 10172 + i;
            long slot = 0x29601dL + i * 4;
            JsonObject variable = variables.get(index).getAsJsonObject();
            require(variable.get("confidence").getAsString().equals("CONFIRMED") &&
                variable.get("decoded_slot_offset").getAsLong() == slot &&
                Long.parseUnsignedLong(variable.get("Pos").getAsString(), 16) + 0x45 == slot,
                "Original unaligned table initializer slot differs");
            String init = variable.get("Init").getAsString();
            long resolved;
            if (i == 0) {
                require(init.equals("OFFSET:STRUCT@11:skill"), "Original table base initializer differs");
                resolved = Long.parseUnsignedLong(skill.get("Pos").getAsString(), 16);
            } else {
                resolved = Integer.parseInt(init);
                require(resolved >= 48 && resolved <= 93 && indices.add((int)resolved),
                    "Original 46-index initializer set differs");
            }
            List<Object> consumers = picReads(slot, model);
            if (i > 0) {
                require(consumers.size() == 2, "Scalar index lacks its two actual address-calculation reads");
                Map<?,?> first = (Map<?,?>)consumers.get(0);
                Map<?,?> ins = (Map<?,?>)first.get("instruction");
                firstConsumers.add(Long.parseUnsignedLong((String)ins.get("address"), 16));
            }
            rows.add(row("metadata_variable_index", index, "metadata_pointer", "/metadata_variables/" + index,
                "initializer_row", variable, "decoded_slot", address(toAddr(slot)), "width_bytes", 4,
                "resolved_initializer_value", resolved, "resolution_source", i == 0 ?
                    "/metadata_structures/2/VarInfo_Map/VarInfo_Item/43" : "serialized decimal Init",
                "actual_consumers", consumers));
        }
        require(indices.size() == 46, "Incomplete original scalar-index initializer coverage");
        for (int i = 0; i < 46; ++i) {
            long first = firstConsumers.get(i);
            long end = i == 45 ? MODEL_END : firstConsumers.get(i + 1) - 1;
            require(end >= first, "Scalar consumer order differs from serialized table order");
            List<Object> events = new ArrayList<>();
            InstructionIterator it = currentProgram.getListing().getInstructions(new AddressSet(toAddr(first), toAddr(end)), true);
            int reads = 0, writes = 0;
            while (it.hasNext()) {
                Instruction ins = it.next();
                String raw = hex(ins.getBytes());
                if (!raw.equals("8b06") && !raw.equals("8906")) continue;
                boolean read = raw.equals("8b06");
                PcodeOp proof = null;
                for (PcodeOp op : ins.getPcode(false))
                    if (op.getOpcode() == (read ? PcodeOp.LOAD : PcodeOp.STORE) &&
                        op.getInput(1).getAddress().equals(currentProgram.getRegister("ESI").getAddress())) {
                        require((read ? op.getOutput().getSize() : op.getInput(2).getSize()) == 4,
                            "Actual scalar object read/write width differs");
                        proof = op;
                    }
                require(proof != null, "Scalar object access lacks actual memory pcode proof");
                if (read) ++reads; else ++writes;
                events.add(row("access", read ? "read" : "write", "width_bytes", 4,
                    "instruction", instruction(ins), "width_proof", proof.toString()));
            }
            require(reads == 2 && writes == 1, "Original scalar block read/write event coverage differs");
            order.add(row("ordinal", i, "initializer", rows.get(i + 1), "actual_object_memory_events_in_instruction_order", events));
        }
        spans.add(overlayRawSpan(0x29601dL, 188));
        long[] sparse = {0x296179L, 0x2961bdL, 0x296181L};
        int[] sparseRows = {10257, 10273, 10259};
        List<Object> sparseProof = new ArrayList<>();
        for (int i = 0; i < sparse.length; ++i) {
            JsonObject variable = variables.get(sparseRows[i]).getAsJsonObject();
            String expected = i == 0 ? "OFFSET:STRUCT@11:material" : i == 1 ? "OFFSET:STRUCT@11:skill" : "1";
            require(variable.get("decoded_slot_offset").getAsLong() == sparse[i] &&
                Long.parseUnsignedLong(variable.get("Pos").getAsString(), 16) + 0x45 == sparse[i] &&
                variable.get("confidence").getAsString().equals("CONFIRMED") &&
                variable.get("Init").getAsString().equals(expected), "Original sparse initializer row differs");
            spans.add(overlayRawSpan(sparse[i], 4));
            sparseProof.add(row("metadata_variable_index", sparseRows[i], "initializer_row", variable,
                "resolved_initializer_value", i == 0 ? 0x228 : i == 1 ? 0x94 : 1,
                "actual_consumers", picReads(sparse[i], caller)));
        }
        return row("reused_guarded_overlay_manifest", previousPath.toString(), "manifest_sha256", sha(Files.readAllBytes(previousPath)),
            "reused_functions", reused, "caller_stack_raw_abi_evidence", prior.get("caller_stack_raw_abi_evidence"),
            "pic_base_proofs", Arrays.asList(picBaseProof(model), picBaseProof(caller)),
            "compiled_bindings", bindingsPath.toString(), "compiled_bindings_sha256", bindingHash,
            "structure_member_rows", Arrays.asList(material, skill), "raw_spans", spans,
            "unaligned_table_initializer_rows", rows, "scalar_copy_order", order, "sparse_initializer_proofs", sparseProof,
            "artifact_role", "optional raw operand storage only; not initialized runtime state, defaults, or a FieldMap",
            "required_for_actor_source_closure", false,
            "runtime_initialization_applied", false, "program_metadata_changes", false, "new_decompilations", false);
    }
    private Map<String,Object> overlay() throws Exception {
        Path bindingsPath = Paths.get("analysis/ghidra/compiled-bindings.json");
        JsonObject bindings = JsonParser.parseString(Files.readString(bindingsPath)).getAsJsonObject();
        require(bindings.getAsJsonObject("image").get("sha256").getAsString().equals(OVERLAY_SHA) &&
            bindings.getAsJsonObject("image").get("size").getAsLong() == OVERLAY_SIZE, "Binding image guard differs");
        JsonObject descriptor = null;
        for (JsonElement item : bindings.getAsJsonArray("bindings")) {
            JsonObject record = item.getAsJsonObject();
            if (record.get("kind").getAsString().equals("function") &&
                record.get("name").getAsString().equals("model_skill_copy")) {
                require(descriptor == null, "Ambiguous model_skill_copy binding"); descriptor = record;
            }
        }
        require(descriptor != null && descriptor.get("decoded_target_offset").getAsLong() == MODEL &&
            descriptor.get("code_extent_inclusive").getAsLong() == 8745 &&
            descriptor.get("incoming_argument_bytes").getAsInt() == 8 &&
            descriptor.get("local_frame_bytes").getAsInt() == 1112, "Original model descriptor differs");
        long offset = descriptor.get("descriptor_offset").getAsLong();
        byte[] rawDescriptor = bytes(offset, 16);
        ByteBuffer words = ByteBuffer.wrap(rawDescriptor).order(ByteOrder.LITTLE_ENDIAN);
        require(words.getInt(0) == 8745 && words.getInt(4) == 8 && words.getInt(8) == 1112 &&
            words.getInt(12) == descriptor.get("descriptor_unknown_word").getAsInt(), "Mapped descriptor fields differ");
        Function model = function(MODEL, true);
        require(model.getName().equals("model_skill_copy") &&
            new AddressSet(toAddr(MODEL), toAddr(MODEL_END)).contains(model.getBody()),
            "Original model function identity/executable tail differs");
        List<Object> callers = new ArrayList<>();
        Set<Function> selected = new LinkedHashSet<>(); selected.add(model);
        long[] sites = {0x334b5e, 0x335430};
        String[] opcodes = {"e8c936ffff", "e8f72dffff"};
        for (int i = 0; i < sites.length; ++i) {
            Instruction call = directCall(sites[i], opcodes[i], MODEL);
            Function caller = function(sites[i], false); selected.add(caller);
            Instruction push2 = getInstructionAt(toAddr(sites[i] - 1));
            Instruction load = getInstructionAt(toAddr(sites[i] - 7));
            Instruction push1 = getInstructionAt(toAddr(sites[i] - 8));
            require(push1 != null && push2 != null && load != null &&
                hex(push1.getBytes()).equals("50") && hex(push2.getBytes()).equals("50") &&
                hex(load.getBytes()).equals("8b83a4c12800") &&
                push1.getMaxAddress().add(1).equals(load.getAddress()) &&
                load.getMaxAddress().add(1).equals(push2.getAddress()) &&
                push2.getMaxAddress().add(1).equals(call.getAddress()) &&
                caller.getBody().contains(push1.getMinAddress(), call.getMaxAddress()),
                "Original caller PUSH/MOV/PUSH sequence differs");
            push32(push1); push32(push2);
            Instruction cleanup = getInstructionAt(call.getMaxAddress().add(1));
            require(cleanup != null && hex(cleanup.getBytes()).equals("83c408") &&
                caller.getBody().contains(cleanup.getMinAddress(), cleanup.getMaxAddress()),
                "Original caller lacks immediate raw ADD ESP,8");
            callers.add(row("containing_function", address(caller.getEntryPoint()), "call", instruction(call),
                "first_push", instruction(push1), "intervening_load", instruction(load), "second_push", instruction(push2),
                "caller_stack_cleanup", instruction(cleanup),
                "semantic_argument_types", "unassigned; raw stack/pcode and descriptor only"));
        }
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> sources = export(selected);
        byte[] raw = bytes(MODEL, 8745);
        Path rawPath = programOutput.resolve("model_skill_copy.raw.bin");
        Files.write(rawPath, raw);
        return row("compiled_bindings", bindingsPath.toString(), "compiled_bindings_sha256", sha(Files.readAllBytes(bindingsPath)),
            "descriptor", descriptor, "descriptor_raw_bytes_hex", hex(rawDescriptor),
            "descriptor_extent_semantics", "raw interval has 8745 bytes; executable body excludes inline data; no inferred ABI",
            "raw_interval", row("start", address(toAddr(MODEL)), "end_inclusive", address(toAddr(MODEL_END)),
                "bytes", raw.length, "path", rawPath.toString(), "sha256", sha(raw)),
            "raw_extent_not_owned_by_function_ranges",
                ranges(new AddressSet(toAddr(MODEL), toAddr(MODEL_END)).subtract(model.getBody())),
            "functions", sources, "caller_stack_raw_abi_evidence", callers,
            "inline_literals", inlineLiterals(selected));
    }
    private Map<String,Object> boundedSourceSpan(long start, long end) throws Exception {
        require(end >= start && end - start < 1048576, "Invalid bounded raw source span");
        byte[] raw = bytes(start, (int)(end - start + 1));
        List<Object> context = new ArrayList<>();
        InstructionIterator instructions = currentProgram.getListing()
            .getInstructions(new AddressSet(toAddr(start), toAddr(end)), true);
        while (instructions.hasNext()) context.add(instruction(instructions.next()));
        Function owner = getFunctionContaining(toAddr(start));
        return row("start", address(toAddr(start)), "end_inclusive", address(toAddr(end)),
            "bytes", raw.length, "raw_bytes_hex", hex(raw), "raw_sha256", sha(raw),
            "original_file_sha256", ENGINE_SHA, "mapped_original_guard", programGuard,
            "existing_instruction_context", context,
            "existing_owner", owner == null ? null : row("entry", address(owner.getEntryPoint()),
                "name", owner.getName(), "body_ranges", ranges(owner.getBody()), "no_return", owner.hasNoReturn()),
            "annotation_changes", false, "additional_decompile", false,
            "source_revision", "read-only current listing; prior C/owned-body exports may retain the unmodified false CALL_RETURN");
    }
    private Map<String,Object> engine() throws Exception {
        long[] sites = {0x10085ae1L, 0x10085af1L, 0x10085afdL, 0x10087cbaL};
        for (long site : sites) {
            Instruction call = getInstructionAt(toAddr(site));
            require(call != null && call.getFlowOverride() == FlowOverride.NONE &&
                call.getFallThrough() != null && call.getFallThrough().equals(toAddr(site + 5)),
                "Engine export requires saved exact cleanup repair at " + Long.toHexString(site));
        }
        long[] continuations = {0x10085ae6L, 0x10085af6L, 0x10085b02L, 0x10087cbfL};
        for (long at : continuations) {
            Instruction ins = getInstructionAt(toAddr(at));
            Function owner = function(at == 0x10087cbfL ? 0x10087c70L : 0x10085ac0L, true);
            require(ins != null && owner.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()),
                "Cleanup continuation lacks recovered instruction ownership at " + Long.toHexString(at));
        }
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : ENGINE) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> companions = new ArrayList<>();
        Map<String,String> candidates = Map.of(
            "1006e4a0", "analysis/ghidra/ground-evidence/acknex.dll/machine/1006e4a0.jsonl",
            "1002a790", "analysis/ghidra/audio-evidence/acknex.dll/machine/1002a790.jsonl");
        for (String entry : COMPANIONS) {
            Function f = function(Long.parseUnsignedLong(entry, 16), true);
            Path machine = programOutput.resolve("machine").resolve(entry + ".jsonl");
            boolean retained = completeMachine(f, machine);
            if (!retained && candidates.containsKey(entry)) {
                Path candidate = Paths.get(candidates.get(entry));
                if (completeMachine(f, candidate)) { machine = candidate; retained = true; }
            }
            if (!retained) runScript("ExportMachineEvidence.java", arguments(Collections.singleton(f)));
            require(completeMachine(f, machine), "Missing complete machine companion " + entry);
            companions.add(row("entry", entry, "retained_existing_complete_machine", retained,
                "machine_path", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine))));
        }
        List<Object> literals = new ArrayList<>();
        for (long at : LITERALS) literals.addAll(literal(at));
        literals.addAll(requiredLiteral(0x101944b0L, 8, "100420f4", "10042212"));
        byte[] table = bytes(0x10195470L, 16);
        ByteBuffer words = ByteBuffer.wrap(table).order(ByteOrder.LITTLE_ENDIAN);
        long[] targets = {0x10083ab0L, 0x10083d90L, 0x10083ce0L, 0x10083dd0L};
        for (int i = 0; i < targets.length; ++i)
            require(Integer.toUnsignedLong(words.getInt(i * 4)) == targets[i], "Original actor vptr slot differs");
        return row("functions", export(selected), "machine_companions", companions,
            "explicit_additional_callees", Arrays.asList("1003f370", "10045750"),
            "retained_by_recipe_reference_only", row(
                "recipe", "analysis/ghidra/native-actor-source/parent-export-recipe.json",
                "100425c0", "analysis/ghidra/ground-evidence/acknex.dll/machine/100425c0.jsonl",
                "10060450", "analysis/ghidra/exports/acknex.dll/machine/10060450.jsonl"),
            "actor_subordinate_raw_source", boundedSourceSpan(0x10038800L, 0x10038810L),
            "actor_subordinate_unrepaired_gap", row("start", "1003880a", "end_inclusive", "1003880c",
                "bytes", 3, "raw_bytes_hex", hex(bytes(0x1003880aL, 3)), "annotation_changes", false),
            "exact_width_literals", literals, "vptr", row("address", "10195470", "width_bytes", 16,
                "raw_bytes_hex", hex(table), "slot_targets", Arrays.asList("10083ab0", "10083d90", "10083ce0", "10083dd0")));
    }
    private Map<String,Object> engineSupplement() throws Exception {
        String[] entries = {"10086a90", "10085a50", "10085b80", "100839a0", "10085f60",
            "100871b0", "100ba910", "10084350", "10092810", "10092b70", "10033720"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        runScript("ExportMachineEvidence.java", arguments(selected));
        return row("explicit_function_entries", Arrays.asList(entries), "functions", export(selected),
            "program_metadata_changes", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> actorConcrete() throws Exception {
        String[] entries = {"1005f630", "10016230", "10086d00", "10086340", "10088040",
            "100861e0", "10085ec0", "10085970", "10084b50", "1014d160", "10092d70",
            "10092830", "10092540", "100c0df0"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        runScript("ExportMachineEvidence.java", arguments(selected));
        return row("explicit_function_entries", Arrays.asList(entries), "functions", export(selected),
            "program_metadata_changes", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> actorConcreteSupplement() throws Exception {
        String[] entries = {"10083f40", "10086f70", "10083f90", "10086b50", "10083910",
            "10085c10", "10086cb0", "100c0f40", "100c0f90", "10083a70", "10159916",
            "10093130", "100bc870", "100bbfd0", "10110020"};
        String[] machineOnly = {"1004c330", "10155040"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> sources = export(selected), retained = new ArrayList<>();
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll");
        Path indexPath = sourceRoot.resolve("decompilation-index.jsonl");
        Map<String,JsonObject> sourceIndex = new LinkedHashMap<>();
        Set<String> retainedEntries = new LinkedHashSet<>(Arrays.asList(machineOnly));
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject item = JsonParser.parseString(line).getAsJsonObject();
                String entry = item.get("address").getAsString();
                if (retainedEntries.contains(entry))
                    require(sourceIndex.put(entry, item) == null, "Ambiguous retained concrete source index");
            }
        }
        for (String entry : machineOnly) {
            Function f = function(Long.parseUnsignedLong(entry, 16), true);
            Path machine = programOutput.resolve("machine").resolve(entry + ".jsonl");
            boolean alreadyComplete = completeMachine(f, machine);
            if (!alreadyComplete) runScript("ExportMachineEvidence.java", arguments(Collections.singleton(f)));
            require(completeMachine(f, machine), "Incomplete retained concrete machine companion " + entry);
            JsonObject previous = sourceIndex.get(entry);
            Path c = sourceRoot.resolve("decompiled").resolve(entry + ".c");
            require(previous != null && previous.get("success").getAsBoolean() &&
                previous.get("file").getAsString().equals("decompiled/" + entry + ".c") &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful retained concrete source " + entry);
            AddressSet instructionBytes = new AddressSet();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            int count = 0;
            while (it.hasNext()) {
                Instruction ins = it.next(); ++count;
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Concrete instruction exceeds owned body");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            }
            require(count > 0, "Retained concrete body lacks machine instructions");
            retained.add(row("entry", entry, "name", f.getName(), "stored_abi", storedAbi(f),
                "body_ranges", ranges(f.getBody()), "body_owned_bytes", f.getBody().getNumAddresses(),
                "instruction_ranges", ranges(instructionBytes), "instruction_bytes", instructionBytes.getNumAddresses(),
                "non_instruction_body_ranges", ranges(f.getBody().subtract(instructionBytes)), "instruction_count", count,
                "machine", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine)),
                "retained_existing_complete_machine", alreadyComplete,
                "retained_source", c.toString(), "retained_source_bytes", Files.size(c),
                "retained_source_sha256", sha(Files.readAllBytes(c)), "retained_source_index_entry", previous,
                "source_revision", "retained prior successful export; not re-decompiled against current analysis metadata",
                "new_decompilation", false));
        }
        long[][] contexts = {{0x10084b6eL, 0x10084b84L, 0x10084b73L, 0x10084b75L},
            {0x10086209L, 0x1008622bL, 0x1008620eL, 0x10086227L},
            {0x100c1627L, 0x100c162eL, 0x100c162dL, 0x100c162dL}};
        List<Object> rawContexts = new ArrayList<>();
        int rawBytes = 0;
        for (long[] span : contexts) {
            byte[] gap = bytes(span[2], (int)(span[3] - span[2] + 1));
            List<Object> ownership = new ArrayList<>();
            for (long at = span[2]; at <= span[3]; ++at) {
                Function owner = getFunctionContaining(toAddr(at));
                ownership.add(row("address", address(toAddr(at)), "current_function_entry",
                    owner == null ? null : address(owner.getEntryPoint())));
            }
            rawContexts.add(row("raw_source", boundedSourceSpan(span[0], span[1]),
                "reported_unowned_gap", row("start", address(toAddr(span[2])), "end_inclusive", address(toAddr(span[3])),
                    "bytes", gap.length, "raw_bytes_hex", hex(gap), "raw_sha256", sha(gap),
                    "current_function_ownership_by_byte", ownership,
                    "qualification", "reported native continuation absent from exported parent ownership; only existing listing is shown, no decoding or repair"),
                "new_instructions_guessed_or_decoded", false, "program_metadata_changes", false));
            rawBytes += (int)(span[1] - span[0] + 1);
        }
        require(rawBytes == 66, "Concrete supplementary raw context extent differs");
        return row("explicit_full_C_and_machine_entries", Arrays.asList(entries), "functions", sources,
            "explicit_machine_only_entries", Arrays.asList(machineOnly), "machine_only_functions", retained,
            "retained_source_index", indexPath.toString(), "retained_source_index_sha256", sha(Files.readAllBytes(indexPath)),
            "raw_contexts", rawContexts, "raw_context_bytes", rawBytes,
            "source_completeness_scope", "successful C and machine export of current owned bodies only; absent native gap continuations are not claimed recovered",
            "program_metadata_changes", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> clockInput() throws Exception {
        require(original.length == 2277376, "Original clock-input engine file size differs");
        String[] entries = {"10030c50", "10030cc0", "1002d330", "10028480", "1002e2c0", "1002d1f0", "1002d2a0"};
        String[] machineOnly = {"1003d170", "1002e640", "1002d8c0", "1002c7c0", "1002c7f0"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> sources = export(selected), retained = new ArrayList<>();
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll");
        Path indexPath = sourceRoot.resolve("decompilation-index.jsonl");
        Path timingRoot = Paths.get("analysis/ghidra/timing-evidence/acknex.dll");
        Path timingMetadata = timingRoot.resolve("prerequisites.json");
        String indexHash = sha(Files.readAllBytes(indexPath)), timingHash = sha(Files.readAllBytes(timingMetadata));
        Map<String,JsonObject> sourceIndex = new LinkedHashMap<>();
        Set<String> retainedEntries = new LinkedHashSet<>(Arrays.asList(machineOnly));
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject item = JsonParser.parseString(line).getAsJsonObject();
                String entry = item.get("address").getAsString();
                if (retainedEntries.contains(entry) && !entry.equals("1002d8c0"))
                    require(sourceIndex.put(entry, item) == null, "Ambiguous retained clock-input source index");
            }
        }
        for (JsonElement item : JsonParser.parseString(Files.readString(timingMetadata)).getAsJsonArray()) {
            JsonObject previous = item.getAsJsonObject();
            if (previous.has("function") && previous.get("function").getAsString().equals("1002d8c0"))
                require(sourceIndex.put("1002d8c0", previous) == null, "Ambiguous retained key-publication source");
        }
        for (String entry : machineOnly) {
            Function f = function(Long.parseUnsignedLong(entry, 16), true);
            Path machine = programOutput.resolve("machine").resolve(entry + ".jsonl");
            boolean alreadyComplete = completeMachine(f, machine);
            if (!alreadyComplete) runScript("ExportMachineEvidence.java", arguments(Collections.singleton(f)));
            require(completeMachine(f, machine), "Incomplete clock-input machine companion " + entry);
            boolean timing = entry.equals("1002d8c0");
            JsonObject previous = sourceIndex.get(entry);
            Path c = (timing ? timingRoot : sourceRoot).resolve("decompiled").resolve(entry + ".c");
            require(previous != null && previous.get("success").getAsBoolean() &&
                (timing || previous.get("file").getAsString().equals("decompiled/" + entry + ".c")) &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful retained clock-input source " + entry);
            if (timing)
                require(previous.get("body_bytes").getAsLong() == f.getBody().getNumAddresses(),
                    "Retained key-publication C owned-body extent differs from current machine");
            AddressSet instructionBytes = new AddressSet();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            int count = 0;
            while (it.hasNext()) {
                Instruction ins = it.next(); ++count;
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Clock-input instruction exceeds owned body");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            }
            require(count > 0, "Retained clock-input body lacks machine instructions");
            retained.add(row("entry", entry, "name", f.getName(), "stored_abi", storedAbi(f),
                "body_ranges", ranges(f.getBody()), "body_owned_bytes", f.getBody().getNumAddresses(),
                "instruction_ranges", ranges(instructionBytes), "instruction_bytes", instructionBytes.getNumAddresses(),
                "non_instruction_body_ranges", ranges(f.getBody().subtract(instructionBytes)), "instruction_count", count,
                "machine", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine)),
                "retained_existing_complete_machine", alreadyComplete,
                "retained_source", c.toString(), "retained_source_bytes", Files.size(c),
                "retained_source_sha256", sha(Files.readAllBytes(c)), "retained_source_metadata_entry", previous,
                "retained_source_metadata_path", (timing ? timingMetadata : indexPath).toString(),
                "retained_source_metadata_sha256", timing ? timingHash : indexHash,
                "source_revision", "retained prior successful export; not re-decompiled against current analysis metadata",
                "new_decompilation", false));
        }
        return row("explicit_full_C_and_machine_entries", Arrays.asList(entries), "functions", sources,
            "explicit_machine_only_entries", Arrays.asList(machineOnly), "machine_only_functions", retained,
            "literal_exports", Collections.emptyList(),
            "source_completeness_scope", "current owned bodies only; no complete native CFG, literal-domain, initializer, lifecycle, or ABI inference",
            "program_metadata_changes", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> clockInputData() throws Exception {
        require(original.length == 2277376, "Original clock-input data engine file size differs");
        long[][] spans = {{0x1003dae8L, 0x1003daffL}, {0x101e2800L, 0x101e2817L},
            {0x101e2830L, 0x101e2847L}, {0x101e2908L, 0x101e291fL}, {0x101e2938L, 0x101e294fL}};
        int[] ordinals = {103, 105, 114, 116};
        long[] aliases = {0x1020bd5cL, 0x1020bd64L, 0x1020bd88L, 0x1020bd90L};
        List<Object> data = new ArrayList<>();
        int total = 16;
        for (int i = 0; i < spans.length; ++i) {
            int count = (int)(spans[i][1] - spans[i][0] + 1);
            require(count == 24, "Authorized clock-input source-data extent differs");
            data.add(row("classification", "source_data",
                "raw_source", boundedSourceSpan(spans[i][0], spans[i][1]),
                "source_proof", i == 0 ? row("kind", "six indexed native message-switch DWORDs",
                    "consumer", "1003d401", "not_VK_translation_table", true) :
                    row("kind", "24-byte registry source row", "row_ordinal", ordinals[i - 1],
                        "sequential_alias_from_existing_source_proof", address(toAddr(aliases[i - 1])),
                        "installer_entry", "10028650")));
            total += count;
        }
        long start = 0x10030ab0L, end = 0x10030abfL;
        Map<String,Object> probe = boundedSourceSpan(start, end);
        SortedMap<Address,Instruction> units = new TreeMap<>();
        Instruction first = currentProgram.getListing().getInstructionContaining(toAddr(start));
        if (first != null) units.put(first.getAddress(), first);
        InstructionIterator it = currentProgram.getListing().getInstructions(new AddressSet(toAddr(start), toAddr(end)), true);
        while (it.hasNext()) {
            Instruction ins = it.next();
            units.put(ins.getAddress(), ins);
        }
        List<Object> listing = new ArrayList<>();
        for (Instruction ins : units.values()) {
            Map<String,Object> record = instruction(ins);
            Function owner = getFunctionContaining(ins.getAddress());
            record.put("existing_instruction_min", address(ins.getMinAddress()));
            record.put("existing_instruction_max", address(ins.getMaxAddress()));
            record.put("current_owner_entry", owner == null ? null : address(owner.getEntryPoint()));
            record.put("prototype_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString());
            record.put("current_flow_type", ins.getFlowType().toString());
            record.put("cut_before_by_probe", ins.getMinAddress().compareTo(toAddr(start)) < 0);
            record.put("cut_after_by_probe", ins.getMaxAddress().compareTo(toAddr(end)) > 0);
            listing.add(record);
        }
        probe.put("classification", "bounded original-label entry probe; not a function/body/ABI export");
        probe.put("existing_instruction_context", listing);
        probe.put("existing_listing_available", !listing.isEmpty());
        probe.put("cut_qualification", "raw span is exactly16 bytes; full existing code-unit rows may cross its boundary and do not extend the authorized raw range");
        List<Object> witnesses = new ArrayList<>();
        long[] witnessSites = {0x1003d3f2L, 0x1003d3f8L, 0x1003d3fbL, 0x1003d401L,
            0x10030ca0L, 0x10030cc0L, 0x10030cc7L, 0x10030cc9L,
            0x100286c0L, 0x100286d2L, 0x100286d7L, 0x100286e0L, 0x100286e3L,
            0x100286e5L, 0x100286eaL, 0x100286edL,
            0x1002d8c1L, 0x1002d98bL, 0x1002d8d2L, 0x1002d910L, 0x10017effL, 0x10017f24L};
        String[] witnessOpcodes = {"8d86fffeffff", "83f805", "0f8716feffff", "ff2485e8da0310",
            "c705708e2210b00a0310", "833de8af221000", "7406", "ff25708e2210",
            "83c618", "b9c0bb2010", "b8581e1e10", "8b5004", "8b12", "8911", "83c018", "83c104",
            "a15cbd2010", "8b355cbd2010", "8b1588bd2010", "8b1590bd2010", "8b0d64bd2010", "8b1564bd2010"};
        for (int i = 0; i < witnessSites.length; ++i) {
            Instruction ins = getInstructionAt(toAddr(witnessSites[i]));
            require(ins != null && hex(ins.getBytes()).equals(witnessOpcodes[i]), "Existing clock-input source witness differs");
            witnesses.add(instruction(ins));
        }
        require(total == 136, "Authorized clock-input raw-byte total differs");
        return row("raw_source_data_spans", data, "entry_probe", probe, "raw_bytes_total", total,
            "existing_source_instruction_witnesses", witnesses,
            "registry_source_equations", row("alias", "1020bbc0 + 4 * row_ordinal", "source_row", "101e1e58 + 24 * row_ordinal"),
            "qualification", "raw source data and existing listing only; no VK-domain/table reconstruction, live-slot defaults, registry name strings, function extent, ABI, or runtime-initialization inference",
            "new_functions_or_instructions", false, "new_decompilations", false,
            "program_metadata_changes", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> definedDataDescription(Data data) throws Exception {
        monitor.checkCancelled();
        List<Object> components = new ArrayList<>();
        for (int i = 0; i < data.getNumComponents(); ++i) {
            Data component = data.getComponent(i);
            require(component != null, "Defined data component is unavailable");
            components.add(row("component_index", i,
                "offset_in_parent", component.getMinAddress().subtract(data.getMinAddress()),
                "field_name", component.getFieldName(), "description", definedDataDescription(component)));
        }
        Array array = data.getDataType() instanceof Array ? (Array)data.getDataType() : null;
        return row("start", address(data.getMinAddress()), "end_inclusive", address(data.getMaxAddress()),
            "length_bytes", data.getLength(), "type_name", data.getDataType().getName(),
            "type_path", data.getDataType().getPathName(),
            "type_class", data.getDataType().getClass().getSimpleName(),
            "array_count", array == null ? null : array.getNumElements(),
            "array_element_length", array == null ? null : array.getElementLength(),
            "components", components);
    }
    private Map<String,Object> clockInputFollowup() throws Exception {
        require(original.length == 2277376, "Original clock-input followup engine file size differs");
        Map<String,Object> vk = boundedSourceSpan(0x10193e4cL, 0x10194243L);
        vk.put("classification", "source data:254 ordered DWORDs for the conforming OS input subset1..254");
        vk.put("element_width_bytes", 4);
        vk.put("exported_element_count", 254);
        vk.put("qualification", "partial source range only; not full array extent, index0/255 evidence, or a universal runtime/replay validity or clamping policy");
        List<Object> probes = new ArrayList<>();
        int fixedBytes = ((Number)vk.get("bytes")).intValue();
        for (long[] span : new long[][]{{0x10030ac0L, 0x10030acfL}, {0x10030b32L, 0x10030b32L}}) {
            Map<String,Object> probe = boundedSourceSpan(span[0], span[1]);
            SortedMap<Address,Instruction> units = new TreeMap<>();
            Instruction first = currentProgram.getListing().getInstructionContaining(toAddr(span[0]));
            if (first != null) units.put(first.getAddress(), first);
            InstructionIterator it = currentProgram.getListing()
                .getInstructions(new AddressSet(toAddr(span[0]), toAddr(span[1])), true);
            while (it.hasNext()) {
                Instruction ins = it.next();
                units.put(ins.getAddress(), ins);
            }
            List<Object> context = new ArrayList<>();
            for (Instruction ins : units.values()) {
                Map<String,Object> record = instruction(ins);
                Function owner = getFunctionContaining(ins.getAddress());
                record.put("existing_instruction_min", address(ins.getMinAddress()));
                record.put("existing_instruction_max", address(ins.getMaxAddress()));
                record.put("current_owner_entry", owner == null ? null : address(owner.getEntryPoint()));
                record.put("prototype_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString());
                record.put("current_flow_type", ins.getFlowType().toString());
                record.put("cut_before_by_probe", ins.getMinAddress().compareTo(toAddr(span[0])) < 0);
                record.put("cut_after_by_probe", ins.getMaxAddress().compareTo(toAddr(span[1])) > 0);
                context.add(record);
            }
            probe.put("existing_instruction_context", context);
            probe.put("existing_listing_available", !context.isEmpty());
            probe.put("classification", "exact bounded native label/code-byte probe; not a function/body/ABI export");
            probe.put("cut_qualification", "full existing code-unit context may cross the exact raw probe boundary; it does not extend that raw range or authorize decoding or a function extent");
            probes.add(probe);
            fixedBytes += ((Number)probe.get("bytes")).intValue();
        }
        require(fixedBytes == 1033, "Authorized clock-input followup fixed raw-byte total differs");
        List<Object> names = new ArrayList<>();
        AddressSet definedBytes = new AddressSet();
        for (long at : new long[]{0x10191904L, 0x101918e4L, 0x10191864L, 0x1019184cL}) {
            Data defined = currentProgram.getListing().getDefinedDataAt(toAddr(at));
            if (defined == null) defined = currentProgram.getListing().getDefinedDataContaining(toAddr(at));
            if (defined == null) {
                names.add(row("lookup_address", address(toAddr(at)), "status", "ABSENCE",
                    "qualification", "no existing defined data; no guessed catalog/string length, encoding, or synthesized type"));
            } else {
                names.add(row("lookup_address", address(toAddr(at)), "status", "EXISTING_DEFINED_DATA",
                    "lookup_relationship", defined.getMinAddress().equals(toAddr(at)) ? "at" : "containing",
                    "actual_defined_data", definedDataDescription(defined),
                    "raw_actual_defined_extent", boundedSourceSpan(defined.getMinAddress().getOffset(), defined.getMaxAddress().getOffset())));
                definedBytes.add(defined.getMinAddress(), defined.getMaxAddress());
            }
        }
        return row("VK_source_subset_raw", vk, "bounded_code_byte_probes", probes,
            "fixed_raw_bytes_total", fixedBytes, "name_data_first_description", names,
            "name_actual_defined_extent_unique_bytes", definedBytes.getNumAddresses(),
            "qualification", "fixed1033 raw source bytes plus actual existing defined extents only; no name decoding/default encoding, initialized runtime slot values, pump end, function body or ABI inferred",
            "new_decompilations", false, "new_functions_or_instructions", false,
            "program_metadata_changes", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> actorConcreteNext() throws Exception {
        String[] entries = {"1004c260", "100ba8f0", "100c1330", "100cb3e0", "100c1270",
            "1015505d", "10092ee0", "10049ea0", "10087da0", "10087dd0", "10087d50",
            "10092c30", "10111100", "100d42f0", "10160b03", "10086a70", "10086f80"};
        String[] machineOnly = {"1001ba60", "10155870", "1015a6a7"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        require(selected.size() == 17, "Exact next-source function set differs");
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> sources = export(selected), retained = new ArrayList<>();
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll");
        Path indexPath = sourceRoot.resolve("decompilation-index.jsonl");
        Map<String,JsonObject> sourceIndex = new LinkedHashMap<>();
        Set<String> retainedEntries = new LinkedHashSet<>(Arrays.asList(machineOnly));
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject item = JsonParser.parseString(line).getAsJsonObject();
                String entry = item.get("address").getAsString();
                if (retainedEntries.contains(entry))
                    require(sourceIndex.put(entry, item) == null, "Ambiguous retained next-source index");
            }
        }
        for (String entry : machineOnly) {
            Function f = function(Long.parseUnsignedLong(entry, 16), true);
            Path machine = programOutput.resolve("machine").resolve(entry + ".jsonl");
            if (!completeMachine(f, machine)) runScript("ExportMachineEvidence.java", arguments(Collections.singleton(f)));
            require(completeMachine(f, machine), "Incomplete next-source retained machine " + entry);
            JsonObject previous = sourceIndex.get(entry);
            Path c = sourceRoot.resolve("decompiled").resolve(entry + ".c");
            require(previous != null && previous.get("success").getAsBoolean() &&
                previous.get("file").getAsString().equals("decompiled/" + entry + ".c") &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful retained next-source C " + entry);
            AddressSet instructionBytes = new AddressSet();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            int count = 0;
            while (it.hasNext()) {
                Instruction ins = it.next(); ++count;
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Next-source instruction exceeds body");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            }
            require(count > 0, "Next-source retained body lacks instructions");
            retained.add(row("entry", entry, "body_ranges", ranges(f.getBody()),
                "body_owned_bytes", f.getBody().getNumAddresses(), "instruction_count", count,
                "instruction_ranges", ranges(instructionBytes), "instruction_bytes", instructionBytes.getNumAddresses(),
                "non_instruction_body_ranges", ranges(f.getBody().subtract(instructionBytes)),
                "machine", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine)),
                "retained_source", c.toString(), "retained_source_bytes", Files.size(c),
                "retained_source_sha256", sha(Files.readAllBytes(c)), "retained_source_index_entry", previous,
                "source_revision", "retained prior successful C; fresh current-body machine guard is not full original CFG/ABI proof",
                "new_decompilation", false));
        }
        long[][] contexts = {{0x10110151L, 0x1011015bL, 0x10110156L, 3},
            {0x100d4495L, 0x100d44acL, 0x100d449aL, 15},
            {0x10083a23L, 0x10083a2cL, 0x10083a28L, 3}};
        List<Object> rawContexts = new ArrayList<>();
        int contextBytes = 0, gapBytes = 0;
        for (long[] span : contexts) {
            List<Object> ownership = new ArrayList<>();
            for (long at = span[2]; at < span[2] + span[3]; ++at) {
                Function owner = getFunctionContaining(toAddr(at));
                ownership.add(row("address", address(toAddr(at)), "current_function_entry",
                    owner == null ? null : address(owner.getEntryPoint())));
            }
            rawContexts.add(row("raw_source", boundedSourceSpan(span[0], span[1]),
                "reported_gap_start", address(toAddr(span[2])), "reported_gap_bytes", span[3],
                "current_gap_ownership_by_byte", ownership, "new_instructions_guessed_or_decoded", false));
            contextBytes += (int)(span[1] - span[0] + 1); gapBytes += (int)span[3];
        }
        require(contextBytes == 45 && gapBytes == 21, "Next-source normal raw context extent differs");
        List<Object> literals = new ArrayList<>();
        literals.add(row("raw_source", boundedSourceSpan(0x101955fcL, 0x101955ffL),
            "width_bytes", 4, "instruction_proofs", requiredLiteral(0x101955fcL, 4,
                "10086baa", "10086bcf", "10086bea", "10086c06")));
        literals.add(row("raw_source", boundedSourceSpan(0x10194854L, 0x10194857L),
            "width_bytes", 4, "instruction_proofs", requiredLiteral(0x10194854L, 4,
                "10086c22", "10086c30", "10086c4b", "10086c67")));
        List<Object> tableProof = new ArrayList<>(), tableWords = new ArrayList<>();
        long[] tableSites = {0x10086b7bL, 0x10086b99L, 0x10086b9fL};
        String[] tableOpcodes = {"83f807", "0f87e0000000", "ff24858c6c0810"};
        for (int i = 0; i < tableSites.length; ++i) {
            Instruction ins = getInstructionAt(toAddr(tableSites[i]));
            require(ins != null && hex(ins.getBytes()).equals(tableOpcodes[i]), "Actual eight-entry switch proof differs");
            tableProof.add(instruction(ins));
        }
        ByteBuffer table = ByteBuffer.wrap(bytes(0x10086c8cL, 32)).order(ByteOrder.LITTLE_ENDIAN);
        for (int i = 0; i < 8; ++i)
            tableWords.add(row("index", i, "address", address(toAddr(0x10086c8cL + i * 4L)),
                "width_bytes", 4, "raw_unsigned_le_word", Integer.toUnsignedLong(table.getInt(i * 4))));
        literals.add(row("raw_source", boundedSourceSpan(0x10086c8cL, 0x10086cabL),
            "element_count", 8, "element_width_bytes", 4, "ordered_raw_words", tableWords,
            "instruction_proofs", tableProof, "count_proof", "original CMP EAX,7 / unsigned JA / indexed DWORD JMP"));
        List<Object> records = new ArrayList<>();
        for (long at : new long[]{0x101cf22cL, 0x101cf250L, 0x101cf1fcL, 0x101cf1ecL, 0x101cf20cL}) {
            Data defined = currentProgram.getListing().getDefinedDataAt(toAddr(at));
            if (defined == null) defined = currentProgram.getListing().getDefinedDataContaining(toAddr(at));
            records.add(defined == null ? row("lookup_address", address(toAddr(at)), "status", "ABSENCE",
                "qualification", "no existing defined data; no inferred MSVC record size or synthesized type") :
                row("lookup_address", address(toAddr(at)), "status", "EXISTING_DEFINED_DATA",
                    "lookup_relationship", defined.getMinAddress().equals(toAddr(at)) ? "at" : "containing",
                    "actual_defined_data", definedDataDescription(defined),
                    "raw_actual_defined_extent", boundedSourceSpan(defined.getMinAddress().getOffset(), defined.getMaxAddress().getOffset())));
        }
        Address handlerAddress = toAddr(0x1017db80L);
        Function handlerAt = getFunctionAt(handlerAddress), handlerContaining = getFunctionContaining(handlerAddress);
        Instruction handlerInstruction = getInstructionAt(handlerAddress);
        if (handlerInstruction == null) handlerInstruction = currentProgram.getListing().getInstructionContaining(handlerAddress);
        Map<String,Object> handler = row("lookup_address", address(handlerAddress),
            "function_at", handlerAt == null ? null : row("entry", address(handlerAt.getEntryPoint()), "name", handlerAt.getName(),
                "body_ranges", ranges(handlerAt.getBody())),
            "function_containing", handlerContaining == null ? null : row("entry", address(handlerContaining.getEntryPoint()),
                "name", handlerContaining.getName(), "body_ranges", ranges(handlerContaining.getBody())),
            "instruction_status", handlerInstruction == null ? "ABSENCE" : "EXISTING_INSTRUCTION",
            "instruction_lookup_relationship", handlerInstruction == null ? null :
                handlerInstruction.getMinAddress().equals(handlerAddress) ? "at" : "containing",
            "instruction", handlerInstruction == null ? null : instruction(handlerInstruction),
            "raw_existing_instruction_extent", handlerInstruction == null ? null :
                boundedSourceSpan(handlerInstruction.getMinAddress().getOffset(), handlerInstruction.getMaxAddress().getOffset()),
            "qualification", "existing database label/ownership and single instruction only; no handler end, ordinary function, signature, or ABI inferred");
        Path contract = Paths.get("analysis/ghidra/native-actor-source/source-closure-contract.json");
        return row("authorized_contract", contract.toString(), "authorized_contract_sha256", sha(Files.readAllBytes(contract)),
            "contract_selector", "concrete_implementation_next_slice.remaining_genuine_source_prerequisites",
            "explicit_full_C_and_machine_entries", Arrays.asList(entries), "functions", sources,
            "explicit_machine_only_entries", Arrays.asList(machineOnly), "machine_only_functions", retained,
            "retained_source_index", indexPath.toString(), "retained_source_index_sha256", sha(Files.readAllBytes(indexPath)),
            "normal_raw_contexts", rawContexts, "normal_raw_context_bytes", contextBytes, "reported_normal_gap_bytes", gapBytes,
            "guarded_literals", literals, "literal_bytes", 40,
            "separate_EH_landing_raw_source", boundedSourceSpan(0x1011017fL, 0x10110193L), "EH_landing_bytes", 21,
            "EH_defined_data_first_description", records, "EH_handler_first_probe", handler,
            "EH_qualification", "separate landing bytes are not normal fallthrough; actual exception states/actions/release/rethrow remain unassigned",
            "source_completeness_scope", "full C and machine success covers current owned bodies only; original gap CFG, ABI, and unknown EH semantics are not claimed complete",
            "program_metadata_changes", false, "new_functions_or_instructions", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> dataMetadata(Data data) {
        if (data == null) return row("status", "ABSENCE", "raw_data_exported", false);
        Array array = data.getBaseDataType() instanceof Array ? (Array)data.getBaseDataType() : null;
        return row("status", data.isDefined() ? "EXISTING_DEFINED_DATA" : "EXISTING_UNDEFINED_COMPONENT", "start", address(data.getMinAddress()),
            "end_inclusive", address(data.getMaxAddress()), "length_bytes", data.getLength(),
            "type_name", data.getDataType().getName(), "type_path", data.getDataType().getPathName(),
            "base_type_name", data.getBaseDataType().getName(), "component_count", data.getNumComponents(),
            "array_count", array == null ? null : array.getNumElements(),
            "array_element_length", array == null ? null : array.getElementLength(),
            "is_pointer_definition", data.isPointer(), "raw_data_exported", false,
            "qualification", "existing database definition only; no live value or original registry name inferred");
    }
    private Map<String,Object> installerCandidate(Data field, Address slot, String basis) {
        if (field == null || !field.isDefined() || field.getLength() != 4 ||
                !field.getMinAddress().getAddressSpace().equals(slot.getAddressSpace())) return null;
        long offset = field.getMinAddress().getOffset() - 0x101e1e58L - 4;
        if (offset < 0 || offset % 24 != 0) return null;
        return row("status", "CANDIDATE_ONLY", "slot", address(slot),
            "source_storage_field", dataMetadata(field), "row_ordinal_from_actual_field_location", offset / 24,
            "row_address", address(toAddr(field.getMinAddress().getOffset() - 4)),
            "location_proof", "actual existing field at R+4; R=101e1e58+24*i",
            "slot_resolution_basis", basis, "installed_identity_proven", false, "row_raw_exported", false,
            "qualification", "candidate requires later exact numerical R..R+23 authorization and guarded bytes; no names/initializers/flags inferred");
    }
    private Map<String,Object> clockInputDefinitionFlow() throws Exception {
        require(original.length == 2277376, "Original clock definition/flow engine file size differs");
        Function explicitSource = function(0x10152990L, true);
        require(!explicitSource.isThunk(), "Authorized clock source entry is a thunk");
        Set<Function> sourceSet = Collections.singleton(explicitSource);
        runScript("ExportMachineEvidence.java", arguments(sourceSet));
        List<Object> functionSources = export(sourceSet);
        for (Object item : functionSources)
            ((Map<String,Object>)item).put("source_revision", "fresh C-only/current-owned-machine export; no inferred service meaning or ABI");
        Instruction sourceCall = directCall(0x10030ac1L, "e8ca1e1200", 0x10152990L);
        List<Object> caller = new ArrayList<>();
        long[] callerSites = {0x10030ab9L, 0x10030abbL, 0x10030ac0L, 0x10030ac6L, 0x10030ac9L, 0x10030acbL, 0x10030b32L};
        String[] callerOpcodes = {"6a00", "68308e2210", "50", "83c40c", "85c0", "7e65", "c3"};
        for (int i = 0; i < callerSites.length; ++i) {
            Instruction ins = getInstructionAt(toAddr(callerSites[i]));
            require(ins != null && hex(ins.getBytes()).equals(callerOpcodes[i]), "Explicit clock caller evidence differs");
            if (i < 3) push32(ins);
            caller.add(instruction(ins));
        }
        Address entry = toAddr(0x10030ad0L);
        Deque<Address> pending = new ArrayDeque<>(); pending.add(entry);
        Set<Address> seen = new HashSet<>();
        AddressSet visitedBytes = new AddressSet();
        List<Object> visited = new ArrayList<>(), stops = new ArrayList<>();
        while (!pending.isEmpty()) {
            monitor.checkCancelled();
            Address at = pending.removeFirst();
            if (!seen.add(at)) continue;
            Instruction ins = getInstructionAt(at);
            if (ins == null) {
                CodeUnit unit = currentProgram.getListing().getCodeUnitContaining(at);
                stops.add(row("address", address(at), "reason", "NO_EXISTING_INSTRUCTION_AT_TARGET",
                    "containing_code_unit_start", unit == null ? null : address(unit.getMinAddress()),
                    "containing_code_unit_end", unit == null ? null : address(unit.getMaxAddress()),
                    "containing_code_unit_class", unit == null ? null : unit.getClass().getSimpleName(),
                    "target_cuts_existing_code_unit", unit != null && !unit.getMinAddress().equals(at),
                    "new_decoding", false));
                continue;
            }
            byte[] raw = ins.getBytes();
            FlowType prototypeFlow = ins.getPrototype().getFlowType(ins.getInstructionContext());
            Address prototypeFall = ins.getPrototype().getFallThrough(ins.getInstructionContext());
            Address[] prototypeTargets = ins.getPrototype().getFlows(ins.getInstructionContext());
            List<String> nativeTargets = new ArrayList<>(), effectiveTargets = new ArrayList<>();
            if (prototypeTargets != null) for (Address target : prototypeTargets) nativeTargets.add(address(target));
            for (Address target : ins.getFlows()) effectiveTargets.add(address(target));
            PcodeOp[] rawPcode = ins.getPcode(false);
            boolean nativeReturn = false;
            for (PcodeOp op : rawPcode) if (op.getOpcode() == PcodeOp.RETURN) nativeReturn = true;
            Address callFall = prototypeFlow.isCall() ?
                (prototypeFall == null ? ins.getMaxAddress().add(1) : prototypeFall) : null;
            Function owner = getFunctionContaining(at);
            visited.add(row("address", address(at), "end_inclusive", address(ins.getMaxAddress()), "length", raw.length,
                "raw_bytes_hex", hex(raw), "raw_sha256", sha(raw), "original_file_sha256", ENGINE_SHA,
                "program_guard_reference", "top-level.program_guard",
                "text", ins.toString(), "flow_override", ins.getFlowOverride().toString(),
                "prototype_flow_type", prototypeFlow.toString(), "effective_flow_type", ins.getFlowType().toString(),
                "prototype_targets", nativeTargets, "effective_targets", effectiveTargets,
                "prototype_fallthrough", address(prototypeFall), "default_fallthrough", address(ins.getDefaultFallThrough()),
                "effective_fallthrough", address(ins.getFallThrough()), "followed_call_fallthrough", address(callFall),
                "raw_pcode", pcode(rawPcode), "effective_pcode", pcode(ins.getPcode(true)),
                "current_owner_entry", owner == null ? null : address(owner.getEntryPoint()),
                "owner_contains_entire_instruction", owner != null && owner.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()),
                "raw_extent_cut", false,
                "effective_fallthrough_differs_from_native", prototypeFlow.isCall() && !Objects.equals(callFall, ins.getFallThrough()),
                "call_fallthrough_qualification", prototypeFlow.isCall() ?
                    "native prototype or raw x86 CALL end+1 only; no callee edge and no observed-return/ABI claim; analysis false CALL_RETURN remains unmodified" : null));
            visitedBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            if (prototypeFlow.isCall()) {
                pending.add(callFall);
            } else if (nativeReturn) {
                stops.add(row("address", address(at), "reason", "NATIVE_RETURN"));
            } else if (prototypeFlow.isComputed()) {
                stops.add(row("address", address(at), "reason", "COMPUTED_INDIRECT_NOT_TRAVERSED",
                    "existing_target_metadata_recorded_only", true));
            } else {
                if (prototypeFlow.isJump()) {
                    if (prototypeTargets == null || prototypeTargets.length == 0)
                        stops.add(row("address", address(at), "reason", "DIRECT_BRANCH_WITHOUT_EXISTING_TARGET"));
                    else for (Address target : prototypeTargets) pending.add(target);
                    if (prototypeFall != null) pending.add(prototypeFall);
                } else if (prototypeFlow.isTerminal()) {
                    stops.add(row("address", address(at), "reason", "NATIVE_TERMINAL"));
                } else if (prototypeFall != null) {
                    pending.add(prototypeFall);
                } else {
                    stops.add(row("address", address(at), "reason", "NO_NATIVE_FALLTHROUGH"));
                }
            }
        }
        long[] slots = {0x102257b0L, 0x102281e4L, 0x10225b18L, 0x102259f0L,
            0x10228190L, 0x10225b40L, 0x102281f8L, 0x10225a38L};
        Set<Address> slotAddresses = new LinkedHashSet<>();
        for (long slot : slots) slotAddresses.add(toAddr(slot));
        Address tableBase = toAddr(0x101e1e58L);
        Data table = currentProgram.getListing().getDefinedDataAt(tableBase);
        if (table == null) table = currentProgram.getListing().getDefinedDataContaining(tableBase);
        Array declaredArray = table != null && table.getBaseDataType() instanceof Array ? (Array)table.getBaseDataType() : null;
        boolean structuredLookup = declaredArray != null && table.getMinAddress().equals(tableBase) &&
            declaredArray.getElementLength() == 24 && table.getNumComponents() == declaredArray.getNumElements() &&
            table.getLength() == 24L * declaredArray.getNumElements();
        Data firstDeclaredRow = structuredLookup && table.getNumComponents() > 0 ? table.getComponent(0) : null;
        structuredLookup = structuredLookup && firstDeclaredRow != null && firstDeclaredRow.isStructure() &&
            firstDeclaredRow.getLength() == 24 && firstDeclaredRow.getMinAddress().equals(tableBase);
        Map<Address,List<Object>> candidates = new LinkedHashMap<>();
        Map<Address,List<Object>> references = new LinkedHashMap<>();
        for (Address slot : slotAddresses) {
            List<Object> refs = new ArrayList<>(), matches = new ArrayList<>();
            candidates.put(slot, matches); references.put(slot, refs);
            ReferenceIterator it = currentProgram.getReferenceManager().getReferencesTo(slot);
            while (it.hasNext()) {
                Reference ref = it.next();
                if (!ref.getReferenceType().isData()) continue;
                Data source = currentProgram.getListing().getDefinedDataAt(ref.getFromAddress());
                if (source == null) source = currentProgram.getListing().getDefinedDataContaining(ref.getFromAddress());
                Data field = source == null ? null : source.getPrimitiveAt((int)ref.getFromAddress().subtract(source.getMinAddress()));
                boolean exactField = field != null && field.isDefined() && field.getMinAddress().equals(ref.getFromAddress());
                Boolean pointerMatch = null;
                if (exactField && field.isPointer() && !slotAddresses.contains(field.getMinAddress()))
                    pointerMatch = Boolean.valueOf(slot.equals(field.getValue()));
                refs.add(row("from", address(ref.getFromAddress()), "to", address(slot),
                    "reference_type", ref.getReferenceType().toString(), "reference_source", ref.getSource().toString(),
                    "operand_index", ref.getOperandIndex(), "source_defined_data", dataMetadata(source),
                    "source_primitive_field", dataMetadata(field), "existing_defined_pointer_matches_slot", pointerMatch,
                    "raw_data_exported", false));
                if (exactField && !slotAddresses.contains(field.getMinAddress()) && !Boolean.FALSE.equals(pointerMatch)) {
                    Map<String,Object> candidate = installerCandidate(field, slot,
                        pointerMatch == null ? "existing data-reference metadata to S; no field-byte proof exported" :
                            "existing defined pointer object resolves to S; no row bytes exported");
                    if (candidate != null) matches.add(candidate);
                }
            }
        }
        if (structuredLookup) {
            for (int i = 0; i < table.getNumComponents(); ++i) {
                monitor.checkCancelled();
                Data rowData = table.getComponent(i);
                if (rowData == null || !rowData.isStructure() || rowData.getLength() != 24 ||
                    !rowData.getMinAddress().equals(tableBase.add(24L * i))) continue;
                Data field = rowData.getPrimitiveAt(4);
                if (field == null || !field.isDefined() || field.getLength() != 4 ||
                    !field.getMinAddress().equals(rowData.getMinAddress().add(4)) || slotAddresses.contains(field.getMinAddress())) continue;
                Object value = field.getValue();
                Address resolved = value instanceof Address ? (Address)value :
                    value instanceof ghidra.program.model.scalar.Scalar ?
                        toAddr(((ghidra.program.model.scalar.Scalar)value).getUnsignedValue()) : null;
                if (resolved == null || !slotAddresses.contains(resolved)) continue;
                Map<String,Object> candidate = installerCandidate(field, resolved,
                    "slot equality of existing declared24-byte structure array field at+4; metadata only");
                if (candidate != null) {
                    candidate.put("matched_row_definition", dataMetadata(rowData));
                    candidates.get(resolved).add(candidate);
                }
            }
        }
        List<Object> slotDefinitions = new ArrayList<>();
        for (Address slot : slotAddresses) {
            Data definition = currentProgram.getListing().getDefinedDataAt(slot);
            if (definition == null) definition = currentProgram.getListing().getDefinedDataContaining(slot);
            slotDefinitions.add(row("slot", address(slot), "existing_definition", dataMetadata(definition),
                "definition_lookup_relationship", definition == null ? null : definition.getMinAddress().equals(slot) ? "at" : "containing",
                "existing_data_references", references.get(slot), "installer_candidates", candidates.get(slot),
                "candidate_status", candidates.get(slot).isEmpty() ? "ABSENCE_OF_EXISTING_DEFINITION_MATCH" : "CANDIDATE_ONLY",
                "slot_bytes_or_live_value_read", false, "row_raw_exported", false,
                "qualification", "absence of metadata match does not prove no original installer; pointed writes are not slot assignments or defaults"));
        }
        return row("explicit_full_C_and_machine_entries", Collections.singletonList("10152990"),
            "function_source_success", true, "functions", functionSources,
            "explicit_caller_call", instruction(sourceCall), "caller_raw_stack_and_signed_return_gate", caller,
            "caller_qualification", "three raw32-bit PUSHes, caller ADD ESP12, TEST/JLE to RET only; no service meaning, formal parameter types, message-pump/codepage/import ABI inferred",
            "existing_listing_flow", row("entry", address(entry), "instructions", visited,
                "visited_instruction_ranges", ranges(visitedBytes), "visited_instruction_bytes", visitedBytes.getNumAddresses(),
                "stops", stops, "callee_edges_followed", false, "new_instruction_decoding", false,
                "native_CFG_or_body_complete_claim", false),
            "slot_definition_metadata_only", slotDefinitions,
            "registry_base_first_defined_data", dataMetadata(table),
            "registry_base_lookup_relationship", table == null ? null : table.getMinAddress().equals(tableBase) ? "at" : "containing",
            "structured_slot_equality_lookup_permitted", structuredLookup,
            "registry_lookup_policy", "only actual declared24-byte structure-array extent/fields; absent or incompatible metadata means no scan, guessed bounds, base dump, row bytes or names",
            "source_scope_qualification", "explicit function-source success is separate from listing reachability/stops and eight metadata lookup absences; no runtime state/default/controller/codepage/ABI assumptions",
            "program_metadata_changes", false, "new_functions_or_instructions", false, "automatic_call_graph_expansion", false);
    }
    private long originalFileOffset(long at, int count) {
        require(count > 0 && at >= 0 && at <= 0xffffffffL && at + count <= 0x100000000L,
            "Invalid original-backed source extent");
        for (Object item : (List<?>)programGuard.get("mapped_original_extents")) {
            Map<?,?> extent = (Map<?,?>)item;
            long start = Long.parseUnsignedLong((String)extent.get("address"), 16);
            long length = ((Number)extent.get(extent.containsKey("bytes") ? "bytes" : "mapped_bytes_checked")).longValue();
            if (at < start || at + count > start + length) continue;
            long offset = ((Number)extent.get("file_offset")).longValue() + at - start;
            require(offset >= 0 && offset + count <= original.length, "Original-backed file extent exceeds guarded file");
            return offset;
        }
        throw new IllegalArgumentException("Source extent is not completely original-backed: " + Long.toHexString(at) + "/" + count);
    }
    private byte[] originalBackedBytes(long at, int count) throws Exception {
        long offset = originalFileOffset(at, count);
        byte[] raw = bytes(at, count);
        for (int i = 0; i < count; ++i)
            require(raw[i] == original[(int)offset + i], "Original-backed source byte differs");
        return raw;
    }
    private Map<String,Object> clockInputSelectedRows() throws Exception {
        long[] slots = {0x102257b0L, 0x102281e4L, 0x10225b18L, 0x102259f0L,
            0x10228190L, 0x10225b40L, 0x102281f8L, 0x10225a38L};
        Map<Long,List<Object>> matches = new LinkedHashMap<>();
        for (long slot : slots) matches.put(slot, new ArrayList<>());
        List<Object> witnesses = new ArrayList<>();
        long[] witnessSites = {0x10028650L, 0x1002865eL, 0x10028660L, 0x10028665L, 0x100286adL,
            0x100286c0L, 0x100286c3L, 0x100286c7L, 0x100286cfL, 0x100286d2L, 0x100286dcL,
            0x100286e7L, 0x100286eaL, 0x100286edL, 0x100286f0L, 0x100286f3L};
        String[] witnessOpcodes = {"833d581e1e1000", "7469", "be641e1e10", "8b46f4", "8b56f8",
            "83c618", "837ef400", "759c", "803a5f", "b9c0bb2010", "7417",
            "8b5018", "83c018", "83c104", "803a5f", "75eb"};
        for (int i = 0; i < witnessSites.length; ++i) {
            Instruction ins = getInstructionAt(toAddr(witnessSites[i]));
            require(ins != null && hex(ins.getBytes()).equals(witnessOpcodes[i]), "Actual initializer/alias loop proof differs");
            witnesses.add(instruction(ins));
        }
        long rowAddress = 0x101e1e58L, ordinal = 0, prefixCount = 0;
        Map<String,Object> terminator = null, prefixEnd = null;
        String scanFailure = null;
        boolean prefixOpen = true;
        try {
            for (;;) {
                monitor.checkCancelled();
                byte[] nameWord = originalBackedBytes(rowAddress, 4);
                long namePointer = Integer.toUnsignedLong(ByteBuffer.wrap(nameWord).order(ByteOrder.LITTLE_ENDIAN).getInt());
                if (namePointer == 0) {
                    terminator = row("source_address", address(toAddr(rowAddress)), "row_ordinal", ordinal,
                        "width_bytes", 4, "raw_bytes_hex", hex(nameWord), "raw_sha256", sha(nameWord),
                        "raw_name_pointer_word_unsigned", namePointer, "original_file_sha256", ENGINE_SHA,
                        "program_guard_reference", "top-level.program_guard", "all_raw_bytes_equal_original_backing", true);
                    break;
                }
                originalFileOffset(rowAddress, 24);
                long storage = Integer.toUnsignedLong(ByteBuffer.wrap(originalBackedBytes(rowAddress + 4, 4))
                    .order(ByteOrder.LITTLE_ENDIAN).getInt());
                Data nameDefinition = null;
                List<Object> rowMatches = matches.get(storage);
                if (rowMatches != null) {
                    nameDefinition = currentProgram.getListing().getDefinedDataAt(toAddr(namePointer));
                    if (nameDefinition == null)
                        nameDefinition = currentProgram.getListing().getDefinedDataContaining(toAddr(namePointer));
                }
                byte[] testedFirstByte = null;
                if (prefixOpen) {
                    testedFirstByte = originalBackedBytes(namePointer, 1);
                    if ((testedFirstByte[0] & 0xff) == 0x5f) {
                        prefixEnd = row("first_excluded_row_ordinal", ordinal, "row_address", address(toAddr(rowAddress)),
                            "name_pointer", address(toAddr(namePointer)), "tested_source_address", address(toAddr(namePointer)),
                            "width_bytes", 1, "raw_bytes_hex", hex(testedFirstByte), "raw_sha256", sha(testedFirstByte),
                            "actual_predicate", "native CMP BYTE[name],5f", "prefix_eligible_row_count", prefixCount,
                            "original_file_sha256", ENGINE_SHA, "program_guard_reference", "top-level.program_guard",
                            "all_raw_bytes_equal_original_backing", true, "initializer_termination", false);
                        prefixOpen = false;
                    } else ++prefixCount;
                }
                if (rowMatches != null) {
                    byte[] raw = originalBackedBytes(rowAddress, 24);
                    ByteBuffer words = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN);
                    require(Integer.toUnsignedLong(words.getInt(0)) == namePointer &&
                        Integer.toUnsignedLong(words.getInt(4)) == storage, "Selected row source words changed");
                    Map<String,Object> name = row("lookup_address", address(toAddr(namePointer)),
                        "existing_definition", dataMetadata(nameDefinition),
                        "lookup_relationship", nameDefinition == null ? null :
                            nameDefinition.getMinAddress().equals(toAddr(namePointer)) ? "at" : "containing",
                        "status", nameDefinition == null ? "UNKNOWN_NAME_BYTES_ABSENT_DEFINED_DATA" : "EXISTING_DEFINED_EXTENT",
                        "name_decoded_or_encoding_assumed", false);
                    if (nameDefinition != null) {
                        byte[] nameRaw = originalBackedBytes(nameDefinition.getMinAddress().getOffset(), nameDefinition.getLength());
                        name.put("raw_actual_defined_extent", row("start", address(nameDefinition.getMinAddress()),
                            "end_inclusive", address(nameDefinition.getMaxAddress()), "bytes", nameRaw.length,
                            "raw_bytes_hex", hex(nameRaw), "raw_sha256", sha(nameRaw), "original_file_sha256", ENGINE_SHA,
                            "program_guard_reference", "top-level.program_guard", "all_raw_bytes_equal_original_backing", true));
                    }
                    long alias = 0x1020bbc0L + 4 * ordinal;
                    require(!prefixOpen || alias <= 0xffffffffL, "Source alias address overflows32 bits");
                    rowMatches.add(row("row_address", address(toAddr(rowAddress)), "row_ordinal", ordinal,
                        "storage_word_unsigned", storage, "storage_address", address(toAddr(storage)),
                        "name_pointer_word_unsigned", namePointer, "name_pointer", address(toAddr(namePointer)),
                        "raw_initial_words_unsigned", Arrays.asList(Integer.toUnsignedLong(words.getInt(8)),
                            Integer.toUnsignedLong(words.getInt(12)), Integer.toUnsignedLong(words.getInt(16))),
                        "raw_flags_word_unsigned", Integer.toUnsignedLong(words.getInt(20)),
                        "width_bytes", 24, "raw_bytes_hex", hex(raw), "raw_sha256", sha(raw),
                        "original_file_sha256", ENGINE_SHA, "program_guard_reference", "top-level.program_guard",
                        "all_raw_bytes_equal_original_backing", true, "name_definition_first", name,
                        "alias_from_prefix_loop", prefixOpen ? address(toAddr(alias)) : null,
                        "alias_status", prefixOpen ? "SOURCE_PREFIX_FORMULA_ONLY" : "NO_ALIAS_FROM_PREFIX_LOOP",
                        "matched_prefix_predicate_first_byte", testedFirstByte == null ? null :
                            row("source_address", address(toAddr(namePointer)), "width_bytes", 1,
                                "raw_bytes_hex", hex(testedFirstByte), "raw_sha256", sha(testedFirstByte)),
                        "qualification", "raw initializer source words/flags, not live defaults or executed initialization; no array extent declaration/name encoding inferred"));
                }
                require(rowAddress <= 0xffffffffL - 24 && ordinal < (0xffffffffL - 0x101e1e58L) / 24,
                    "Source row iteration overflows32 bits");
                rowAddress += 24; ++ordinal;
            }
        } catch (Exception failure) {
            scanFailure = failure.toString();
        }
        boolean complete = terminator != null && prefixEnd != null && scanFailure == null;
        if (scanFailure == null && prefixEnd == null)
            scanFailure = "No actual underscore alias-prefix termination observed before initializer null-name termination";
        List<Object> selected = new ArrayList<>();
        int selectedRowCount = 0;
        for (Map.Entry<Long,List<Object>> item : matches.entrySet()) {
            selectedRowCount += item.getValue().size();
            selected.add(row("storage_slot", address(toAddr(item.getKey())), "all_matching_rows", item.getValue(),
                "match_status", item.getValue().isEmpty() ?
                    (complete ? "ABSENCE_IN_COMPLETE_SOURCE_INITIALIZER_SCAN" : "UNKNOWN_PARTIAL_SOURCE_SCAN") :
                    (complete ? "ALL_MATCHES_IN_COMPLETE_SOURCE_INITIALIZER_SCAN" : "PARTIAL_MATCHES_ONLY")));
        }
        return row("source_scan_complete", complete, "scan_status", complete ? "COMPLETE" : "PARTIAL_FAIL_CLOSED",
            "scan_failure", scanFailure, "initializer_terminated_by_null_name_DWORD", terminator != null,
            "initializer_null_name_terminator", terminator, "rows_examined_before_null_name", ordinal,
            "alias_prefix_termination", prefixEnd, "alias_prefix_status", prefixEnd == null ? "UNKNOWN_PARTIAL" : "OBSERVED_NATIVE5F_PREDICATE",
            "source_initializer_and_alias_instruction_proofs", witnesses,
            "selected_storage_matches", selected, "selected_row_count", selectedRowCount,
            "lookup_policy", "source-only24-byte initializer iteration until actual null name DWORD; underscore byte terminates only separate alias prefix; all duplicates of eight targets retained",
            "full_table_or_all_names_dump", false, "source_algorithm_executed_as_original_code", false,
            "runtime_defaults_or_array_extent_inferred", false, "program_metadata_changes", false,
            "new_functions_or_instructions", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> originalSourceSpan(long at, int count) throws Exception {
        return originalSourceSpan(at, originalBackedBytes(at, count));
    }
    private Map<String,Object> originalSourceSpan(long at, byte[] raw) throws Exception {
        int count = raw.length;
        return row("source_address", address(toAddr(at)), "end_inclusive", address(toAddr(at + count - 1L)),
            "width_bytes", count, "raw_bytes_hex", hex(raw), "raw_sha256", sha(raw),
            "original_file_offset", originalFileOffset(at, count), "original_file_sha256", ENGINE_SHA,
            "program_guard_reference", "top-level.program_guard", "all_raw_bytes_equal_original_backing", true);
    }
    private Map<String,Object> originalNulSource(long at) throws Exception {
        long firstOffset = originalFileOffset(at, 1);
        int count = 0;
        for (;;) {
            monitor.checkCancelled();
            require(count < Integer.MAX_VALUE - 1, "NUL source extent overflows");
            long offset = originalFileOffset(at + count, 1);
            require(offset == firstOffset + count, "NUL source crosses non-contiguous original backing");
            if (original[(int)offset] == 0) {
                Map<String,Object> source = originalSourceSpan(at, count + 1);
                source.put("payload_bytes_before_actual_NUL", count);
                source.put("actual_NUL_address", address(toAddr(at + count)));
                source.put("termination", "ACTUAL_SOURCE_NUL_BYTE");
                source.put("text_decoded_or_encoding_language_assumed", false);
                return source;
            }
            ++count;
        }
    }
    private Map<String,Object> actorServicesNext() throws Exception {
        String[] entries = {"10037120", "10032870", "10032890"};
        Set<Function> selected = new LinkedHashSet<>();
        List<Object> definitions = new ArrayList<>(), sources = new ArrayList<>(), witnesses = new ArrayList<>();
        for (String entry : entries) {
            Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
            boolean present = f != null && !f.isExternal();
            definitions.add(row("requested_entry", entry, "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "qualification", "exact existing function lookup; no containing-function or ABI substitute"));
            if (present) selected.add(f);
        }
        long[] witnessSites = {0x10037259L, 0x10037262L, 0x10037265L, 0x10037267L,
            0x10037269L, 0x1003726bL, 0x10037270L, 0x10037273L, 0x10037279L,
            0x1003727bL, 0x1003727dL, 0x10037282L, 0x1003728dL, 0x10037290L,
            0x10037296L, 0x100787aaL, 0x100787adL, 0x100787b0L, 0x100787b2L, 0x100787b9L};
        String[] witnessOpcodes = {"8b0d48461f10", "85c9", "7416", "3be9", "741e", "83c001",
            "c1e104", "8b8948461f10", "85c9", "75ea", "beac3c1910", "bf943c1910",
            "c1e004", "8bb04c461f10", "8bb850461f10", "0fbec8", "83f974", "772a",
            "0fb6893c880710", "ff248d18880710"};
        for (int i = 0; i < witnessSites.length; ++i) {
            Instruction ins = getInstructionAt(toAddr(witnessSites[i]));
            require(ins != null && hex(ins.getBytes()).equals(witnessOpcodes[i]), "Actual catalog/classifier instruction proof differs");
            require(Arrays.equals(ins.getBytes(), originalBackedBytes(witnessSites[i], ins.getLength())),
                "Catalog/classifier instruction differs from original backing");
            witnesses.add(instruction(ins));
        }
        long[] identifiers = {0x3edL, 0x4b1L};
        Map<Long,Map<String,Object>> found = new LinkedHashMap<>();
        Map<String,Object> sentinel = null;
        long rowAddress = 0x101f4648L, ordinal = 0;
        while (found.size() < identifiers.length) {
            monitor.checkCancelled();
            byte[] identifierRaw = originalBackedBytes(rowAddress, 4);
            long identifier = Integer.toUnsignedLong(ByteBuffer.wrap(identifierRaw).order(ByteOrder.LITTLE_ENDIAN).getInt());
            if (identifier == 0) {
                sentinel = originalSourceSpan(rowAddress, identifierRaw);
                sentinel.put("actual_identifier_word_unsigned", identifier);
                sentinel.put("row_ordinal", ordinal);
                sentinel.put("termination", "FIRST_ACTUAL_ZERO_IDENTIFIER_DWORD");
                break;
            }
            if ((identifier == identifiers[0] || identifier == identifiers[1]) && !found.containsKey(identifier)) {
                byte[] raw = originalBackedBytes(rowAddress, 12);
                ByteBuffer fields = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN);
                require(Integer.toUnsignedLong(fields.getInt(0)) == identifier, "Selected catalog identifier changed");
                long descriptor = Integer.toUnsignedLong(fields.getInt(4)), template = Integer.toUnsignedLong(fields.getInt(8));
                Map<String,Object> match = originalSourceSpan(rowAddress, raw);
                match.put("status", "FIRST_MATCH_BEFORE_ANY_ZERO_IDENTIFIER");
                match.put("row_ordinal", ordinal);
                match.put("identifier_word_unsigned", identifier);
                match.put("requested_identifier_word_unsigned", identifier);
                match.put("descriptor_pointer_word_unsigned", descriptor);
                match.put("template_pointer_word_unsigned", template);
                match.put("descriptor_source", originalNulSource(descriptor));
                match.put("template_source", originalNulSource(template));
                match.put("record_plus_c_read_or_record_extent_declared", false);
                found.put(identifier, match);
            }
            if (found.size() == identifiers.length) break;
            require(rowAddress <= 0xffffffffL - 16 && ordinal < Integer.MAX_VALUE,
                "Catalog original stride/ordinal overflows");
            rowAddress += 16;
            ++ordinal;
        }
        List<Object> lookups = new ArrayList<>(), directStrings = new ArrayList<>(), targetCells = new ArrayList<>();
        for (long identifier : identifiers) {
            Map<String,Object> match = found.get(identifier);
            lookups.add(match != null ? match : row("requested_identifier_word_unsigned", identifier,
                "status", "NO_MATCH_BEFORE_FIRST_ACTUAL_ZERO_IDENTIFIER", "actual_zero_sentinel_proof", sentinel));
        }
        String[] directAddresses = {"10193cac", "10193c94", "1018b8c8", "1018b8c4", "1018b8c0",
            "10192914", "10193c90", "10193c8c", "1018f148", "10193c88", "10193c84",
            "1018f154", "10193c80", "1018f14c"};
        for (int i = 0; i < directAddresses.length; ++i) {
            Map<String,Object> source = originalNulSource(Long.parseUnsignedLong(directAddresses[i], 16));
            source.put("authorized_source_role", i < 2 ? "DIRECT_FALLBACK" : "DIRECT_NEEDLE");
            directStrings.add(source);
        }
        byte[] classifier = originalBackedBytes(0x1007883cL, 117);
        Set<Integer> classes = new TreeSet<>();
        for (byte value : classifier) classes.add(value & 0xff);
        for (int value : classes) {
            long at = 0x10078818L + 4L * value;
            byte[] raw = originalBackedBytes(at, 4);
            Map<String,Object> cell = originalSourceSpan(at, raw);
            long word = Integer.toUnsignedLong(ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).getInt());
            cell.put("actual_classifier_byte_unsigned", value);
            cell.put("actual_indexed_DWORD_word_unsigned", word);
            cell.put("selection", "ONLY_UNIQUE_BYTE_VALUES_IN_ACTUAL_117_BYTE_CLASSIFIER");
            cell.put("target_followed_or_table_declaration_inferred", false);
            targetCells.add(cell);
        }
        if (!selected.isEmpty()) {
            runScript("ExportMachineEvidence.java", arguments(selected));
            sources = export(selected);
            for (Object item : sources)
                ((Map<String,Object>)item).put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        return row("explicit_full_C_and_machine_entries", Arrays.asList(entries),
            "existing_function_definitions", definitions, "functions", sources,
            "function_source_complete", selected.size() == entries.length && sources.size() == entries.length,
            "catalog_selection", row("base", "101f4648", "actual_stride_bytes", 16, "lookups", lookups,
                "first_zero_sentinel", sentinel, "table_count_extent_or_record_plus_c_inferred_or_dumped", false),
            "direct_fallback_and_needle_NUL_sources", directStrings, "actual_readsite_instruction_proofs", witnesses,
            "escape_classifier_source", originalSourceSpan(0x1007883cL, classifier),
            "actually_indexed_unique_DWORD_cells", targetCells,
            "source_completeness_scope", "existing current-owned C/machine bodies and explicitly authorized original-source data only; no original CFG/ABI, ACP/language/live catalog or service/library/UI policy inferred",
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
    }
    private Map<String,Object> spriteCountAlgorithmSource() throws Exception {
        String entry = "1015abfb";
        Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
        boolean present = f != null && !f.isExternal();
        Map<String,Map<String,Object>> coverage = new LinkedHashMap<>();
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Collections.singletonList(entry),
            "existing_function_definitions", Collections.singletonList(row("requested_entry", entry,
                "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false)),
            "functions", new ArrayList<>(), "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "current-owned metadata-flow coverage only, not whole original CFG or delegated locale/TLS/parser semantics; ABI/NoReturn/default-currentflow/override values are current annotations",
            "callee_caller_other_CRT_literal_RAM_locale_TLS_unowned_or_runtime_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (!present) return evidence;
        AddressSet instructionBytes = new AddressSet();
        List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>(), frontiers = new ArrayList<>();
        Map<String,Object> record = row("entry", entry, "name", f.getName(), "stored_abi", storedAbi(f),
            "stored_no_return_annotation", f.hasNoReturn(), "body_ranges", ranges(f.getBody()),
            "body_owned_bytes", f.getBody().getNumAddresses(), "raw_body_range_hashes", rawRanges,
            "owned_instruction_hashes", instructionHashes, "native_CALL_fallthrough_outside_current_owned_body", frontiers);
        coverage.put(entry, record);
        int count = 0;
        String failure = null;
        try {
            for (AddressRange range : f.getBody().getAddressRanges()) {
                long length = range.getLength();
                require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned count algorithm raw extent");
                byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                    "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
            }
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                monitor.checkCancelled();
                Instruction ins = it.next();
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Count algorithm instruction exceeds current-owned body");
                byte[] raw = ins.getBytes();
                require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                    "Count algorithm instruction differs from original backing");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                ++count;
                instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                    "raw_sha256", sha(raw), "stored_flow_override", ins.getFlowOverride().toString(),
                    "current_flow_type", ins.getFlowType().toString(),
                    "native_default_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                    "all_raw_bytes_equal_original_backing", true));
                if (ins.getLength() == 5 && raw[0] == (byte)0xe8) {
                    Address nativeNext = ins.getMaxAddress().addNoWrap(1);
                    if (!f.getBody().contains(nativeNext))
                        frontiers.add(row("owned_CALL_instruction", instruction(ins),
                            "original_x86_E8_potential_fallthrough", address(nativeNext),
                            "qualification", "exact native potential fallthrough outside current body; callee return/original continuation extent not inferred, no bytes exported or metadata changed"));
                }
            }
        } catch (Exception error) {
            failure = error.toString();
        }
        AddressSet gaps = new AddressSet(f.getBody());
        gaps.delete(instructionBytes);
        boolean complete = failure == null && count > 0 && gaps.isEmpty() && getInstructionAt(f.getEntryPoint()) != null;
        record.put("instruction_ranges", ranges(instructionBytes));
        record.put("instruction_bytes", instructionBytes.getNumAddresses());
        record.put("instruction_count", count);
        record.put("non_instruction_body_ranges", ranges(gaps));
        record.put("owned_instruction_gap_free", complete);
        record.put("coverage_failure", failure);
        if (!complete) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        Set<Function> selected = Collections.singleton(f);
        runScript("ExportMachineEvidence.java", arguments(selected));
        require(completeMachine(f), "Incomplete current-owned count algorithm machine");
        List<Object> sources = export(selected);
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(f));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only, not complete original CFG/delegated locale/TLS/parser");
        }
        evidence.put("functions", sources);
        evidence.put("function_source_complete", sources.size() == 1);
        return evidence;
    }
    private Map<String,Object> spriteDecimalConverterSource() throws Exception {
        String entry = "1015ae26";
        Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
        boolean present = f != null && !f.isExternal();
        Map<String,Map<String,Object>> coverage = new LinkedHashMap<>();
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Collections.singletonList(entry),
            "existing_function_definitions", Collections.singletonList(row("requested_entry", entry,
                "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false)),
            "functions", new ArrayList<>(), "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "current-owned metadata-flow coverage only, not whole original CFG or delegated decimal grammar; ABI/NoReturn/default-currentflow/override values are current annotations",
            "callee_caller_other_CRT_literal_RAM_unowned_or_runtime_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (!present) return evidence;
        AddressSet instructionBytes = new AddressSet();
        List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>(), frontiers = new ArrayList<>();
        Map<String,Object> record = row("entry", entry, "name", f.getName(), "stored_abi", storedAbi(f),
            "stored_no_return_annotation", f.hasNoReturn(), "body_ranges", ranges(f.getBody()),
            "body_owned_bytes", f.getBody().getNumAddresses(), "raw_body_range_hashes", rawRanges,
            "owned_instruction_hashes", instructionHashes, "native_CALL_fallthrough_outside_current_owned_body", frontiers);
        coverage.put(entry, record);
        int count = 0;
        String failure = null;
        try {
            for (AddressRange range : f.getBody().getAddressRanges()) {
                long length = range.getLength();
                require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned decimal converter raw extent");
                byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                    "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
            }
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                monitor.checkCancelled();
                Instruction ins = it.next();
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Decimal converter instruction exceeds current-owned body");
                byte[] raw = ins.getBytes();
                require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                    "Decimal converter instruction differs from original backing");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                ++count;
                instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                    "raw_sha256", sha(raw), "stored_flow_override", ins.getFlowOverride().toString(),
                    "current_flow_type", ins.getFlowType().toString(),
                    "native_default_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                    "all_raw_bytes_equal_original_backing", true));
                if (ins.getLength() == 5 && raw[0] == (byte)0xe8) {
                    Address nativeNext = ins.getMaxAddress().addNoWrap(1);
                    if (!f.getBody().contains(nativeNext))
                        frontiers.add(row("owned_CALL_instruction", instruction(ins),
                            "original_x86_E8_potential_fallthrough", address(nativeNext),
                            "qualification", "exact native potential fallthrough outside current body; callee return/original continuation extent not inferred, no bytes exported or metadata changed"));
                }
            }
        } catch (Exception error) {
            failure = error.toString();
        }
        AddressSet gaps = new AddressSet(f.getBody());
        gaps.delete(instructionBytes);
        boolean complete = failure == null && count > 0 && gaps.isEmpty() && getInstructionAt(f.getEntryPoint()) != null;
        record.put("instruction_ranges", ranges(instructionBytes));
        record.put("instruction_bytes", instructionBytes.getNumAddresses());
        record.put("instruction_count", count);
        record.put("non_instruction_body_ranges", ranges(gaps));
        record.put("owned_instruction_gap_free", complete);
        record.put("coverage_failure", failure);
        if (!complete) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        Set<Function> selected = Collections.singleton(f);
        runScript("ExportMachineEvidence.java", arguments(selected));
        require(completeMachine(f), "Incomplete current-owned decimal converter machine");
        List<Object> sources = export(selected);
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(f));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only, not complete original CFG/delegated parser");
        }
        evidence.put("functions", sources);
        evidence.put("function_source_complete", sources.size() == 1);
        return evidence;
    }
    private Map<String,Object> spriteCacheCopySource(boolean requirePlainFlow, String... entries) throws Exception {
        Map<String,Function> selected = new LinkedHashMap<>();
        Map<String,Map<String,Object>> coverage = new LinkedHashMap<>();
        List<Object> definitions = new ArrayList<>(), sources = new ArrayList<>();
        for (String entry : entries) {
            Address requested = toAddr(Long.parseUnsignedLong(entry, 16));
            Function f = getFunctionAt(requested);
            boolean present = f != null && !f.isExternal() && !f.isThunk() &&
                requested.equals(f.getEntryPoint()) && f.getBody().contains(requested);
            definitions.add(row("requested_entry", entry,
                "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "existing_is_thunk", f == null ? null : f.isThunk(),
                "function_created", false, "containing_function_substituted", false));
            if (present) selected.put(entry, f);
        }
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Arrays.asList(entries),
            "existing_function_definitions", definitions, "current_owned_coverage", coverage,
            "functions", sources, "function_source_complete", false,
            "source_completeness_scope", "current-owned metadata-flow coverage only, not whole original CFG, cache lifetime or vector-copy service equivalence; ABI/NoReturn/default-currentflow/override values are current annotations; native CALL fallthrough outside ownership is not repaired or treated as returning-callee proof",
            "caller_callee_CRT_copytable_literal_RAM_profile_or_runtime_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (selected.size() != entries.length) return evidence;
        boolean gapFree = true;
        for (Map.Entry<String,Function> item : selected.entrySet()) {
            Function f = item.getValue();
            AddressSet instructionBytes = new AddressSet();
            List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>(), frontiers = new ArrayList<>();
            Map<String,Object> record = row("entry", item.getKey(), "name", f.getName(), "stored_abi", storedAbi(f),
                "stored_no_return_annotation", f.hasNoReturn(), "body_ranges", ranges(f.getBody()),
                "body_owned_bytes", f.getBody().getNumAddresses(), "raw_body_range_hashes", rawRanges,
                "owned_instruction_hashes", instructionHashes, "native_CALL_fallthrough_outside_current_owned_body", frontiers);
            coverage.put(item.getKey(), record);
            int count = 0;
            String failure = null;
            try {
                for (AddressRange range : f.getBody().getAddressRanges()) {
                    long length = range.getLength();
                    require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned cache/copy raw extent");
                    byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                    rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                        "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
                }
                InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
                while (it.hasNext()) {
                    monitor.checkCancelled();
                    Instruction ins = it.next();
                    require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Cache/copy instruction exceeds current-owned body");
                    if (requirePlainFlow)
                        require(ins.getFlowOverride() == FlowOverride.NONE, "Vector bulk instruction has a flow override");
                    byte[] raw = ins.getBytes();
                    require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                        "Cache/copy instruction differs from original backing");
                    instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                    ++count;
                    instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                        "raw_sha256", sha(raw), "stored_flow_override", ins.getFlowOverride().toString(),
                        "current_flow_type", ins.getFlowType().toString(),
                        "native_default_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                        "all_raw_bytes_equal_original_backing", true));
                    if (ins.getLength() == 5 && raw[0] == (byte)0xe8) {
                        Address nativeNext = ins.getMaxAddress().addNoWrap(1);
                        if (!f.getBody().contains(nativeNext))
                            frontiers.add(row("owned_CALL_instruction", instruction(ins),
                                "original_x86_E8_potential_fallthrough", address(nativeNext),
                                "qualification", "exact native potential fallthrough outside current body; callee return/original continuation extent not inferred, no bytes exported or metadata changed"));
                    }
                }
            } catch (Exception error) {
                failure = error.toString();
            }
            AddressSet gaps = new AddressSet(f.getBody());
            gaps.delete(instructionBytes);
            boolean entryInstruction = getInstructionAt(f.getEntryPoint()) != null;
            boolean complete = failure == null && count > 0 && gaps.isEmpty() && entryInstruction;
            record.put("instruction_ranges", ranges(instructionBytes));
            record.put("instruction_bytes", instructionBytes.getNumAddresses());
            record.put("instruction_count", count);
            record.put("instruction_at_exact_entry", entryInstruction);
            record.put("non_instruction_body_ranges", ranges(gaps));
            record.put("owned_instruction_gap_free", complete);
            record.put("coverage_failure", failure);
            gapFree &= complete;
        }
        if (!gapFree) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        try {
            runScript("ExportMachineEvidence.java", arguments(selected.values()));
            for (Map.Entry<String,Function> item : selected.entrySet())
                require(completeMachine(item.getValue()), "Incomplete current-owned cache/copy machine " + item.getKey());
            Files.createDirectories(programOutput.resolve("decompiled"));
            DecompInterface decompiler = new DecompInterface();
            decompiler.toggleSyntaxTree(false);
            try {
                require(decompiler.openProgram(currentProgram), "Cannot open exact cache/copy decompiler");
                for (Map.Entry<String,Function> item : selected.entrySet()) {
                    Function f = item.getValue();
                    Path c = programOutput.resolve("decompiled").resolve(item.getKey() + ".c");
                    Files.deleteIfExists(c);
                    DecompileResults result = decompiler.decompileFunction(f, 180, monitor);
                    require(result.decompileCompleted() && result.getDecompiledFunction() != null,
                        "Full cache/copy C decompile failed at " + item.getKey() + ": " + result.getErrorMessage());
                    String text = result.getDecompiledFunction().getC();
                    require(text != null && !text.isBlank(), "Empty cache/copy C at " + item.getKey());
                    Files.writeString(c, text);
                    Path machine = programOutput.resolve("machine").resolve(item.getKey() + ".jsonl");
                    Map<String,Object> owned = coverage.get(item.getKey());
                    sources.add(row("entry", item.getKey(), "name", f.getName(),
                        "body_ranges", ranges(f.getBody()), "body_owned_bytes", f.getBody().getNumAddresses(),
                        "instruction_ranges", owned.get("instruction_ranges"), "instruction_bytes", owned.get("instruction_bytes"),
                        "non_instruction_body_ranges", owned.get("non_instruction_body_ranges"),
                        "instruction_count", owned.get("instruction_count"),
                        "source", c.toString(), "source_bytes", Files.size(c), "source_sha256", sha(Files.readAllBytes(c)),
                        "decompile", row("function", item.getKey(), "success", true, "error", result.getErrorMessage()),
                        "machine", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine)),
                        "full_source_success", true, "syntax_tree", false, "source_truncation", false,
                        "stored_abi", storedAbi(f),
                        "source_revision", "fresh direct exact-function C-only/current-owned-machine export; current owned body coverage only, not complete original CFG or delegated services"));
                }
            } finally { decompiler.dispose(); }
        } catch (Exception error) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: " + error);
            return evidence;
        }
        evidence.put("function_source_complete", sources.size() == entries.length);
        return evidence;
    }
    private Map<String,Object> spriteArenaLifetimeSource() throws Exception {
        String[] entries = {"1004c450", "1004c2f0"};
        Map<String,Function> selected = new LinkedHashMap<>();
        Map<String,Map<String,Object>> coverage = new LinkedHashMap<>();
        List<Object> definitions = new ArrayList<>();
        for (String entry : entries) {
            Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
            boolean present = f != null && !f.isExternal();
            definitions.add(row("requested_entry", entry, "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false));
            if (present) selected.put(entry, f);
        }
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Arrays.asList(entries),
            "existing_function_definitions", definitions, "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "current-owned metadata-flow coverage only, not whole original CFG; ABI/NoReturn/default-currentflow/override values are current annotations; native CALL fallthrough outside ownership is not repaired or treated as returning-callee proof",
            "caller_cache_shutdown_allocator_free_CRT_provider_literal_RAM_profile_or_runtime_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (selected.size() != entries.length) return evidence;
        boolean gapFree = true;
        for (Map.Entry<String,Function> item : selected.entrySet()) {
            Function f = item.getValue();
            AddressSet instructionBytes = new AddressSet();
            List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>(), frontiers = new ArrayList<>();
            Map<String,Object> record = row("entry", item.getKey(), "name", f.getName(), "stored_abi", storedAbi(f),
                "stored_no_return_annotation", f.hasNoReturn(), "body_ranges", ranges(f.getBody()),
                "body_owned_bytes", f.getBody().getNumAddresses(), "raw_body_range_hashes", rawRanges,
                "owned_instruction_hashes", instructionHashes, "native_CALL_fallthrough_outside_current_owned_body", frontiers);
            coverage.put(item.getKey(), record);
            int count = 0;
            String failure = null;
            try {
                for (AddressRange range : f.getBody().getAddressRanges()) {
                    long length = range.getLength();
                    require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned arena lifetime raw extent");
                    byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                    rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                        "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
                }
                InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
                while (it.hasNext()) {
                    monitor.checkCancelled();
                    Instruction ins = it.next();
                    require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Arena lifetime instruction exceeds current-owned body");
                    byte[] raw = ins.getBytes();
                    require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                        "Arena lifetime instruction differs from original backing");
                    instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                    ++count;
                    instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                        "raw_sha256", sha(raw), "stored_flow_override", ins.getFlowOverride().toString(),
                        "current_flow_type", ins.getFlowType().toString(),
                        "native_default_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                        "all_raw_bytes_equal_original_backing", true));
                    if (ins.getLength() == 5 && raw[0] == (byte)0xe8) {
                        Address nativeNext = ins.getMaxAddress().addNoWrap(1);
                        if (!f.getBody().contains(nativeNext))
                            frontiers.add(row("owned_CALL_instruction", instruction(ins),
                                "original_x86_E8_potential_fallthrough", address(nativeNext),
                                "qualification", "exact native potential fallthrough outside current body; callee return/original continuation extent not inferred, no bytes exported or metadata changed"));
                    }
                }
            } catch (Exception error) {
                failure = error.toString();
            }
            AddressSet gaps = new AddressSet(f.getBody());
            gaps.delete(instructionBytes);
            boolean complete = failure == null && count > 0 && gaps.isEmpty() && getInstructionAt(f.getEntryPoint()) != null;
            record.put("instruction_ranges", ranges(instructionBytes));
            record.put("instruction_bytes", instructionBytes.getNumAddresses());
            record.put("instruction_count", count);
            record.put("non_instruction_body_ranges", ranges(gaps));
            record.put("owned_instruction_gap_free", complete);
            record.put("coverage_failure", failure);
            gapFree &= complete;
        }
        if (!gapFree) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        runScript("ExportMachineEvidence.java", arguments(selected.values()));
        for (Map.Entry<String,Function> item : selected.entrySet())
            require(completeMachine(item.getValue()), "Incomplete current-owned arena lifetime machine " + item.getKey());
        List<Object> sources = export(selected.values());
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(selected.get((String)source.get("entry"))));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only, not complete original CFG");
        }
        evidence.put("functions", sources);
        evidence.put("function_source_complete", sources.size() == entries.length);
        return evidence;
    }
    private Map<String,Object> spriteResourceRetirementLeafSource() throws Exception {
        String entry = "1006e0c0";
        Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
        boolean present = f != null && !f.isExternal();
        Map<String,Object> coverage = new LinkedHashMap<>();
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Collections.singletonList(entry),
            "existing_function_definitions", Collections.singletonList(row("requested_entry", entry,
                "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false)),
            "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "current-owned metadata-flow coverage only, not whole original CFG; ABI/NoReturn/default-currentflow/override values are current annotations, no noop/successful callback/CRT-free/refcount/native-owner/default semantics inferred",
            "callee_caller_data_literal_RAM_profile_or_provider_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (!present) return evidence;
        AddressSet instructionBytes = new AddressSet();
        List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>();
        coverage.putAll(row("entry", entry, "name", f.getName(), "stored_abi", storedAbi(f),
            "stored_no_return_annotation", f.hasNoReturn(), "body_ranges", ranges(f.getBody()),
            "body_owned_bytes", f.getBody().getNumAddresses(), "raw_body_range_hashes", rawRanges,
            "owned_instruction_hashes", instructionHashes));
        int count = 0;
        String failure = null;
        try {
            for (AddressRange range : f.getBody().getAddressRanges()) {
                long length = range.getLength();
                require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned retirement-leaf raw extent");
                byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                    "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
            }
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                monitor.checkCancelled();
                Instruction ins = it.next();
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Retirement-leaf instruction exceeds current-owned body");
                byte[] raw = ins.getBytes();
                require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                    "Retirement-leaf instruction differs from original backing");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                ++count;
                instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                    "raw_sha256", sha(raw), "stored_flow_override", ins.getFlowOverride().toString(),
                    "current_flow_type", ins.getFlowType().toString(),
                    "native_default_flow_type", ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                    "all_raw_bytes_equal_original_backing", true));
            }
        } catch (Exception error) {
            failure = error.toString();
        }
        AddressSet gaps = new AddressSet(f.getBody());
        gaps.delete(instructionBytes);
        boolean complete = failure == null && count > 0 && gaps.isEmpty() && getInstructionAt(f.getEntryPoint()) != null;
        coverage.put("instruction_ranges", ranges(instructionBytes));
        coverage.put("instruction_bytes", instructionBytes.getNumAddresses());
        coverage.put("instruction_count", count);
        coverage.put("non_instruction_body_ranges", ranges(gaps));
        coverage.put("owned_instruction_gap_free", complete);
        coverage.put("coverage_failure", failure);
        if (!complete) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        Set<Function> selected = Collections.singleton(f);
        runScript("ExportMachineEvidence.java", arguments(selected));
        require(completeMachine(f), "Incomplete current-owned retirement-leaf machine");
        List<Object> sources = export(selected);
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(f));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        evidence.put("functions", sources);
        evidence.put("function_source_complete", sources.size() == 1);
        return evidence;
    }
    private Map<String,Object> spriteResourceRetirementSource() throws Exception {
        String entry = "1006e0d0";
        Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
        boolean present = f != null && !f.isExternal();
        Map<String,Object> coverage = new LinkedHashMap<>();
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Collections.singletonList(entry),
            "existing_function_definitions", Collections.singletonList(row("requested_entry", entry,
                "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false)),
            "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "current-owned metadata-flow coverage only, not whole original CFG; ABI/NoReturn/override values are current annotations, no resource-referencecount/arena/pixel/publication/retirement/default semantics inferred",
            "callee_caller_data_literal_RAM_profile_or_provider_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (!present) return evidence;
        AddressSet instructionBytes = new AddressSet();
        List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>();
        coverage.putAll(row("entry", entry, "name", f.getName(), "stored_abi", storedAbi(f),
            "stored_no_return_annotation", f.hasNoReturn(), "body_ranges", ranges(f.getBody()),
            "body_owned_bytes", f.getBody().getNumAddresses(), "raw_body_range_hashes", rawRanges,
            "owned_instruction_hashes", instructionHashes));
        int count = 0;
        String failure = null;
        try {
            for (AddressRange range : f.getBody().getAddressRanges()) {
                long length = range.getLength();
                require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned retirement raw extent");
                byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                    "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
            }
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                monitor.checkCancelled();
                Instruction ins = it.next();
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Retirement instruction exceeds current-owned body");
                byte[] raw = ins.getBytes();
                require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                    "Retirement instruction differs from original backing");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                ++count;
                instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                    "raw_sha256", sha(raw), "stored_flow_override", ins.getFlowOverride().toString(),
                    "all_raw_bytes_equal_original_backing", true));
            }
        } catch (Exception error) {
            failure = error.toString();
        }
        AddressSet gaps = new AddressSet(f.getBody());
        gaps.delete(instructionBytes);
        boolean complete = failure == null && count > 0 && gaps.isEmpty() && getInstructionAt(f.getEntryPoint()) != null;
        coverage.put("instruction_ranges", ranges(instructionBytes));
        coverage.put("instruction_bytes", instructionBytes.getNumAddresses());
        coverage.put("instruction_count", count);
        coverage.put("non_instruction_body_ranges", ranges(gaps));
        coverage.put("owned_instruction_gap_free", complete);
        coverage.put("coverage_failure", failure);
        if (!complete) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        Set<Function> selected = Collections.singleton(f);
        runScript("ExportMachineEvidence.java", arguments(selected));
        require(completeMachine(f), "Incomplete current-owned retirement machine");
        List<Object> sources = export(selected);
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(f));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        evidence.put("functions", sources);
        evidence.put("function_source_complete", sources.size() == 1);
        return evidence;
    }
    private Map<String,Object> spriteDdsBoundarySource() throws Exception {
        String[] fullEntries = {"10153da5"};
        String[] retainedEntries = {"1002ac30", "1009332e", "10032bc0"};
        String[] allEntries = {"10153da5", "1002ac30", "1009332e", "10032bc0"};
        Map<String,Function> selected = new LinkedHashMap<>();
        Map<String,Map<String,Object>> coverage = new LinkedHashMap<>();
        List<Object> definitions = new ArrayList<>();
        for (String entry : allEntries) {
            Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
            boolean present = f != null && !f.isExternal();
            definitions.add(row("requested_entry", entry, "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false));
            if (present) selected.put(entry, f);
        }
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Arrays.asList(fullEntries),
            "explicit_machine_only_retained_C_entries", Arrays.asList(retainedEntries),
            "existing_function_definitions", definitions, "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "current-owned bodies only; prior C success is not current CFG/ABI proof, stored ABI/thunk/name are current annotations, static imports are not live provider resolution",
            "selected_owned_operand_and_flow_evidence", "complete selected-function machine records only; no caller, external/IAT implementation or forwarding-target traversal",
            "new_callee_caller_vector_copytable_format_literal_or_RAM_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (selected.size() != allEntries.length) return evidence;
        boolean gapFree = true;
        for (Map.Entry<String,Function> item : selected.entrySet()) {
            Function f = item.getValue();
            AddressSet instructionBytes = new AddressSet();
            List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>();
            Map<String,Object> record = row("entry", item.getKey(), "name", f.getName(), "stored_abi", storedAbi(f),
                "existing_is_thunk", f.isThunk(), "body_ranges", ranges(f.getBody()),
                "body_owned_bytes", f.getBody().getNumAddresses(), "raw_body_range_hashes", rawRanges,
                "owned_instruction_hashes", instructionHashes);
            coverage.put(item.getKey(), record);
            int count = 0;
            String failure = null;
            try {
                for (AddressRange range : f.getBody().getAddressRanges()) {
                    long length = range.getLength();
                    require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned DDS boundary raw extent");
                    byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                    rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                        "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
                }
                InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
                while (it.hasNext()) {
                    monitor.checkCancelled();
                    Instruction ins = it.next();
                    require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "DDS boundary instruction exceeds current-owned body");
                    byte[] raw = ins.getBytes();
                    require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                        "DDS boundary instruction differs from original backing");
                    instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                    ++count;
                    instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                        "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
                }
            } catch (Exception error) {
                failure = error.toString();
            }
            AddressSet gaps = new AddressSet(f.getBody());
            gaps.delete(instructionBytes);
            boolean complete = failure == null && count > 0 && gaps.isEmpty() && getInstructionAt(f.getEntryPoint()) != null;
            record.put("instruction_ranges", ranges(instructionBytes));
            record.put("instruction_bytes", instructionBytes.getNumAddresses());
            record.put("instruction_count", count);
            record.put("non_instruction_body_ranges", ranges(gaps));
            record.put("owned_instruction_gap_free", complete);
            record.put("coverage_failure", failure);
            gapFree &= complete;
        }
        if (!gapFree) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll"), indexPath = sourceRoot.resolve("decompilation-index.jsonl");
        Map<String,JsonObject> previous = new LinkedHashMap<>();
        Set<String> retainedSet = new LinkedHashSet<>(Arrays.asList(retainedEntries));
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject record = JsonParser.parseString(line).getAsJsonObject();
                String entry = record.get("address").getAsString();
                if (retainedSet.contains(entry))
                    require(previous.put(entry, record) == null, "Ambiguous retained DDS boundary C index");
            }
        }
        List<Object> retained = new ArrayList<>();
        for (String entry : retainedEntries) {
            JsonObject index = previous.get(entry);
            Path c = sourceRoot.resolve("decompiled/" + entry + ".c");
            require(index != null && index.get("success").getAsBoolean() &&
                index.get("file").getAsString().equals("decompiled/" + entry + ".c") &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful exact retained DDS boundary C " + entry);
            Map<String,Object> record = coverage.get(entry);
            record.put("retained_source", c.toString());
            record.put("retained_source_bytes", Files.size(c));
            record.put("retained_source_sha256", sha(Files.readAllBytes(c)));
            record.put("retained_source_index_entry", index);
            record.put("source_revision", "retained prior successful export; not re-decompiled against current analysis metadata");
            record.put("new_decompilation", false);
            record.put("retained_success_is_current_CFG_or_ABI_proof", false);
            retained.add(record);
        }
        runScript("ExportMachineEvidence.java", arguments(selected.values()));
        for (Map.Entry<String,Function> item : selected.entrySet()) {
            require(completeMachine(item.getValue()), "Incomplete current-owned DDS boundary machine " + item.getKey());
            Path machine = programOutput.resolve("machine/" + item.getKey() + ".jsonl");
            coverage.get(item.getKey()).put("machine", machine.toString());
            coverage.get(item.getKey()).put("machine_sha256", sha(Files.readAllBytes(machine)));
        }
        List<Object> sources = export(Collections.singleton(selected.get(fullEntries[0])));
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(selected.get((String)source.get("entry"))));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        evidence.put("functions", sources);
        evidence.put("retained_sources_with_current_owned_machine", retained);
        evidence.put("function_source_complete", sources.size() == fullEntries.length && retained.size() == retainedEntries.length);
        return evidence;
    }
    private Map<String,Object> spriteResourceBackendSource() throws Exception {
        String[] fullEntries = {"100149c0", "100780a0"};
        String[] retainedEntries = {"10153950", "10153a10", "10153db6", "10158500"};
        String[] allEntries = {"100149c0", "100780a0", "10153950", "10153a10", "10153db6", "10158500"};
        Map<String,Function> selected = new LinkedHashMap<>();
        Map<String,Map<String,Object>> coverage = new LinkedHashMap<>();
        List<Object> definitions = new ArrayList<>();
        for (String entry : allEntries) {
            Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
            boolean present = f != null && !f.isExternal();
            definitions.add(row("requested_entry", entry, "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false));
            if (present) selected.put(entry, f);
        }
        Map<String,Object> evidence = row("explicit_full_C_and_machine_entries", Arrays.asList(fullEntries),
            "explicit_machine_only_retained_C_entries", Arrays.asList(retainedEntries),
            "existing_function_definitions", definitions, "current_owned_coverage", coverage, "function_source_complete", false,
            "source_completeness_scope", "current-owned bodies only; prior C success is not current CFG/ABI proof, stored ABI is current annotation, no resource dimensions/count/pixel/publication/lifetime/default or library meaning inferred",
            "loader_finalizer_or_callsite_exports", false, "new_data_literal_or_RAM_profile_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false,
            "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
        if (selected.size() != allEntries.length) return evidence;
        boolean gapFree = true;
        for (Map.Entry<String,Function> item : selected.entrySet()) {
            Function f = item.getValue();
            AddressSet instructionBytes = new AddressSet();
            List<Object> rawRanges = new ArrayList<>(), instructionHashes = new ArrayList<>();
            Map<String,Object> record = row("entry", item.getKey(), "name", f.getName(), "stored_abi", storedAbi(f),
                "body_ranges", ranges(f.getBody()), "body_owned_bytes", f.getBody().getNumAddresses(),
                "raw_body_range_hashes", rawRanges, "owned_instruction_hashes", instructionHashes);
            coverage.put(item.getKey(), record);
            int count = 0;
            String failure = null;
            try {
                for (AddressRange range : f.getBody().getAddressRanges()) {
                    long length = range.getLength();
                    require(length > 0 && length <= Integer.MAX_VALUE, "Invalid current-owned backend raw extent");
                    byte[] raw = originalBackedBytes(range.getMinAddress().getOffset(), (int)length);
                    rawRanges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress()),
                        "bytes", length, "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
                }
                InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
                while (it.hasNext()) {
                    monitor.checkCancelled();
                    Instruction ins = it.next();
                    require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Backend instruction exceeds current-owned body");
                    byte[] raw = ins.getBytes();
                    require(Arrays.equals(raw, originalBackedBytes(ins.getAddress().getOffset(), ins.getLength())),
                        "Backend instruction differs from original backing");
                    instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
                    ++count;
                    instructionHashes.add(row("address", address(ins.getAddress()), "length", ins.getLength(),
                        "raw_sha256", sha(raw), "all_raw_bytes_equal_original_backing", true));
                }
            } catch (Exception error) {
                failure = error.toString();
            }
            AddressSet gaps = new AddressSet(f.getBody());
            gaps.delete(instructionBytes);
            boolean complete = failure == null && count > 0 && gaps.isEmpty() && getInstructionAt(f.getEntryPoint()) != null;
            record.put("instruction_ranges", ranges(instructionBytes));
            record.put("instruction_bytes", instructionBytes.getNumAddresses());
            record.put("instruction_count", count);
            record.put("non_instruction_body_ranges", ranges(gaps));
            record.put("owned_instruction_gap_free", complete);
            record.put("coverage_failure", failure);
            gapFree &= complete;
        }
        if (!gapFree) {
            evidence.put("failure", "PARTIAL_FAIL_CLOSED: current-owned instruction gap, missing entry instruction or original-byte guard failure");
            return evidence;
        }
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll"), indexPath = sourceRoot.resolve("decompilation-index.jsonl");
        Map<String,JsonObject> previous = new LinkedHashMap<>();
        Set<String> retainedSet = new LinkedHashSet<>(Arrays.asList(retainedEntries));
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject record = JsonParser.parseString(line).getAsJsonObject();
                String entry = record.get("address").getAsString();
                if (retainedSet.contains(entry))
                    require(previous.put(entry, record) == null, "Ambiguous retained backend C index");
            }
        }
        List<Object> retained = new ArrayList<>();
        for (String entry : retainedEntries) {
            JsonObject index = previous.get(entry);
            Path c = sourceRoot.resolve("decompiled/" + entry + ".c");
            require(index != null && index.get("success").getAsBoolean() &&
                index.get("file").getAsString().equals("decompiled/" + entry + ".c") &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful exact retained backend C " + entry);
            Map<String,Object> record = coverage.get(entry);
            record.put("retained_source", c.toString());
            record.put("retained_source_bytes", Files.size(c));
            record.put("retained_source_sha256", sha(Files.readAllBytes(c)));
            record.put("retained_source_index_entry", index);
            record.put("source_revision", "retained prior successful export; not re-decompiled against current analysis metadata");
            record.put("new_decompilation", false);
            record.put("retained_success_is_current_CFG_or_ABI_proof", false);
            retained.add(record);
        }
        runScript("ExportMachineEvidence.java", arguments(selected.values()));
        for (Map.Entry<String,Function> item : selected.entrySet()) {
            require(completeMachine(item.getValue()), "Incomplete current-owned backend machine " + item.getKey());
            Path machine = programOutput.resolve("machine/" + item.getKey() + ".jsonl");
            coverage.get(item.getKey()).put("machine", machine.toString());
            coverage.get(item.getKey()).put("machine_sha256", sha(Files.readAllBytes(machine)));
        }
        List<Function> full = Arrays.asList(selected.get(fullEntries[0]), selected.get(fullEntries[1]));
        List<Object> sources = export(full);
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(selected.get((String)source.get("entry"))));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        evidence.put("functions", sources);
        evidence.put("retained_sources_with_current_owned_machine", retained);
        evidence.put("function_source_complete", sources.size() == fullEntries.length && retained.size() == retainedEntries.length);
        return evidence;
    }
    private Map<String,Object> spriteResourceOwnerSource() throws Exception {
        String[] entries = {"1006ded0", "1006de50"};
        Function[] functions = new Function[entries.length];
        List<Object> definitions = new ArrayList<>();
        boolean present = true;
        for (int i = 0; i < entries.length; ++i) {
            Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entries[i], 16)));
            boolean internal = f != null && !f.isExternal();
            functions[i] = internal ? f : null;
            present &= internal;
            definitions.add(row("requested_entry", entries[i], "status", internal ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false));
        }
        if (!present) return row("existing_function_definitions", definitions, "function_source_complete", false);
        Function owner = functions[0], producer = functions[1];
        List<Object> calls = new ArrayList<>();
        AddressSet instructionBytes = new AddressSet();
        InstructionIterator it = currentProgram.getListing().getInstructions(owner.getBody(), true);
        int count = 0;
        while (it.hasNext()) {
            monitor.checkCancelled();
            Instruction ins = it.next();
            require(owner.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Sprite owner instruction exceeds owned body");
            instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            ++count;
            byte[] raw = ins.getBytes();
            if (ins.getLength() != 5 || raw[0] != (byte)0xe8) continue;
            long at = ins.getAddress().getOffset();
            long target = (at + 5 + ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).getInt(1)) & 0xffffffffL;
            if (target != producer.getEntryPoint().getOffset()) continue;
            require(Arrays.equals(raw, originalBackedBytes(at, 5)), "Sprite owner CALL differs from original backing");
            directCall(at, hex(raw), target);
            calls.add(row("instruction", instruction(ins), "native_opcode", "E8_REL32", "instruction_width_bytes", 5,
                "actual_target", address(producer.getEntryPoint()), "raw_sha256", sha(raw),
                "all_raw_bytes_equal_original_backing", true, "readsite_discovered_from_existing_owned_listing", true));
        }
        require(count > 0 && !calls.isEmpty(), "Missing actual owned direct sprite owner-to-producer CALL");
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll");
        Path indexPath = sourceRoot.resolve("decompilation-index.jsonl"), c = sourceRoot.resolve("decompiled/1006ded0.c");
        JsonObject previous = null;
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject item = JsonParser.parseString(line).getAsJsonObject();
                if (!item.get("address").getAsString().equals(entries[0])) continue;
                require(previous == null, "Ambiguous retained sprite owner source index");
                previous = item;
            }
        }
        require(previous != null && previous.get("success").getAsBoolean() &&
            previous.get("file").getAsString().equals("decompiled/1006ded0.c") &&
            Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful exact retained sprite owner C");
        runScript("ExportMachineEvidence.java", arguments(Arrays.asList(owner, producer)));
        require(completeMachine(owner), "Incomplete current-owned sprite owner machine");
        List<Object> sources = export(Collections.singleton(producer));
        for (Object item : sources) {
            Map<String,Object> source = (Map<String,Object>)item;
            source.put("stored_abi", storedAbi(producer));
            source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        Path machine = programOutput.resolve("machine/1006ded0.jsonl");
        Map<String,Object> retained = row("entry", entries[0], "name", owner.getName(), "stored_abi", storedAbi(owner),
            "body_ranges", ranges(owner.getBody()), "body_owned_bytes", owner.getBody().getNumAddresses(),
            "instruction_ranges", ranges(instructionBytes), "instruction_bytes", instructionBytes.getNumAddresses(),
            "non_instruction_body_ranges", ranges(owner.getBody().subtract(instructionBytes)), "instruction_count", count,
            "machine", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine)),
            "retained_source", c.toString(), "retained_source_bytes", Files.size(c),
            "retained_source_sha256", sha(Files.readAllBytes(c)), "retained_source_index_entry", previous,
            "source_revision", "retained prior successful export; not re-decompiled against current analysis metadata",
            "new_decompilation", false, "retained_success_is_current_CFG_or_ABI_proof", false);
        return row("existing_function_definitions", definitions, "explicit_full_C_and_machine_entries", Collections.singletonList(entries[1]),
            "explicit_machine_only_retained_C_entries", Collections.singletonList(entries[0]),
            "functions", sources, "retained_sources_with_current_owned_machine", Collections.singletonList(retained),
            "actual_owned_direct_CALL_proofs", calls, "function_source_complete", sources.size() == 1,
            "source_completeness_scope", "current-owned bodies only; retained C success is prior provenance, stored ABI is current annotation, no original CFG/descriptor dimensions/count/pixel publication/lifetime defaults inferred",
            "new_data_literal_or_RAM_profile_exports", false, "program_metadata_changes", false,
            "new_functions_or_instructions", false, "automatic_call_graph_expansion", false, "original_or_provider_execution", false);
    }
    private Map<String,Object> clockInputWaitThunk() throws Exception {
        String entry = "1017398c";
        Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
        boolean present = f != null && !f.isExternal();
        List<Object> sources = new ArrayList<>();
        Map<String,Object> metadata = null;
        if (present) {
            Function linked = f.isThunk() ? f.getThunkedFunction(false) : null;
            metadata = row("existing_is_thunk", f.isThunk(), "stored_abi", storedAbi(f),
                "stored_abi_qualification", "current annotation only; native/provider ABI not independently inferred",
                "direct_linked_function_metadata", linked == null ? null : row(
                    "entry", address(linked.getEntryPoint()), "is_external", linked.isExternal(),
                    "existing_symbol_name", linked.getSymbol().getName(true),
                    "existing_symbol_source", linked.getSymbol().getSource().toString()),
                "linked_function_lookup_recursive", false, "linked_body_or_IAT_implementation_exported", false,
                "provider_ordinal_to_named_API_binding_proved", false,
                "import_name_qualification", "stored import/thunk metadata only; ordinal-to-named-API identity remains INFERENCE pending authenticated binding");
            Set<Function> selected = Collections.singleton(f);
            runScript("ExportMachineEvidence.java", arguments(selected));
            sources = export(selected);
            for (Object item : sources) {
                Map<String,Object> source = (Map<String,Object>)item;
                source.put("stored_abi", storedAbi(f));
                source.put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
            }
        }
        return row("explicit_full_C_and_machine_entries", Collections.singletonList(entry),
            "existing_function_definitions", Collections.singletonList(row("requested_entry", entry,
                "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "containing_function_substituted", false)),
            "functions", sources, "function_source_complete", present && sources.size() == 1,
            "existing_thunk_and_import_metadata", metadata,
            "instruction_transfer_evidence", "full current-owned machine records include actual instruction extents/bytes/flows/references; no external target traversal or guessed end",
            "source_completeness_scope", "exact existing current-owned C/machine coverage only; no original CFG/provider ABI/ordinal-to-name binding asserted",
            "guessed_body_width_or_end", false, "callee_IAT_RAM_profile_default_or_runtime_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false, "original_or_provider_execution", false);
    }
    private Map<String,Object> actorTextDelimiter() throws Exception {
        long[] sites = {0x10037080L, 0x100370b2L};
        String[] opcodes = {"668b0d3cdc1810", "668b153cdc1810"};
        List<Object> readsites = new ArrayList<>();
        for (int i = 0; i < sites.length; ++i) {
            Instruction ins = getInstructionAt(toAddr(sites[i]));
            require(ins != null && ins.getLength() == 7 && hex(ins.getBytes()).equals(opcodes[i]),
                "Exact existing seven-byte WORD-load readsite differs");
            require(Arrays.equals(ins.getBytes(), originalBackedBytes(sites[i], 7)),
                "Delimiter readsite differs from original backing");
            readsites.add(row("instruction", instruction(ins), "original_opcode_hex", opcodes[i],
                "read_source_address", "1018dc3c", "native_read_width_bytes", 2,
                "width_proof", "guarded x86-32 original 66 8b absolute-address WORD load",
                "all_readsite_bytes_equal_original_backing", true));
        }
        return row("delimiter_original_source", originalSourceSpan(0x1018dc3cL, 2), "existing_WORD_readsites", readsites,
            "meaning_ownership_state_or_runtime_value_inferred", false, "adjacent_bytes_or_stores_exported", false,
            "C_or_function_machine_exports", false, "NUL_traversal_or_callee_expansion", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false, "original_or_provider_execution", false);
    }
    private Map<String,Object> actorTextRegions() throws Exception {
        String[] entries = {"10037030", "10036fc0"};
        Set<Function> selected = new LinkedHashSet<>();
        List<Object> definitions = new ArrayList<>(), sources = new ArrayList<>();
        for (String entry : entries) {
            Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
            boolean present = f != null && !f.isExternal();
            definitions.add(row("requested_entry", entry, "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "qualification", "exact existing function lookup only; no containing-function substitute or ABI/library/ownership inferred"));
            if (present) selected.add(f);
        }
        if (!selected.isEmpty()) {
            runScript("ExportMachineEvidence.java", arguments(selected));
            sources = export(selected);
            for (Object item : sources)
                ((Map<String,Object>)item).put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        return row("explicit_full_C_and_machine_entries", Arrays.asList(entries),
            "existing_function_definitions", definitions, "functions", sources,
            "function_source_complete", selected.size() == entries.length && sources.size() == entries.length,
            "source_completeness_scope", "full C/machine success covers exact existing current owned bodies, not complete original CFG/ABI; no text-region identity/extent/ownership/publication/library/UI/default meaning inferred",
            "new_data_literal_or_EH_exports", false, "callee_exports", false, "original_or_provider_execution", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> clockInputWaitLeaves() throws Exception {
        String[] entries = {"101500d0", "101504f0"};
        Set<Function> selected = new LinkedHashSet<>();
        List<Object> definitions = new ArrayList<>(), sources = new ArrayList<>();
        for (String entry : entries) {
            Function f = getFunctionAt(toAddr(Long.parseUnsignedLong(entry, 16)));
            boolean present = f != null && !f.isExternal();
            definitions.add(row("requested_entry", entry, "status", present ? "EXISTING_INTERNAL_FUNCTION_AT_ENTRY" : "ABSENCE",
                "function_created", false, "qualification", "exact existing function lookup only; no containing-function substitute or ABI/library/units inferred"));
            if (present) selected.add(f);
        }
        if (!selected.isEmpty()) {
            runScript("ExportMachineEvidence.java", arguments(selected));
            sources = export(selected);
            for (Object item : sources)
                ((Map<String,Object>)item).put("source_revision", "fresh C-only/current-owned-machine export; current owned body coverage only");
        }
        return row("explicit_full_C_and_machine_entries", Arrays.asList(entries),
            "existing_function_definitions", definitions, "functions", sources,
            "function_source_complete", selected.size() == entries.length && sources.size() == entries.length,
            "source_completeness_scope", "full C/machine success covers exact existing current owned bodies, not complete original CFG/ABI; no units/library/state/disposal meaning inferred",
            "new_raw_literal_exports", false, "callee_or_disposal_exports", false,
            "program_metadata_changes", false, "new_functions_or_instructions", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> actorConcreteServices() throws Exception {
        String[] entries = {"10037200", "10078780", "10033630"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        require(selected.size() == 3, "Exact actor service source set differs");
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> sources = export(selected);
        Instruction call = directCall(0x100d46a9L, "e8404e0800", 0x101594eeL);
        Instruction suffix = getInstructionAt(toAddr(0x100d46b8L));
        require(suffix != null && hex(suffix.getBytes()).equals("8b4e10"), "Actor service cleanup context suffix differs");
        List<Object> ownership = new ArrayList<>(), handlers = new ArrayList<>();
        for (long at = 0x100d46aeL; at <= 0x100d46b7L; ++at) {
            Function owner = getFunctionContaining(toAddr(at));
            ownership.add(row("address", address(toAddr(at)), "current_function_entry",
                owner == null ? null : address(owner.getEntryPoint())));
        }
        for (long at : new long[]{0x1017a694L, 0x1017db87L}) {
            Address lookup = toAddr(at);
            Function atFunction = getFunctionAt(lookup), containingFunction = getFunctionContaining(lookup);
            Instruction ins = getInstructionAt(lookup);
            if (ins == null) ins = currentProgram.getListing().getInstructionContaining(lookup);
            Function owner = ins == null ? null : getFunctionContaining(ins.getAddress());
            handlers.add(row("lookup_address", address(lookup),
                "function_at", atFunction == null ? null : row("entry", address(atFunction.getEntryPoint()), "body_ranges", ranges(atFunction.getBody())),
                "function_containing", containingFunction == null ? null :
                    row("entry", address(containingFunction.getEntryPoint()), "body_ranges", ranges(containingFunction.getBody())),
                "instruction_status", ins == null ? "ABSENCE" : "EXISTING_INSTRUCTION",
                "instruction_lookup_relationship", ins == null ? null : ins.getMinAddress().equals(lookup) ? "at" : "containing",
                "instruction_owner_entry", owner == null ? null : address(owner.getEntryPoint()),
                "instruction", ins == null ? null : instruction(ins),
                "prototype_flow_type", ins == null ? null : ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                "raw_existing_instruction_extent", ins == null ? null :
                    boundedSourceSpan(ins.getMinAddress().getOffset(), ins.getMaxAddress().getOffset()),
                "qualification", "single existing instruction/ownership only; no handler end, ABI, function or float EH record inferred"));
        }
        Path contract = Paths.get("analysis/ghidra/native-actor-source/source-closure-contract.json");
        return row("authorized_contract", contract.toString(), "authorized_contract_sha256", sha(Files.readAllBytes(contract)),
            "contract_selector", "concrete_implementation_next_slice.post_leaf_current_genuine_source_waits",
            "explicit_full_C_and_machine_entries", Arrays.asList(entries), "functions", sources,
            "normal_raw_context", boundedSourceSpan(0x100d46a9L, 0x100d46baL), "normal_raw_context_bytes", 18,
            "original_context_call", instruction(call), "existing_context_suffix", instruction(suffix),
            "reported_gap_start", "100d46ae", "reported_gap_end_inclusive", "100d46b7", "reported_gap_bytes", 10,
            "current_gap_ownership_by_byte", ownership, "handler_current_instruction_first_probes", handlers,
            "source_completeness_scope", "fresh C-only/current-owned machine success, not full original gap CFG or ABI; actual service behavior/response/UI choices are not executed or replaced",
            "program_metadata_changes", false, "new_functions_or_instructions", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> actorConcreteLeaf() throws Exception {
        String[] entries = {"10162f15", "10092eb0", "10092c10", "10086af0", "100d4690"};
        String[] machineOnly = {"100387e0", "100387a0", "1001a620", "1003ce00"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        require(selected.size() == 5, "Exact actor leaf source set differs");
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> sources = export(selected), retained = new ArrayList<>();
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll");
        Path indexPath = sourceRoot.resolve("decompilation-index.jsonl");
        Map<String,JsonObject> sourceIndex = new LinkedHashMap<>();
        Set<String> retainedEntries = new LinkedHashSet<>(Arrays.asList(machineOnly));
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject item = JsonParser.parseString(line).getAsJsonObject();
                String entry = item.get("address").getAsString();
                if (retainedEntries.contains(entry))
                    require(sourceIndex.put(entry, item) == null, "Ambiguous retained actor leaf C index");
            }
        }
        for (String entry : machineOnly) {
            Function f = function(Long.parseUnsignedLong(entry, 16), true);
            Path machine = programOutput.resolve("machine").resolve(entry + ".jsonl");
            boolean completeBefore = completeMachine(f, machine);
            if (!completeBefore) runScript("ExportMachineEvidence.java", arguments(Collections.singleton(f)));
            require(completeMachine(f, machine), "Incomplete actor leaf machine companion " + entry);
            JsonObject previous = sourceIndex.get(entry);
            Path c = sourceRoot.resolve("decompiled").resolve(entry + ".c");
            require(previous != null && previous.get("success").getAsBoolean() &&
                previous.get("file").getAsString().equals("decompiled/" + entry + ".c") &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful retained actor leaf C " + entry);
            AddressSet instructionBytes = new AddressSet();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            int count = 0;
            while (it.hasNext()) {
                Instruction ins = it.next(); ++count;
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Actor leaf instruction exceeds body");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            }
            require(count > 0, "Actor leaf retained body lacks instructions");
            retained.add(row("entry", entry, "body_ranges", ranges(f.getBody()),
                "body_owned_bytes", f.getBody().getNumAddresses(), "instruction_count", count,
                "instruction_ranges", ranges(instructionBytes), "instruction_bytes", instructionBytes.getNumAddresses(),
                "non_instruction_body_ranges", ranges(f.getBody().subtract(instructionBytes)),
                "machine", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine)),
                "retained_existing_complete_machine", completeBefore,
                "retained_source", c.toString(), "retained_source_bytes", Files.size(c),
                "retained_source_sha256", sha(Files.readAllBytes(c)), "retained_source_index_entry", previous,
                "source_revision", "retained successful C, not re-decompiled; actual current owned machine coverage is not full original CFG/ABI proof",
                "new_decompilation", false));
        }
        long[][] contexts = {{0x10093013L, 0x1009301dL, 0x10093018L, 3},
            {0x10086a80L, 0x10086a89L, 0x10086a85L, 3},
            {0x10086f90L, 0x10086f99L, 0x10086f95L, 3},
            {0x10160b66L, 0x10160b6eL, 0x10160b6bL, 3},
            {0x100d4663L, 0x100d4674L, 0x100d4668L, 10}};
        String[] callOpcodes = {"e8d6640c00", "e8692a0d00", "e859250d00", "e8cd89ffff", "e8864e0800"};
        List<Object> rawContexts = new ArrayList<>();
        int contextBytes = 0, gapBytes = 0;
        for (int i = 0; i < contexts.length; ++i) {
            long[] span = contexts[i];
            Instruction call = directCall(span[0], callOpcodes[i], i == 3 ? 0x10159538L : 0x101594eeL);
            List<Object> ownership = new ArrayList<>();
            for (long at = span[2]; at < span[2] + span[3]; ++at) {
                Function owner = getFunctionContaining(toAddr(at));
                ownership.add(row("address", address(toAddr(at)), "current_function_entry",
                    owner == null ? null : address(owner.getEntryPoint())));
            }
            rawContexts.add(row("raw_source", boundedSourceSpan(span[0], span[1]), "original_call", instruction(call),
                "reported_gap_start", address(toAddr(span[2])), "reported_gap_bytes", span[3],
                "current_gap_ownership_by_byte", ownership, "new_instructions_guessed_or_decoded", false));
            contextBytes += (int)(span[1] - span[0] + 1); gapBytes += (int)span[3];
        }
        require(contextBytes == 58 && gapBytes == 22, "Actor leaf normal context/gap totals differ");
        long[][] tableSpecs = {{0x101558fcL, 12, 0x101558f8L, 1, 3},
            {0x10155978L, 32, 0x10155978L, 0, 7}, {0x101559e4L, 16, 0x101559e4L, 0, 3},
            {0x10155a88L, 12, 0x10155a84L, 1, 3}, {0x10155b14L, 32, 0x10155b30L, -7, 0},
            {0x10155b80L, 16, 0x10155b80L, 0, 3}};
        long[][] indexSites = {{0x101558b7L, 0x101558bdL, 0x101558d4L, 0x101558e0L, 0x101558e5L},
            {0x101558bfL, 0x101558c5L, 0x101558c8L, 0x101558f4L},
            {0x101558c2L, 0x101558ccL},
            {0x10155a3cL, 0x10155a42L, 0x10155a68L, 0x10155a74L, 0x10155a79L},
            {0x10155a44L, 0x10155a4aL, 0x10155a4dL, 0x10155a5cL, 0x10155a5eL},
            {0x10155a47L, 0x10155a53L}};
        String[][] indexOpcodes = {{"f7c703000000", "7515", "8bc7", "83e003", "ff2485f8581510"},
            {"c1e902", "83f908", "722a", "ff248d78591510"}, {"83e203", "ff2495e4591510"},
            {"f7c703000000", "7524", "8bc7", "83e003", "ff2485845a1510"},
            {"c1e902", "83f908", "720d", "f7d9", "ff248d305b1510"}, {"83e203", "ff2495805b1510"}};
        List<Object> tables = new ArrayList<>();
        int tableBytes = 0;
        for (int i = 0; i < tableSpecs.length; ++i) {
            long[] spec = tableSpecs[i];
            require(spec[0] == spec[2] + 4 * spec[3] && spec[1] == 4 * (spec[4] - spec[3] + 1),
                "Actor leaf selected computed-table extent differs");
            List<Object> proof = new ArrayList<>();
            for (int j = 0; j < indexSites[i].length; ++j) {
                Instruction ins = getInstructionAt(toAddr(indexSites[i][j]));
                require(ins != null && hex(ins.getBytes()).equals(indexOpcodes[i][j]), "Actual copy-table index proof differs");
                proof.add(instruction(ins));
            }
            tables.add(row("raw_source", boundedSourceSpan(spec[0], spec[0] + spec[1] - 1),
                "element_width_bytes", 4, "exported_element_count", spec[1] / 4,
                "native_table_base_operand", address(toAddr(spec[2])),
                "native_first_selected_index", spec[3], "native_last_selected_index", spec[4],
                "existing_index_instruction_proofs", proof,
                "qualification", "ordered raw DWORD subset and actual index instructions; not a new array/type or a runtime validation policy"));
            tableBytes += (int)spec[1];
        }
        require(tableBytes == 120, "Actor leaf computed-table byte total differs");
        List<Object> handlers = new ArrayList<>();
        for (long at : new long[]{0x1017a690L, 0x1017db84L}) {
            Address lookup = toAddr(at);
            Function atFunction = getFunctionAt(lookup), containingFunction = getFunctionContaining(lookup);
            Instruction ins = getInstructionAt(lookup);
            if (ins == null) ins = currentProgram.getListing().getInstructionContaining(lookup);
            Function instructionOwner = ins == null ? null : getFunctionContaining(ins.getAddress());
            handlers.add(row("lookup_address", address(lookup),
                "function_at", atFunction == null ? null : row("entry", address(atFunction.getEntryPoint()), "body_ranges", ranges(atFunction.getBody())),
                "function_containing", containingFunction == null ? null :
                    row("entry", address(containingFunction.getEntryPoint()), "body_ranges", ranges(containingFunction.getBody())),
                "instruction_status", ins == null ? "ABSENCE" : "EXISTING_INSTRUCTION",
                "instruction_lookup_relationship", ins == null ? null : ins.getMinAddress().equals(lookup) ? "at" : "containing",
                "instruction_owner_entry", instructionOwner == null ? null : address(instructionOwner.getEntryPoint()),
                "instruction", ins == null ? null : instruction(ins),
                "prototype_flow_type", ins == null ? null : ins.getPrototype().getFlowType(ins.getInstructionContext()).toString(),
                "raw_existing_instruction_extent", ins == null ? null :
                    boundedSourceSpan(ins.getMinAddress().getOffset(), ins.getMaxAddress().getOffset()),
                "qualification", "single existing instruction/ownership probe only; no handler end, new function, signature or EH record sizes inferred"));
        }
        Path contract = Paths.get("analysis/ghidra/native-actor-source/source-closure-contract.json");
        return row("authorized_contract", contract.toString(), "authorized_contract_sha256", sha(Files.readAllBytes(contract)),
            "contract_selector", "concrete_implementation_next_slice.current_genuine_source_waits",
            "explicit_full_C_and_machine_entries", Arrays.asList(entries), "functions", sources,
            "explicit_machine_only_entries", Arrays.asList(machineOnly), "machine_only_functions", retained,
            "retained_source_index", indexPath.toString(), "retained_source_index_sha256", sha(Files.readAllBytes(indexPath)),
            "normal_raw_contexts", rawContexts, "normal_raw_context_bytes", contextBytes, "reported_normal_gap_bytes", gapBytes,
            "separate_float_EH_landing_raw_source", boundedSourceSpan(0x10093041L, 0x10093055L), "float_EH_landing_bytes", 21,
            "computed_copy_tables", tables, "computed_table_bytes", tableBytes,
            "handler_current_instruction_first_probes", handlers,
            "source_completeness_scope", "successful full C/machine covers current owned bodies only; separate EH bytes are not normal fallthrough; no complete original gap CFG, ABI, runtime CW/backend/TLS state or EH layout/semantics claim",
            "program_metadata_changes", false, "new_functions_or_instructions", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> continuation() throws Exception {
        String[] entries = {"1000d870", "1000d880", "1002d240", "1003cff0", "1002d270", "1002b020"};
        String[] machineOnly = {"10017a30", "10017b00"};
        Set<Function> selected = new LinkedHashSet<>();
        for (String entry : entries) selected.add(function(Long.parseUnsignedLong(entry, 16), true));
        runScript("ExportMachineEvidence.java", arguments(selected));
        List<Object> sources = export(selected), retained = new ArrayList<>();
        Path sourceRoot = Paths.get("analysis/ghidra/exports/acknex.dll");
        Path indexPath = sourceRoot.resolve("decompilation-index.jsonl");
        Map<String,JsonObject> sourceIndex = new LinkedHashMap<>();
        Set<String> retainedEntries = new LinkedHashSet<>(Arrays.asList(machineOnly));
        try (java.io.BufferedReader reader = Files.newBufferedReader(indexPath)) {
            for (String line; (line = reader.readLine()) != null;) {
                JsonObject item = JsonParser.parseString(line).getAsJsonObject();
                String entry = item.get("address").getAsString();
                if (retainedEntries.contains(entry)) {
                    require(sourceIndex.put(entry, item) == null, "Ambiguous retained editor source index");
                }
            }
        }
        for (String entry : machineOnly) {
            Function f = function(Long.parseUnsignedLong(entry, 16), true);
            Path machine = programOutput.resolve("machine").resolve(entry + ".jsonl");
            boolean alreadyComplete = completeMachine(f, machine);
            if (!alreadyComplete) runScript("ExportMachineEvidence.java", arguments(Collections.singleton(f)));
            require(completeMachine(f, machine), "Incomplete editor machine companion " + entry);
            JsonObject previous = sourceIndex.get(entry);
            Path c = sourceRoot.resolve("decompiled").resolve(entry + ".c");
            require(previous != null && previous.get("success").getAsBoolean() &&
                previous.get("file").getAsString().equals("decompiled/" + entry + ".c") &&
                Files.isRegularFile(c) && Files.size(c) > 0, "Missing successful retained editor source " + entry);
            AddressSet instructionBytes = new AddressSet();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            int count = 0;
            while (it.hasNext()) {
                Instruction ins = it.next(); ++count;
                require(f.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()), "Editor instruction exceeds owned body");
                instructionBytes.add(ins.getMinAddress(), ins.getMaxAddress());
            }
            require(count > 0, "Editor body lacks machine instructions");
            retained.add(row("entry", entry, "name", f.getName(), "stored_abi", storedAbi(f),
                "body_ranges", ranges(f.getBody()), "body_owned_bytes", f.getBody().getNumAddresses(),
                "instruction_ranges", ranges(instructionBytes), "instruction_bytes", instructionBytes.getNumAddresses(),
                "non_instruction_body_ranges", ranges(f.getBody().subtract(instructionBytes)), "instruction_count", count,
                "machine", machine.toString(), "machine_sha256", sha(Files.readAllBytes(machine)),
                "retained_existing_complete_machine", alreadyComplete,
                "retained_source", c.toString(), "retained_source_bytes", Files.size(c),
                "retained_source_sha256", sha(Files.readAllBytes(c)), "retained_source_index_entry", previous,
                "source_revision", "retained prior successful export; not re-decompiled against current analysis metadata",
                "new_decompilation", false));
        }
        Path actorPath = Paths.get("analysis/ghidra/native-actor-source/acknex.dll/actor-engine-source-output.json");
        JsonObject actor = JsonParser.parseString(Files.readString(actorPath)).getAsJsonObject();
        require(actor.get("success").getAsBoolean() &&
            actor.getAsJsonObject("program_guard").get("sha256").getAsString().equals(ENGINE_SHA),
            "Retained subordinate raw evidence lacks the original guarded source identity");
        JsonObject raw = actor.getAsJsonObject("evidence").getAsJsonObject("actor_subordinate_raw_source");
        byte[] span = bytes(0x10038800L, 17);
        require(raw.get("start").getAsString().equals("10038800") &&
            raw.get("end_inclusive").getAsString().equals("10038810") && raw.get("bytes").getAsInt() == 17 &&
            raw.get("raw_bytes_hex").getAsString().equals(hex(span)) &&
            raw.get("raw_sha256").getAsString().equals(sha(span)),
            "Retained subordinate raw span differs from the current original mapped bytes");
        Path subordinateMachine = Paths.get("analysis/ghidra/audio-evidence/acknex.dll/machine/10038800.jsonl");
        Function subordinate = function(0x10038800L, true);
        Instruction ret = getInstructionAt(toAddr(0x1003880fL));
        require(completeMachine(subordinate, subordinateMachine) && ret != null && hex(ret.getBytes()).equals("c3"),
            "Retained subordinate owned-body machine/normal RET differs");
        return row("explicit_full_C_and_machine_entries", Arrays.asList(entries), "functions", sources,
            "explicit_machine_only_entries", Arrays.asList(machineOnly), "machine_only_functions", retained,
            "retained_source_index", indexPath.toString(), "retained_source_index_sha256", sha(Files.readAllBytes(indexPath)),
            "reused_subordinate_evidence", row("entry", "10038800", "actor_manifest", actorPath.toString(),
                "actor_manifest_sha256", sha(Files.readAllBytes(actorPath)), "raw_span", raw,
                "unrepaired_gap", actor.getAsJsonObject("evidence").get("actor_subordinate_unrepaired_gap"),
                "machine", subordinateMachine.toString(), "machine_sha256", sha(Files.readAllBytes(subordinateMachine)),
                "normal_return", instruction(ret), "revision", "retained owned-body CALL_RETURN/gap remains explicitly unrepaired"),
            "program_metadata_changes", false, "automatic_call_graph_expansion", false);
    }
    private Map<String,Object> storedAbi(Function f) {
        List<Object> parameters = new ArrayList<>();
        for (Parameter p : f.getParameters())
            parameters.add(row("name", p.getName(), "type", p.getDataType().getPathName(),
                "storage", p.getVariableStorage().toString(), "bytes", p.getLength()));
        return row("calling_convention", f.getCallingConventionName(),
            "return_type", f.getReturnType().getPathName(), "parameters", parameters);
    }
    private List<Object> freeReferenceCounts(Collection<Function> chain) {
        List<Object> counts = new ArrayList<>();
        for (Function f : chain) {
            int references = 0, calls = 0;
            ReferenceIterator incoming = currentProgram.getReferenceManager().getReferencesTo(f.getEntryPoint());
            while (incoming.hasNext()) {
                ++references;
                if (incoming.next().getReferenceType().isCall()) ++calls;
            }
            counts.add(row("entry", address(f.getEntryPoint()), "all_incoming_reference_count", references,
                "incoming_call_reference_count", calls, "program_guard_sha256", ENGINE_SHA));
        }
        return counts;
    }
    private Map<String,Object> proveReturningFree(Set<Function> chain) throws Exception {
        runScript("ExportMachineEvidence.java", arguments(chain));
        List<Object> sources = export(chain);
        Path metadata = programOutput.resolve("actor-free-chain-before-source-output.json");
        Map<String,Object> evidence = row("program_guard", programGuard,
            "revision", "before this repair's root noReturn correction",
            "functions", sources, "return_proof_success", false);
        Files.writeString(metadata, json.toJson(evidence) + "\n");
        Function root = function(0x10159538L, true);
        AddressSet expected = new AddressSet(toAddr(0x10159538L), toAddr(0x1015958dL));
        expected.add(toAddr(0x10159597L), toAddr(0x101595c5L));
        require(root.getBody().getNumAddresses() == 133 && expected.contains(root.getBody()),
            "Full original returning-free body/ranges differ; inspect guarded three-function exports");
        for (Function f : chain) {
            Parameter[] parameters = f.getParameters();
            require(f.getCallingConventionName().equals("__cdecl") && parameters.length == 1 &&
                parameters[0].getLength() == 4 && parameters[0].getVariableStorage().isStackStorage() &&
                parameters[0].getStackOffset() == 4,
                "Stored original free ABI differs; no signature changes are authorized");
        }
        long[] path = {0x10159538L, 0x1015953aL, 0x1015953fL, 0x10159544L,
            0x10159547L, 0x10159549L, 0x101595c0L, 0x101595c5L};
        String[] raw = {"6a0c", "68a88b1d10", "e808e00000", "8b7508",
            "85f6", "7475", "e8ccdf0000", "c3"};
        List<Object> proof = new ArrayList<>();
        for (int i = 0; i < path.length; ++i) {
            Instruction ins = getInstructionAt(toAddr(path[i]));
            require(ins != null && root.getBody().contains(ins.getMinAddress(), ins.getMaxAddress()) &&
                hex(ins.getBytes()).equals(raw[i]) && ins.getFlowOverride() == FlowOverride.NONE,
                "Original returning-free path differs; inspect guarded three-function exports");
            if (i == 5) {
                require(Arrays.equals(ins.getDefaultFlows(), new Address[]{toAddr(path[i + 1])}) &&
                    ins.getPrototype().getFlowType(ins.getInstructionContext()).isConditional(),
                    "Original null argument path lacks native JZ to epilogue");
            } else if (i < path.length - 1) {
                require(toAddr(path[i + 1]).equals(ins.getFallThrough()) &&
                    toAddr(path[i + 1]).equals(ins.getPrototype().getFallThrough(ins.getInstructionContext())),
                    "Original free return path lacks proven native/current fallthrough");
            } else {
                boolean returns = false;
                for (PcodeOp op : ins.getPcode(false)) if (op.getOpcode() == PcodeOp.RETURN) returns = true;
                require(returns && ins.getPrototype().getFlowType(ins.getInstructionContext()).isTerminal(),
                    "Original free endpoint lacks native ordinary RET pcode");
            }
            proof.add(instruction(ins));
        }
        evidence.put("return_proof_success", true);
        evidence.put("entry_reachable_null_argument_return_path", proof);
        evidence.put("incoming_reference_counts", freeReferenceCounts(chain));
        evidence.put("stored_abi", storedAbi(root));
        Files.writeString(metadata, json.toJson(evidence) + "\n");
        return evidence;
    }
    private Map<String,Object> repair() throws Exception {
        // Bounds and call bytes are fixed from the original native instruction closure.
        long[] sites = {0x10085ae1L, 0x10085af1L, 0x10085afdL, 0x10087cbaL};
        String[] opcodes = {"e825460d00", "e815460d00", "e809460d00", "e82f180d00"};
        long[] targets = {0x1015a10bL, 0x1015a10bL, 0x1015a10bL, 0x101594eeL};
        List<Object> calls = new ArrayList<>(), bodies = new ArrayList<>(), freeTargets = new ArrayList<>();
        require(hex(bytes(0x1015a10bL, 5)).equals("e9def3ffff") &&
            hex(bytes(0x101594eeL, 5)).equals("e945000000"),
            "Actual original free thunk chain differs");
        for (long target : new long[]{0x1015a10bL, 0x101594eeL}) {
            Function free = getFunctionAt(toAddr(target));
            require(free != null && free.isThunk(), "Missing actual native free thunk");
            Function linked = free.getThunkedFunction(true);
            require(linked != null && (linked.getName().equals("free") || linked.getName().equals("_free")),
                "Native free target/thunk symbol linkage differs at " + Long.toHexString(target));
            freeTargets.add(row("target", address(toAddr(target)), "linked_free_symbol", linked.getName(),
                "linked_entry", address(linked.getEntryPoint()), "linked_external", linked.isExternal(),
                "no_return", free.hasNoReturn(), "raw_thunk_bytes", hex(bytes(target, 5))));
        }
        Set<Function> chain = new LinkedHashSet<>();
        chain.add(function(0x1015a10bL, true)); chain.add(function(0x101594eeL, true));
        chain.add(function(0x10159538L, true));
        require(getFunctionAt(toAddr(0x1015a10bL)).getThunkedFunction(false).getEntryPoint().equals(toAddr(0x101594eeL)) &&
            getFunctionAt(toAddr(0x101594eeL)).getThunkedFunction(false).getEntryPoint().equals(toAddr(0x10159538L)),
            "Actual free thunk linkage is not the original internal three-function chain");
        Map<String,Object> returningFreeProof = proveReturningFree(chain);
        List<Object> rootFlags = new ArrayList<>();
        int transaction = currentProgram.startTransaction("Exact actor free callsite metadata repair");
        boolean commit = false;
        try {
            for (Function f : chain) {
                boolean before = f.hasNoReturn();
                Map<String,Object> abi = storedAbi(f);
                if (before) f.setNoReturn(false);
                require(!f.hasNoReturn() && abi.equals(storedAbi(f)), "Free flag correction changed stored ABI");
                rootFlags.add(row("entry", address(f.getEntryPoint()), "no_return_before", before,
                    "no_return_after", f.hasNoReturn(), "stored_abi_before_after_unchanged", abi));
            }
            for (int i = 0; i < sites.length; ++i) {
                Instruction call = directCall(sites[i], opcodes[i], targets[i]);
                Map<String,Object> before = instruction(call);
                require(call.getFlowOverride() == FlowOverride.CALL_RETURN || call.getFlowOverride() == FlowOverride.NONE,
                    "Conflicting callsite flow override at " + call.getAddress());
                for (Reference ref : currentProgram.getReferenceManager().getReferencesFrom(call.getAddress()))
                    require(ref.getSource() != SourceType.USER_DEFINED, "Conflicting user callsite reference");
                require(call.getFallThrough() == null || call.getFallThrough().equals(toAddr(sites[i] + 5)),
                    "Conflicting callsite fallthrough metadata");
                call.setFlowOverride(FlowOverride.NONE);
                if (!toAddr(sites[i] + 5).equals(call.getFallThrough())) call.setFallThrough(toAddr(sites[i] + 5));
                samePcode(call.getPcode(false), call.getPcode(true));
                require(call.getFlowType().isCall() && !call.getFlowType().isTerminal() &&
                    call.getFallThrough().equals(toAddr(sites[i] + 5)), "Callsite remains falsely terminating");
                calls.add(row("before", before, "after", instruction(call), "raw_call_pcode_preserved", true));
            }
            require(getFunctionAt(toAddr(0x10085b30L)) != null, "Missing protected next cleanup function boundary");
            long[][] bounds = {{0x10085ac0L, 0x10085b2fL}, {0x10087c70L, 0x10087cebL}};
            for (long[] bound : bounds) {
                Function parent = function(bound[0], true);
                require(parent.getSymbol().getSource() == SourceType.DEFAULT,
                    "Cleanup parent has conflicting user/import function annotation");
                AddressSet limit = new AddressSet(toAddr(bound[0]), toAddr(bound[1]));
                require(limit.contains(parent.getBody()), "Existing cleanup body escapes exact bounds");
                List<Object> before = ranges(parent.getBody());
                AddressSet body = recover(bound[0], bound[1]);
                require(bound[0] == 0x10085ac0L ? body.getMaxAddress().compareTo(toAddr(0x10085b01L)) > 0 :
                    body.getMaxAddress().equals(toAddr(0x10087cebL)),
                    "Cleanup original terminal continuation was not recovered");
                List<Object> decoded = new ArrayList<>();
                InstructionIterator recovered = currentProgram.getListing().getInstructions(body, true);
                while (recovered.hasNext()) decoded.add(instruction(recovered.next()));
                List<Object> removed = new ArrayList<>();
                Iterator<Function> overlaps = currentProgram.getFunctionManager().getFunctionsOverlapping(body);
                List<Function> fragments = new ArrayList<>();
                while (overlaps.hasNext()) {
                    Function fragment = overlaps.next();
                    if (fragment.equals(parent)) continue;
                    require(fragment.getSymbol().getSource() == SourceType.DEFAULT && fragment.getName().startsWith("FUN_") &&
                        limit.contains(fragment.getBody()) && fragment.getAllVariables().length == 0 &&
                        fragment.getComment() == null, "Cleanup overlaps conflicting annotated/unbounded fragment");
                    fragments.add(fragment);
                }
                for (Function fragment : fragments) {
                    removed.add(row("entry", address(fragment.getEntryPoint()), "body_ranges", ranges(fragment.getBody()),
                        "source", "DEFAULT", "reason", "overlaps exact original-entry bounded CFG"));
                    require(currentProgram.getFunctionManager().removeFunction(fragment.getEntryPoint()), "Cannot remove DEFAULT fragment");
                }
                parent.setBody(body);
                byte[] raw = bytes(bound[0], (int)(bound[1] - bound[0] + 1));
                bodies.add(row("entry", address(parent.getEntryPoint()), "bound_end_inclusive", address(toAddr(bound[1])),
                    "body_before", before, "body_after", ranges(body), "removed_default_fragments", removed,
                    "raw_bound_bytes_hex", hex(raw), "raw_bound_sha256", sha(raw),
                    "recovered_cfg_instructions", decoded));
            }
            Map<String,Object> after = guard(Paths.get(getScriptArgs()[1]), false);
            Map<String,Object> result = row("calls", calls, "cleanup_bodies", bodies,
                "image_sha256_before", ENGINE_SHA, "image_sha256_after", ENGINE_SHA,
                "mapped_image_bytes_before_after_unchanged", true, "after_guard", after,
                "free_targets", freeTargets,
                "returning_free_root_proof", returningFreeProof, "free_chain_no_return_flags", rootFlags,
                "all_affected_incoming_reference_counts", freeReferenceCounts(chain),
                "metadata_revision_scope", "only three free-chain noReturn flags and four actor callsite/cleanup bodies; prior caller exports predate this correction",
                "signatures_and_calling_conventions_unchanged", true, "whole_program_reanalysis", false);
            commit = true;
            return result;
        } finally { currentProgram.endTransaction(transaction, commit); }
    }
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        require(args.length == 3 && Arrays.asList("repair", "engine", "engine-supplement", "actor-concrete", "actor-concrete-supplement", "actor-concrete-next", "actor-concrete-leaf", "actor-concrete-services", "actor-services-next", "actor-text-regions", "actor-text-delimiter", "sprite-resource-owner-source", "sprite-resource-backend-source", "sprite-dds-boundary-source", "sprite-resource-retirement-source", "sprite-resource-retirement-leaf-source", "sprite-arena-lifetime-source", "sprite-decimal-converter-source", "sprite-count-algorithm-source", "sprite-cache-copy-source", "sprite-vector-bulk-source", "continuation", "clock-input", "clock-input-data", "clock-input-followup", "clock-input-definition-flow", "clock-input-selected-rows", "clock-input-wait-leaves", "clock-input-wait-thunk", "overlay", "overlay-data").contains(args[0]),
            "Usage: repair|engine|engine-supplement|actor-concrete|actor-concrete-supplement|actor-concrete-next|actor-concrete-leaf|actor-concrete-services|actor-services-next|actor-text-regions|actor-text-delimiter|sprite-resource-owner-source|sprite-resource-backend-source|sprite-dds-boundary-source|sprite-resource-retirement-source|sprite-resource-retirement-leaf-source|sprite-arena-lifetime-source|sprite-decimal-converter-source|sprite-count-algorithm-source|sprite-cache-copy-source|sprite-vector-bulk-source|continuation|clock-input|clock-input-data|clock-input-followup|clock-input-definition-flow|clock-input-selected-rows|clock-input-wait-leaves|clock-input-wait-thunk|overlay|overlay-data BINARY OUTPUT");
        output = Paths.get(args[2]); programOutput = output.resolve(currentProgram.getName());
        Map<String,Object> identity = null;
        Map<String,Object> evidence = null;
        Files.createDirectories(programOutput);
        Path metadata = programOutput.resolve(args[0].equals("continuation") ?
            "continuation-source-output.json" : args[0].equals("actor-concrete") ?
            "actor-concrete-source-output.json" : args[0].equals("actor-concrete-supplement") ?
            "actor-concrete-supplement-output.json" : args[0].equals("actor-concrete-next") ?
            "actor-concrete-next-output.json" : args[0].equals("actor-concrete-leaf") ?
            "actor-concrete-leaf-output.json" : args[0].equals("actor-concrete-services") ?
            "actor-concrete-services-output.json" : args[0].equals("actor-services-next") ?
            "actor-services-next-output.json" : args[0].equals("actor-text-regions") ?
            "actor-text-regions-output.json" : args[0].equals("actor-text-delimiter") ?
            "actor-text-delimiter-output.json" : args[0].equals("sprite-resource-owner-source") ?
            "sprite-resource-owner-source-output.json" : args[0].equals("sprite-resource-backend-source") ?
            "sprite-resource-backend-source-output.json" : args[0].equals("sprite-dds-boundary-source") ?
            "sprite-dds-boundary-source-output.json" : args[0].equals("sprite-resource-retirement-source") ?
            "sprite-resource-retirement-source-output.json" : args[0].equals("sprite-resource-retirement-leaf-source") ?
            "sprite-resource-retirement-leaf-source-output.json" : args[0].equals("sprite-arena-lifetime-source") ?
            "sprite-arena-lifetime-source-output.json" : args[0].equals("sprite-decimal-converter-source") ?
            "sprite-decimal-converter-source-output.json" : args[0].equals("sprite-count-algorithm-source") ?
            "sprite-count-algorithm-source-output.json" : args[0].equals("sprite-cache-copy-source") ?
            "sprite-cache-copy-source-output.json" : args[0].equals("sprite-vector-bulk-source") ?
            "sprite-vector-bulk-source-output.json" : args[0].equals("clock-input") ?
            "clock-input-source-output.json" : args[0].equals("clock-input-data") ?
            "clock-input-data-output.json" : args[0].equals("clock-input-followup") ?
            "clock-input-followup-output.json" : args[0].equals("clock-input-definition-flow") ?
            "clock-input-definition-flow-output.json" : args[0].equals("clock-input-selected-rows") ?
            "clock-input-selected-rows-output.json" : args[0].equals("clock-input-wait-leaves") ?
            "clock-input-wait-leaves-output.json" : args[0].equals("clock-input-wait-thunk") ?
            "clock-input-wait-thunk-output.json" : "actor-" + args[0] + "-source-output.json");
        Files.deleteIfExists(metadata);
        try {
            identity = guard(Paths.get(args[1]), args[0].equals("overlay") || args[0].equals("overlay-data"));
            programGuard = identity;
            evidence = args[0].equals("repair") ? repair() :
                args[0].equals("engine") ? engine() : args[0].equals("engine-supplement") ? engineSupplement() :
                args[0].equals("actor-concrete-supplement") ? actorConcreteSupplement() :
                args[0].equals("actor-concrete-next") ? actorConcreteNext() :
                args[0].equals("actor-concrete-leaf") ? actorConcreteLeaf() :
                args[0].equals("actor-concrete-services") ? actorConcreteServices() :
                args[0].equals("actor-services-next") ? actorServicesNext() :
                args[0].equals("actor-text-regions") ? actorTextRegions() :
                args[0].equals("actor-text-delimiter") ? actorTextDelimiter() :
                args[0].equals("sprite-resource-owner-source") ? spriteResourceOwnerSource() :
                args[0].equals("sprite-resource-backend-source") ? spriteResourceBackendSource() :
                args[0].equals("sprite-dds-boundary-source") ? spriteDdsBoundarySource() :
                args[0].equals("sprite-resource-retirement-source") ? spriteResourceRetirementSource() :
                args[0].equals("sprite-resource-retirement-leaf-source") ? spriteResourceRetirementLeafSource() :
                args[0].equals("sprite-arena-lifetime-source") ? spriteArenaLifetimeSource() :
                args[0].equals("sprite-decimal-converter-source") ? spriteDecimalConverterSource() :
                args[0].equals("sprite-count-algorithm-source") ? spriteCountAlgorithmSource() :
                args[0].equals("sprite-cache-copy-source") ? spriteCacheCopySource(false, "1006ae70", "10165b0a") :
                args[0].equals("sprite-vector-bulk-source") ? spriteCacheCopySource(true, "10165a83") :
                args[0].equals("clock-input") ? clockInput() :
                args[0].equals("clock-input-data") ? clockInputData() :
                args[0].equals("clock-input-followup") ? clockInputFollowup() :
                args[0].equals("clock-input-definition-flow") ? clockInputDefinitionFlow() :
                args[0].equals("clock-input-selected-rows") ? clockInputSelectedRows() :
                args[0].equals("clock-input-wait-leaves") ? clockInputWaitLeaves() :
                args[0].equals("clock-input-wait-thunk") ? clockInputWaitThunk() :
                args[0].equals("actor-concrete") ? actorConcrete() : args[0].equals("continuation") ? continuation() :
                args[0].equals("overlay") ? overlay() : overlayData();
            if (args[0].equals("clock-input-selected-rows"))
                require(Boolean.TRUE.equals(evidence.get("source_scan_complete")), "Selected registry source scan remains partial; see strict manifest evidence");
            if (args[0].equals("clock-input-wait-leaves"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact clock wait-leaf function source absent; see strict manifest evidence");
            if (args[0].equals("actor-services-next"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact actor service function source absent; see strict manifest evidence");
            if (args[0].equals("actor-text-regions"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact actor text-region function source absent; see strict manifest evidence");
            if (args[0].equals("clock-input-wait-thunk"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact clock wait-thunk function source absent; see strict manifest evidence");
            if (args[0].equals("sprite-resource-owner-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite resource owner/producer source absent; see strict manifest evidence");
            if (args[0].equals("sprite-resource-backend-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite backend source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-dds-boundary-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact DDS boundary source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-resource-retirement-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite retirement source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-resource-retirement-leaf-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite retirement leaf source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-arena-lifetime-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite arena lifetime source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-decimal-converter-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite decimal converter source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-count-algorithm-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite count algorithm source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-cache-copy-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite cache/copy source absent or owned instruction gap; see strict manifest evidence");
            if (args[0].equals("sprite-vector-bulk-source"))
                require(Boolean.TRUE.equals(evidence.get("function_source_complete")), "Exact sprite vector bulk source absent or owned instruction gap; see strict manifest evidence");
            Files.writeString(metadata, json.toJson(row("schema", 1, "mode", args[0],
                "program_guard", identity, "success", true, "evidence", evidence)) + "\n");
        } catch (Exception failure) {
            if ((args[0].equals("clock-input-selected-rows") || args[0].equals("clock-input-wait-leaves") || args[0].equals("clock-input-wait-thunk") || args[0].equals("actor-services-next") || args[0].equals("actor-text-regions") || args[0].equals("sprite-resource-owner-source") || args[0].equals("sprite-resource-backend-source") || args[0].equals("sprite-dds-boundary-source") || args[0].equals("sprite-resource-retirement-source") || args[0].equals("sprite-resource-retirement-leaf-source") || args[0].equals("sprite-arena-lifetime-source") || args[0].equals("sprite-decimal-converter-source") || args[0].equals("sprite-count-algorithm-source") || args[0].equals("sprite-cache-copy-source") || args[0].equals("sprite-vector-bulk-source")) && evidence != null)
                Files.writeString(metadata, json.toJson(row("schema", 1, "mode", args[0],
                    "program_guard", identity, "success", false, "error", failure.toString(), "evidence", evidence)) + "\n");
            else
                Files.writeString(metadata, json.toJson(row("schema", 1, "mode", args[0],
                    "program_guard", identity, "success", false, "error", failure.toString())) + "\n");
            throw failure;
        }
    }
}
