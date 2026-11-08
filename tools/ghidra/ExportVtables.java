// Export only RTTI-identified MSVC vftables; raw slots are evidence, not recovered source classes.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.program.model.symbol.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import com.google.gson.Gson;

public class ExportVtables extends GhidraScript {
    public void run() throws Exception {
        String[] args=getScriptArgs();
        if(args.length!=1) throw new IllegalArgumentException("OUTPUT required");
        Path out=Paths.get(args[0]).resolve(currentProgram.getName());
        Files.createDirectories(out);
        List<Map<String,Object>> tables=new ArrayList<>();
        SymbolIterator symbols=currentProgram.getSymbolTable().getAllSymbols(true);
        while(symbols.hasNext()) {
            Symbol symbol=symbols.next();
            if(!symbol.getName().equals("vftable")) continue;
            List<Map<String,Object>> slots=new ArrayList<>();
            Address start=symbol.getAddress();
            // ponytail: stop at first non-code pointer; metadata is not proof of full class layout.
            for(int i=0;i<128;i++) {
                Address at=start.add(i*4L);
                Address target=toAddr(Integer.toUnsignedLong(currentProgram.getMemory().getInt(at)));
                Function f=currentProgram.getFunctionManager().getFunctionAt(target);
                if(f==null) break;
                Map<String,Object> slot=new LinkedHashMap<>();
                slot.put("slot",i);slot.put("address",at.toString());slot.put("target",target.toString());
                slot.put("name",f.getName(true));slot.put("signature",f.getSignature().toString());
                slots.add(slot);
            }
            Map<String,Object> table=new LinkedHashMap<>();
            table.put("binary",currentProgram.getName());table.put("address",start.toString());
            table.put("rtti_name",symbol.getName(true));table.put("confidence","CONFIRMED");
            table.put("slots",slots);table.put("layout_confidence","UNKNOWN beyond listed slots");
            tables.add(table);
        }
        Files.writeString(out.resolve("vtables.json"),new Gson().toJson(tables)+"\n",StandardCharsets.UTF_8);
        println("Exported RTTI vftables: "+tables.size());
    }
}
