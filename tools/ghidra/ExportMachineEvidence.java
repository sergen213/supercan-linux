// Read-only existing-instruction evidence; no analysis, disassembly, or program writes.
// Run: analyzeHeadless PROJECT_DIRECTORY PROJECT_NAME -process PROGRAM_NAME -noanalysis -readOnly -scriptPath tools/ghidra -postScript ExportMachineEvidence.java OUTPUT_DIRECTORY ADDRESS [ADDRESS ...]
// Keep generated evidence in the private, ignored analysis directory.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.lang.Register;
import ghidra.program.model.listing.*;
import ghidra.program.model.scalar.Scalar;
import ghidra.program.model.symbol.Reference;
import com.google.gson.Gson;
import com.google.gson.GsonBuilder;
import java.io.BufferedWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;

public class ExportMachineEvidence extends GhidraScript {
    private final Gson json = new GsonBuilder().serializeNulls().create();

    private String address(Address value) {
        return value == null ? null : value.toString();
    }

    private Map<String, Object> row(Object... fields) {
        Map<String, Object> result = new LinkedHashMap<>();
        for (int i = 0; i < fields.length; i += 2)
            result.put((String) fields[i], fields[i + 1]);
        return result;
    }

    private List<String> addresses(Address[] values) {
        List<String> result = new ArrayList<>();
        for (Address value : values) result.add(address(value));
        return result;
    }

    private String bytesHex(byte[] bytes) {
        char[] digits = "0123456789abcdef".toCharArray();
        char[] result = new char[bytes.length * 2];
        for (int i = 0; i < bytes.length; i++) {
            result[i * 2] = digits[(bytes[i] & 0xff) >>> 4];
            result[i * 2 + 1] = digits[bytes[i] & 0xf];
        }
        return new String(result);
    }

    private List<List<String>> operands(Instruction instruction) {
        List<List<String>> result = new ArrayList<>();
        for (int index = 0; index < instruction.getNumOperands(); index++) {
            List<String> objects = new ArrayList<>();
            for (Object object : instruction.getOpObjects(index)) {
                if (object instanceof Address || object instanceof Register || object instanceof Scalar)
                    objects.add(object.toString());
            }
            result.add(objects);
        }
        return result;
    }

    private List<Map<String, Object>> references(Instruction instruction) {
        List<Map<String, Object>> result = new ArrayList<>();
        for (Reference reference : currentProgram.getReferenceManager()
                .getReferencesFrom(instruction.getAddress())) {
            result.add(row("from", address(reference.getFromAddress()),
                "to", address(reference.getToAddress()),
                "operand_index", reference.getOperandIndex(),
                "type", reference.getReferenceType().toString(),
                "source", reference.getSource().toString(),
                "primary", reference.isPrimary(),
                "symbol_id", reference.getSymbolID()));
        }
        return result;
    }

    private void emit(BufferedWriter writer, Map<String, Object> record) throws Exception {
        writer.write(json.toJson(record));
        writer.newLine();
    }

    private void exportFunction(Path directory, Function function) throws Exception {
        List<Map<String, Object>> ranges = new ArrayList<>();
        for (AddressRange range : function.getBody().getAddressRanges())
            ranges.add(row("min", address(range.getMinAddress()), "max", address(range.getMaxAddress())));
        Path file = directory.resolve(address(function.getEntryPoint()).replace(':', '_') + ".jsonl");
        try (BufferedWriter writer = Files.newBufferedWriter(file, StandardCharsets.UTF_8)) {
            emit(writer, row("kind", "function", "program", currentProgram.getName(),
                "name", function.getName(), "entry", address(function.getEntryPoint()),
                "body_ranges", ranges, "body_owned_bytes", function.getBody().getNumAddresses(),
                "calling_convention", function.getCallingConventionName()));
            InstructionIterator instructions = currentProgram.getListing()
                .getInstructions(function.getBody(), true);
            while (instructions.hasNext()) {
                monitor.checkCancelled();
                Instruction instruction = instructions.next();
                emit(writer, row("kind", "instruction", "address", address(instruction.getAddress()),
                    "length", instruction.getLength(), "raw_bytes_hex", bytesHex(instruction.getBytes()),
                    "mnemonic", instruction.getMnemonicString(), "text", instruction.toString(),
                    "current_flow_type", instruction.getFlowType().toString(),
                    "flow_override", instruction.getFlowOverride().toString(),
                    "default_flow_type", instruction.getPrototype().getFlowType(instruction.getInstructionContext()).toString(),
                    "flows", addresses(instruction.getFlows()),
                    "default_flows", addresses(instruction.getDefaultFlows()),
                    "fallthrough", address(instruction.getFallThrough()),
                    "default_fallthrough", address(instruction.getDefaultFallThrough()),
                    "operand_objects", operands(instruction), "references_from", references(instruction)));
            }
        }
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2)
            throw new IllegalArgumentException("Usage: OUTPUT_DIRECTORY ADDRESS [ADDRESS ...]");
        Map<Address, Function> selected = new LinkedHashMap<>();
        FunctionManager functions = currentProgram.getFunctionManager();
        for (int i = 1; i < args.length; i++) {
            Address requested = toAddr(args[i]);
            Function function = requested == null ? null : functions.getFunctionContaining(requested);
            if (function == null)
                throw new IllegalArgumentException("No existing function contains address: " + args[i]);
            selected.put(function.getEntryPoint(), function);
        }
        Path directory = Paths.get(args[0]).resolve(currentProgram.getName()).resolve("machine");
        Files.createDirectories(directory);
        for (Function function : selected.values()) {
            monitor.checkCancelled();
            exportFunction(directory, function);
        }
    }
}
