// Read-only decoded-instruction inventory: -postScript ExportFloatingEnvironment.java OUTPUT_DIRECTORY
// Static operand bytes are current database contents, never observed runtime FPU state.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.AddressSpace;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.Reference;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import com.google.gson.Gson;

public class ExportFloatingEnvironment extends GhidraScript {
    private static final Set<String> MNEMONICS = new HashSet<>(Arrays.asList(
        "FLDCW", "FNSTCW", "FSTCW", "FINIT", "FNINIT", "FLDENV", "FRSTOR",
        "FXRSTOR", "FXRSTOR64", "FXSAVE", "FXSAVE64", "FSAVE", "FNSAVE",
        "XRSTOR", "XRSTOR64"));
    private static final int CALLER_LIMIT = 16;
    private String hex(Address a) { return a == null ? null : a.toString(); }
    private Map<String,Object> row(Object... items) {
        Map<String,Object> r = new LinkedHashMap<>();
        for (int i = 0; i < items.length; i += 2) r.put((String)items[i], items[i + 1]);
        return r;
    }
    private String bytesHex(byte[] bytes) {
        char[] digits = "0123456789abcdef".toCharArray();
        char[] text = new char[bytes.length * 2];
        for (int i = 0; i < bytes.length; i++) {
            int value = bytes[i] & 255;
            text[i * 2] = digits[value >>> 4];
            text[i * 2 + 1] = digits[value & 15];
        }
        return new String(text);
    }
    private Map<String,Object> operandData(Address address) throws Exception {
        Memory memory = currentProgram.getMemory();
        if (address.getAddressSpace().getType() != AddressSpace.TYPE_RAM) return null;
        MemoryBlock block = memory.getBlock(address);
        if (block == null || !block.isInitialized()) return null;
        int length = (int)Math.min(32L, block.getEnd().subtract(address) + 1);
        byte[] bytes = new byte[length];
        int read = memory.getBytes(address, bytes);
        return row("address", hex(address), "byte_count", read,
            "raw_byte_hex", bytesHex(Arrays.copyOf(bytes, read)),
            "provenance", "Current initialized RAM database bytes; not a runtime value. " +
                "Reference target is not proof of the runtime effective operand address; " +
                "bytes may include adjacent data and do not imply operand width.");
    }
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length != 1) throw new IllegalArgumentException("Exactly one OUTPUT_DIRECTORY argument required");
        Path out = Paths.get(args[0]).resolve(currentProgram.getName());
        List<Map<String,Object>> records = new ArrayList<>();
        Map<Address,Map<String,Object>> functions = new HashMap<>();
        long decodedCount = 0;
        InstructionIterator instructions = currentProgram.getListing().getInstructions(true);
        while (instructions.hasNext()) {
            monitor.checkCancelled();
            Instruction instruction = instructions.next();
            decodedCount++;
            String mnemonic = instruction.getMnemonicString();
            if (!MNEMONICS.contains(mnemonic)) continue;
            List<Map<String,Object>> references = new ArrayList<>();
            List<Map<String,Object>> operands = new ArrayList<>();
            Set<Address> sampled = new HashSet<>();
            for (Reference reference : instruction.getReferencesFrom()) {
                references.add(row("from", hex(reference.getFromAddress()),
                    "to", hex(reference.getToAddress()), "type", reference.getReferenceType().toString(),
                    "operand_index", reference.getOperandIndex()));
                if (reference.getOperandIndex() >= 0 && reference.getReferenceType().isData() &&
                        sampled.add(reference.getToAddress())) {
                    Map<String,Object> data = operandData(reference.getToAddress());
                    if (data != null) operands.add(data);
                }
            }
            Map<String,Object> record = row("binary", currentProgram.getName(),
                "instruction_address", hex(instruction.getAddress()), "mnemonic", mnemonic,
                "text", instruction.toString(), "raw_byte_hex", bytesHex(instruction.getBytes()),
                "references", references, "initialized_ram_operand_data", operands);
            Function function = currentProgram.getFunctionManager().getFunctionContaining(instruction.getAddress());
            if (function != null) {
                Map<String,Object> details = functions.get(function.getEntryPoint());
                if (details == null) {
                    Set<Function> callers = function.getCallingFunctions(monitor);
                    details = row("name", function.getName(), "entry", hex(function.getEntryPoint()),
                        "known_direct_caller_count", callers.size(),
                        "caller_evidence", "Actual getCallingFunctions set in current database; no runtime reachability claim.",
                        "caller_list_limit", CALLER_LIMIT, "caller_list_omitted", callers.size() > CALLER_LIMIT);
                    if (callers.size() <= CALLER_LIMIT) {
                        List<Map<String,Object>> callerRows = new ArrayList<>();
                        for (Function caller : callers)
                            callerRows.add(row("name", caller.getName(), "entry", hex(caller.getEntryPoint())));
                        callerRows.sort(Comparator.comparing(r -> (String)r.get("entry")));
                        details.put("known_direct_callers", callerRows);
                    }
                    functions.put(function.getEntryPoint(), details);
                }
                record.put("containing_function", details);
            }
            records.add(record);
        }
        monitor.checkCancelled();
        Map<String,Object> inventory = row("binary", currentProgram.getName(),
            "inventory", row("count", records.size(), "decoded_instructions_visited", decodedCount,
                "coverage", "Current decoded instruction coverage only; exact mnemonic selection. " +
                    "Cannot prove external calls or undecoded bytes do not change the FPU environment. " +
                    "No disassembly, program modification, or runtime observation performed.",
                "operand_data", "First up to 32 bytes at known data operand reference targets, bounded by initialized RAM block; not runtime values."),
            "instructions", records);
        Files.createDirectories(out);
        try (java.io.Writer writer = Files.newBufferedWriter(out.resolve("floating-environment.json"), StandardCharsets.UTF_8)) {
            new Gson().toJson(inventory, writer);
        }
        println("Floating environment inventory written to " + out.resolve("floating-environment.json"));
    }
}
