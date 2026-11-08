// Bounded static exports; existing functions only, no disassembly or analysis writes.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import com.google.gson.Gson;
import java.nio.file.*;
import java.util.*;

public class ExportPrerequisites extends GhidraScript {
    private Map<String,Object> row(Object... fields) {
        Map<String,Object> r=new LinkedHashMap<>();
        for(int i=0;i<fields.length;i+=2) r.put((String)fields[i],fields[i+1]);
        return r;
    }
    public void run() throws Exception {
        String[] args=getScriptArgs();
        if(args.length<2) throw new IllegalArgumentException("OUTPUT ADDRESS ...");
        Path out=Paths.get(args[0]).resolve(currentProgram.getName());
        Files.createDirectories(out.resolve("decompiled"));
        List<Object> evidence=new ArrayList<>();
        Set<Function> selected=new LinkedHashSet<>();
        FunctionManager fm=currentProgram.getFunctionManager();
        for(int i=1;i<args.length;i++) {
            Address a=toAddr(args[i]);
            Function requested=fm.getFunctionContaining(a);
            List<Object> refs=new ArrayList<>();
            ReferenceIterator it=currentProgram.getReferenceManager().getReferencesTo(a);
            while(it.hasNext()) {
                Reference r=it.next(); Function f=fm.getFunctionContaining(r.getFromAddress());
                refs.add(row("from",r.getFromAddress().toString(),"type",r.getReferenceType().toString(),"function",f==null?null:f.getEntryPoint().toString()));
                if(requested==null && f!=null) selected.add(f);
            }
            if(requested!=null) selected.add(requested);
            byte[] bytes=new byte[32];currentProgram.getMemory().getBytes(a,bytes);
            StringBuilder hex=new StringBuilder();for(byte x:bytes)hex.append(String.format("%02x",x&255));
            evidence.add(row("address",a.toString(),"bytes32",hex.toString(),"references_to",refs));
        }
        DecompInterface d=new DecompInterface();d.toggleSyntaxTree(false);d.openProgram(currentProgram);
        try {
            for(Function f:selected) {
                DecompileResults r=d.decompileFunction(f,180,monitor);
                List<String> callees=new ArrayList<>();for(Function c:f.getCalledFunctions(monitor))callees.add(c.getEntryPoint().toString());
                evidence.add(row("function",f.getEntryPoint().toString(),"name",f.getName(),"body_bytes",f.getBody().getNumAddresses(),"callees",callees,"success",r.decompileCompleted(),"error",r.getErrorMessage()));
                if(r.decompileCompleted())Files.writeString(out.resolve("decompiled").resolve(f.getEntryPoint()+".c"),r.getDecompiledFunction().getC());
                else Files.deleteIfExists(out.resolve("decompiled").resolve(f.getEntryPoint()+".c"));
            }
        } finally { d.dispose(); }
        Files.writeString(out.resolve("prerequisites.json"),new Gson().toJson(evidence));
        println("Bounded prerequisites exported: "+selected.size()+" functions");
    }
}
