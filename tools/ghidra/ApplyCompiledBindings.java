// Apply evidenced names/frame metadata, never link or alter original image bytes.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.Undefined4DataType;
import ghidra.program.model.symbol.*;
import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;
import com.google.gson.*;

public class ApplyCompiledBindings extends GhidraScript {
    public void run() throws Exception {
        String[] args=getScriptArgs();
        if(args.length!=2) throw new IllegalArgumentException("BINDINGS_JSON OUTPUT_DIRECTORY required");
        JsonObject evidence=JsonParser.parseString(Files.readString(Paths.get(args[0]))).getAsJsonObject();
        long size=evidence.getAsJsonObject("image").get("size").getAsLong();
        if(!currentProgram.getName().equals("supercan-overlay.bin") ||
           currentProgram.getMemory().getMinAddress().getOffset()!=0 ||
           currentProgram.getMemory().getMaxAddress().getOffset()+1!=size)
            throw new IllegalArgumentException("expected original decoded image at analysis base zero");
        MessageDigest digest=MessageDigest.getInstance("SHA-256");
        byte[] buffer=new byte[65536];
        for(long offset=0;offset<size;) {
            int n=(int)Math.min(buffer.length,size-offset);
            if(currentProgram.getMemory().getBytes(toAddr(offset),buffer,0,n)!=n)
                throw new IllegalArgumentException("incomplete image memory");
            digest.update(buffer,0,n);offset+=n;
        }
        String actual=HexFormat.of().formatHex(digest.digest());
        if(!actual.equals(evidence.getAsJsonObject("image").get("sha256").getAsString()))
            throw new IllegalArgumentException("image hash differs from binding evidence");
        Set<Long> ambiguous=new HashSet<>();
        for(JsonElement e:evidence.getAsJsonArray("slot_collisions"))
            ambiguous.add(e.getAsJsonObject().get("decoded_slot_offset").getAsLong());
        List<Map<String,Object>> applied=new ArrayList<>();
        List<Map<String,Object>> calls=new ArrayList<>();
        Map<Long,JsonObject> imports=new HashMap<>();
        Map<String,JsonObject> originals=new HashMap<>();
        Map<String,Long> entries=Map.of("main",0x005bb0bdL,"can_tunel_player",0x0059a563L,
                                       "camera_path_loop",0x0040af48L);
        for(JsonElement e:evidence.getAsJsonArray("bindings")) {
            monitor.checkCancelled();
            JsonObject row=e.getAsJsonObject();
            long offset=row.get("decoded_slot_offset").getAsLong();
            if(offset<0 || offset+4>size) throw new IllegalArgumentException("binding slot outside image");
            if(ambiguous.contains(offset)) continue; // Preserve conflicting original import/data identities.
            Address address=toAddr(offset);
            String kind=row.get("kind").getAsString(), name=row.get("name").getAsString();
            String label="original_"+kind+"_"+name.replaceAll("[^A-Za-z0-9_]","_");
            createLabel(address,label,true,SourceType.USER_DEFINED);
            setEOLComment(address,"Original serialized binding; decoded-image offset, NOT runtime VA. "+row);
            Map<String,Object> annotation=new LinkedHashMap<>();
            annotation.put("decoded_slot_offset",String.format("%08x",offset));
            annotation.put("label",label);annotation.put("binding",row);applied.add(annotation);
            if(kind.equals("function")) {
                if(entries.containsKey(name) && originals.put(name,row)!=null)
                    throw new IllegalArgumentException("duplicate original function "+name);
                Function f=getFunctionAt(toAddr(row.get("decoded_target_offset").getAsLong()));
                if(f!=null) {
                    f.setComment("CONFIRMED original function and frame metadata. Incoming argument bytes="+
                        row.get("incoming_argument_bytes")+", snapshot/local frame bytes="+
                        row.get("local_frame_bytes")+". Semantic argument/return types UNKNOWN. Runtime base UNKNOWN.");
                    if(name.equals("camera_path_loop")) {
                        // Exact metadata/prologue copy ONE four-byte argument, not 42 inferred parameters.
                        if(row.get("incoming_argument_bytes").getAsInt()!=4)
                            throw new IllegalArgumentException("camera incoming ABI changed");
                        f.setCallingConvention("__cdecl");
                        f.replaceParameters(Function.FunctionUpdateType.DYNAMIC_STORAGE_ALL_PARAMS,true,
                            SourceType.USER_DEFINED,new ParameterImpl("compiled_argument_0",
                            Undefined4DataType.dataType,currentProgram));
                    }
                }
            }
            if(kind.equals("import") && imports.put(offset,row)!=null)
                throw new IllegalArgumentException("non-unique import slot "+offset);
        }
        if(originals.size()!=entries.size())
            throw new IllegalArgumentException("missing original PIC function evidence");
        byte[] word=new byte[4];
        if(currentProgram.getMemory().getBytes(toAddr(5),word)!=4)
            throw new IllegalArgumentException("missing original data header");
        long dataOffset=Integer.toUnsignedLong(le32(word,0));
        if(dataOffset!=0x45L ||
           dataOffset!=evidence.getAsJsonObject("header_fields").get("5").getAsLong())
            throw new IllegalArgumentException("original data base changed");
        byte[] prefix={(byte)0x55,(byte)0x53,(byte)0x56,(byte)0x57,(byte)0xe8,0,0,0,0,
                       (byte)0x58,(byte)0x8b,(byte)0xd8,(byte)0x81,(byte)0xeb};
        for(String name:List.of("main","can_tunel_player","camera_path_loop")) {
            JsonObject original=originals.get(name);
            long entry=entries.get(name), extent=original.get("code_extent_inclusive").getAsLong();
            if(original.get("decoded_target_offset").getAsLong()!=entry ||
               extent<18 || entry+extent>size)
                throw new IllegalArgumentException("original function range changed: "+name);
            byte[] prologue=new byte[18];
            if(currentProgram.getMemory().getBytes(toAddr(entry),prologue)!=prologue.length)
                throw new IllegalArgumentException("incomplete PIC prologue: "+name);
            for(int i=0;i<prefix.length;i++)
                if(prologue[i]!=prefix[i])
                    throw new IllegalArgumentException("original PIC prologue changed: "+name);
            long immediate=Integer.toUnsignedLong(le32(prologue,14));
            if(entry+9-immediate!=dataOffset)
                throw new IllegalArgumentException("original PIC data-base equation changed: "+name);
            long descriptor=original.get("descriptor_offset").getAsLong();
            if(descriptor<0 || descriptor+4>size ||
               currentProgram.getMemory().getBytes(toAddr(descriptor),word)!=4 ||
               Integer.toUnsignedLong(le32(word,0))!=extent)
                throw new IllegalArgumentException("original descriptor extent changed: "+name);
            String originalFunction=name;
            String proof=String.format("validated 55 53 56 57 E8 00000000 58 8BD8 81EB imm32; "+
                "entry 0x%08x + 9 - imm32 0x%08x = header[5] = 0x%08x",entry,immediate,dataOffset);
            // Descriptor accepts the next boundary inclusively for resume IPs, not call ownership.
            InstructionIterator instructions=currentProgram.getListing().getInstructions(
                new AddressSet(toAddr(entry),toAddr(entry+extent-1)),true);
            while(instructions.hasNext()) {
                monitor.checkCancelled();
                Instruction instruction=instructions.next();
                if(!instruction.getFlowType().isCall() ||
                   instruction.getAddress().getOffset()+instruction.getLength()>entry+extent) continue;
                byte[] bytes=instruction.getBytes();
                Instruction load=null;
                String callForm;
                int displacement;
                if(bytes.length==6 && bytes[0]==(byte)0xff && bytes[1]==(byte)0x93) {
                    displacement=le32(bytes,2);
                    callForm="CALL DWORD PTR [EBX+disp32]";
                } else if(bytes.length==2 && bytes[0]==(byte)0xff && bytes[1]==(byte)0xd0) {
                    load=currentProgram.getListing().getInstructionBefore(instruction.getAddress());
                    if(load==null || load.getLength()!=6 || load.getAddress().getOffset()<entry ||
                       !load.getMaxAddress().add(1).equals(instruction.getAddress())) continue;
                    byte[] loadBytes=load.getBytes();
                    if(loadBytes[0]!=(byte)0x8b || loadBytes[1]!=(byte)0x83) continue;
                    displacement=le32(loadBytes,2);
                    callForm="MOV EAX,[EBX+disp32]; adjacent CALL EAX";
                } else continue;
                long slot=dataOffset+displacement; // disp32 is signed.
                if(ambiguous.contains(slot)) continue;
                JsonObject imported=imports.get(slot);
                if(imported==null) continue; // Variables and other call forms are not import evidence.
                Map<String,Object> call=new LinkedHashMap<>();
                call.put("original_function",originalFunction);
                call.put("decoded_call_instruction",String.format("%08x",instruction.getAddress().getOffset()));
                if(load!=null)
                    call.put("decoded_load_instruction",String.format("%08x",load.getAddress().getOffset()));
                call.put("call_form",callForm);
                call.put("decoded_import_slot",String.format("%08x",slot));
                call.put("import_name",imported.get("name"));
                call.put("module",imported.get("module"));
                call.put("preferred_engine_target",imported.get("engine_target"));
                call.put("target_confidence",imported.get("target_confidence"));
                call.put("data_base_proof",proof);
                call.put("source","validated original PIC prologue and Ghidra call instruction");
                calls.add(call);
                setEOLComment(instruction.getAddress(),"CONFIRMED original "+callForm+"; "+
                    originalFunction+" -> "+imported.get("name")+" ("+imported.get("module")+")"+
                    "; preferred engine target="+imported.get("engine_target")+
                    "; target confidence="+imported.get("target_confidence")+
                    "; "+proof+"; static decoded offsets, NOT runtime execution.");
            }
        }
        Path out=Paths.get(args[1]);Files.createDirectories(out);
        Gson gson=new Gson();
        Files.writeString(out.resolve("applied-bindings.json"),gson.toJson(applied)+"\n");
        StringBuilder edges=new StringBuilder();for(Map<String,Object> call:calls) edges.append(gson.toJson(call)).append('\n');
        Files.writeString(out.resolve("indirect-callgraph.jsonl"),edges);
        println("Applied binding names="+applied.size()+", ambiguous slots skipped="+ambiguous.size()+
                ", confirmed PIC import calls="+calls.size()+
                "; coverage ONLY main/can_tunel_player/camera_path_loop existing Ghidra FF93 calls or"+
                " exact adjacent six-byte 8B83 MOV EAX,[EBX+disp32] and two-byte FFD0 CALL EAX"+
                " within exclusive descriptor ends; other call forms/functions outside coverage"+
                "; target confidence separate from confirmed CALL; static analysis only; image bytes unchanged");
    }

    private static int le32(byte[] bytes,int offset) {
        return (bytes[offset]&0xff) | ((bytes[offset+1]&0xff)<<8) |
               ((bytes[offset+2]&0xff)<<16) | ((bytes[offset+3]&0xff)<<24);
    }
}
