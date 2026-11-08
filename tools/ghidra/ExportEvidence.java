// Static-analysis evidence exporter. Run with analyzeHeadless -postScript ExportEvidence.java OUTPUT [ADDRESS ...].
// Sources and generated decompilation must remain local, outside version control.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import com.google.gson.Gson;

public class ExportEvidence extends GhidraScript {
    private final Gson json = new Gson();
    private PrintWriter writer(Path p) throws IOException {
        return new PrintWriter(Files.newBufferedWriter(p, StandardCharsets.UTF_8));
    }
    private String hex(Address a) { return a == null ? null : a.toString(); }
    private Map<String,Object> row(Object... items) {
        Map<String,Object> r = new LinkedHashMap<>();
        for (int i=0; i<items.length; i+=2) r.put((String)items[i], items[i+1]);
        return r;
    }
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length == 0) throw new IllegalArgumentException("OUTPUT required");
        Path out = Paths.get(args[0]).resolve(currentProgram.getName());
        Files.createDirectories(out.resolve("decompiled"));
        FunctionManager fm = currentProgram.getFunctionManager();
        Path reviewsPath = Paths.get(getSourceFile().getAbsolutePath()).getParent().resolve("reviewed-functions.json");
        Map<String,Map<String,Object>> reviews = new LinkedHashMap<>();
        if (Files.exists(reviewsPath)) reviews = (Map)json.fromJson(Files.readString(reviewsPath), Map.class);
        Set<Function> selected = new LinkedHashSet<>();
        for(int i=1;i<args.length;i++) {
            Function f = fm.getFunctionContaining(toAddr(args[i]));
            if (f != null) {
                selected.add(f);
                selected.addAll(f.getCalledFunctions(monitor));
            } else {
                ReferenceIterator refs = currentProgram.getReferenceManager().getReferencesTo(toAddr(args[i]));
                while (refs.hasNext()) {
                    Function caller = fm.getFunctionContaining(refs.next().getFromAddress());
                    if (caller != null) selected.add(caller);
                }
            }
        }
        if (currentProgram.getName().equals("supercan.exe")) {
            for (String address : new String[]{"00401000", "004012c9", "004010e9"}) {
                Function f = fm.getFunctionContaining(toAddr(address));
                if (f != null) selected.add(f);
            }
        }
        try(PrintWriter w=writer(out.resolve("functions.jsonl")); PrintWriter graph=writer(out.resolve("callgraph.jsonl"))) {
            FunctionIterator it=fm.getFunctions(true);
            while(it.hasNext() && !monitor.isCancelled()) {
                Function f=it.next();
                Map<String,Object> review = reviews.get(currentProgram.getName()+":"+hex(f.getEntryPoint()));
                if (review != null) {
                    if (f.getName().startsWith("FUN_"))
                        f.setName((String)review.get("reconstructed_name"), SourceType.USER_DEFINED);
                    f.setComment(review.get("confidence")+": "+review.get("purpose")+
                        "\nReviewed signature is a candidate ABI, not recovered source: "+review.get("reviewed_signature"));
                    selected.add(f);
                }
                List<String> callers=new ArrayList<>(), callees=new ArrayList<>();
                for(Function a:f.getCallingFunctions(monitor)) callers.add(hex(a.getEntryPoint()));
                for(Function b:f.getCalledFunctions(monitor)) {
                    callees.add(hex(b.getEntryPoint()));
                    graph.println(json.toJson(row("caller",hex(f.getEntryPoint()),"callee",hex(b.getEntryPoint()),"callee_name",b.getName())));
                }
                List<Map<String,Object>> parameters=new ArrayList<>();
                for(Parameter p:f.getParameters()) parameters.add(row("name",p.getName(),"type",p.getDataType().toString(),"storage",p.getVariableStorage().toString()));
                Map<String,Object> record = row("binary",currentProgram.getName(),"original_address",hex(f.getEntryPoint()),"reconstructed_name",f.getName(),"purpose","Not reviewed; auto-analysis only", "signature",f.getSignature().toString(),"parameters",parameters,"return_type",f.getReturnType().toString(),"known_callers",callers,"known_callees",callees,"confidence","UNKNOWN","native_equivalent","Not implemented","thunk",f.isThunk(),"external",f.isExternal(),"calling_convention",f.getCallingConventionName());
                if (review != null) record.putAll(review);
                record.put("signature_confidence", "Candidate ABI; auto-analysis types may be incorrect");
                boolean decoded=currentProgram.getName().equals("supercan-overlay.bin");
                record.put("address_space", decoded ? "decoded_image_offset; dynamic runtime base unknown" : "preferred PE virtual address");
                if(decoded && f.getSymbol().getSource()==SourceType.USER_DEFINED)
                    record.put("name_confidence", "CONFIRMED original compiled symbol");
                w.println(json.toJson(record));
                if(f.getName().matches("(?i).*engine_(open|frame|close).*")) {
                    selected.add(f);
                    selected.addAll(f.getCalledFunctions(monitor));
                }
                if (f.getName().equals("Direct3DCreate9"))
                    selected.addAll(f.getCallingFunctions(monitor));
            }
        }
        try(PrintWriter w=writer(out.resolve("symbols.jsonl"));PrintWriter imports=writer(out.resolve("imports.jsonl"))) {
            SymbolIterator it=currentProgram.getSymbolTable().getAllSymbols(true);
            while(it.hasNext()) {
                Symbol s=it.next();
                String line=json.toJson(row("address",hex(s.getAddress()),"name",s.getName(true),"type",s.getSymbolType().toString(),"external",s.isExternal(),"source",s.getSource().toString()));
                w.println(line); if(s.isExternal()) imports.println(line);
            }
        }
        try(PrintWriter strings=writer(out.resolve("strings.jsonl"));PrintWriter xrefs=writer(out.resolve("xrefs.jsonl"))) {
            DataIterator it=currentProgram.getListing().getDefinedData(true);
            while(it.hasNext()) {
                Data d=it.next(); Object value=d.getValue();
                if(!(value instanceof String)) continue;
                String text=(String)value;
                List<Map<String,Object>> refs=new ArrayList<>();
                ReferenceIterator ri=currentProgram.getReferenceManager().getReferencesTo(d.getAddress());
                boolean interesting=text.matches("(?is).*(\\bWRS[234]?\\b|\\bWDF[0-9]?\\b|Direct3DCreate9|d3d9\\.dll|acknex\\.wdf|\\.wdl|\\.wmb|\\.mdl|\\bscript\\b|bytecode).*" );
                while(ri.hasNext()) {
                    Reference r=ri.next(); Function f=fm.getFunctionContaining(r.getFromAddress());
                    Map<String,Object> reference=row("from",hex(r.getFromAddress()),"to",hex(r.getToAddress()),"type",r.getReferenceType().toString(),"function",f==null?null:hex(f.getEntryPoint()));
                    refs.add(reference);
                    if(interesting && f!=null) selected.add(f);
                }
                strings.println(json.toJson(row("address",hex(d.getAddress()),"length",d.getLength(),"value",text,"references",refs)));
            }
            AddressIterator sources = currentProgram.getReferenceManager().getReferenceSourceIterator(currentProgram.getMemory(), true);
            while (sources.hasNext()) {
                Address address = sources.next();
                Function f = fm.getFunctionContaining(address);
                for (Reference r : currentProgram.getReferenceManager().getReferencesFrom(address)) {
                    xrefs.println(json.toJson(row("from",hex(r.getFromAddress()),"to",hex(r.getToAddress()),"type",r.getReferenceType().toString(),"function",f==null?null:hex(f.getEntryPoint()))));
                }
            }
        }
        selected.removeIf(Function::isExternal);
        DecompInterface decompiler=new DecompInterface();
        decompiler.toggleSyntaxTree(false); // Only C is exported; avoid the unused HighFunction response tree.
        decompiler.openProgram(currentProgram);
        Map<String,Map> indexRecords = new TreeMap<>();
        Path indexPath=out.resolve("decompilation-index.jsonl");
        if(Files.exists(indexPath)) for(String line:Files.readAllLines(indexPath)) {
            Map entry=json.fromJson(line,Map.class);
            indexRecords.put((String)entry.get("address"),entry);
        }
        for(Iterator<Map.Entry<String,Map>> entries=indexRecords.entrySet().iterator();entries.hasNext();) {
            Map.Entry<String,Map> entry=entries.next();
            if(fm.getFunctionAt(toAddr(entry.getKey()))==null) {
                Files.deleteIfExists(out.resolve("decompiled").resolve(entry.getKey()+".c"));
                entries.remove(); // Reclaimed default fragments are not independent original functions.
            }
        }
        try(java.util.stream.Stream<Path> existing=Files.list(out.resolve("decompiled"))) {
            existing.filter(p->p.toString().endsWith(".c")).forEach(p->{
                String address=p.getFileName().toString().replace(".c","");
                Function f=fm.getFunctionAt(toAddr(address));
                if(f!=null && !indexRecords.containsKey(address))
                    indexRecords.put(address,row("address",address,"name",f.getName(),"success",true,"error","","file","decompiled/"+p.getFileName()));
            });
        }
        try {
            for(Function f:selected) {
                if(monitor.isCancelled()) break;
                int timeoutSeconds=f.getBody().getNumAddresses()>65536 ? 600 : 45;
                DecompileResults result=decompiler.decompileFunction(f,timeoutSeconds,monitor);
                String filename=hex(f.getEntryPoint())+".c";
                indexRecords.put(hex(f.getEntryPoint()),row("address",hex(f.getEntryPoint()),"name",f.getName(),"success",result.decompileCompleted(),"error",result.getErrorMessage(),"file","decompiled/"+filename,"timeout_seconds",timeoutSeconds,"body_owned_bytes",f.getBody().getNumAddresses()));
                Path destination=out.resolve("decompiled").resolve(filename);
                if(result.decompileCompleted()) Files.writeString(destination,result.getDecompiledFunction().getC(),StandardCharsets.UTF_8);
                else Files.deleteIfExists(destination); // A failed fresh attempt must not expose stale partial pseudocode.
            }
        } finally { decompiler.dispose(); }
        try(PrintWriter index=writer(indexPath)) {
            for(Map entry:indexRecords.values()) index.println(json.toJson(entry));
        }
        try(PrintWriter database=writer(Paths.get(args[0]).resolve("function-database.jsonl"));
            java.util.stream.Stream<Path> programs=Files.list(Paths.get(args[0]))) {
            for(Path program:(Iterable<Path>)programs.filter(Files::isDirectory).sorted()::iterator) {
                Path functions=program.resolve("functions.jsonl");
                if(Files.exists(functions)) for(String line:Files.readAllLines(functions)) database.println(line);
            }
        }
        println("Evidence written to " + out + "; selected decompilations: " + selected.size());
    }
}
