// Repair evidenced x86 inline-double flow and the exact MSVC stack-probe helper.
// Listing/flow/function annotations only; no decoded image bytes are written.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.address.*;
import ghidra.program.model.data.DoubleDataType;
import ghidra.program.model.listing.*;
import ghidra.program.model.lang.InjectPayload;
import ghidra.program.model.pcode.*;
import ghidra.program.model.symbol.SourceType;
import java.nio.*;
import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;
import com.google.gson.*;

public class RepairInlineConstants extends GhidraScript {
    private static final long IMAGE_SIZE=10645504, CODE_START=0x2aaa61, CODE_END=0x5c02f2;
    private static final long CAMERA_CALL=0x40f229, PF_CALL=0x581385;
    private static final String IMAGE_SHA256=
        "964e8d7007d7c0bf715bb6b0e03316bd2975c46fdc1adb963e92d94359ea848d";
    private static final int[][] PATTERNS={
        {0xdb85,0xdc30,0xd99d}, {0xdb85,0xdc30,0xdd9d},
        {0xdb83,0xdc30,0xdd9d}, {0xdb83,0xdc30,0xd99d},
        {0xdd83,0xdc08,0xdb9d}, {0xdd85,0xdc08,0xdb9d},
        {0xd985,0xdc08,0xdb9d}, {0xd983,0xdc08,0xdb9d}
    };
    private static final int STACK_PROBE_LENGTH=47;
    private static final String STACK_PROBE_SHA256=
        "4be32df90e8e3db3f5eed0d31857bddd88255c7ed09ae57e0e20e4510124a255";
    private final NavigableMap<Long,String> originals=new TreeMap<>();
    private final NavigableMap<Long,JsonObject> descriptors=new TreeMap<>();
    private final Map<Long,Integer> matches=new LinkedHashMap<>();
    private final List<Map<String,Object>> restoredJumps=new ArrayList<>();

    private void applyStackProbe() throws Exception {
        // Digest of the 47 observed bytes at decoded-image offset 0x2aaa61; no executable bytes embedded.
        byte[] actual=new byte[STACK_PROBE_LENGTH];
        require(currentProgram.getMemory().getBytes(toAddr(CODE_START),actual)==actual.length &&
            HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(actual)).equals(STACK_PROBE_SHA256),
            "MSVC __chkstk helper digest differs");
        require(!originals.containsKey(CODE_START),"stack probe conflicts with original function metadata");
        require(currentProgram.getCompilerSpec().getPcodeInjectLibrary().getPayload(
            InjectPayload.CALLFIXUP_TYPE,"alloca_probe")!=null,"installed compiler spec lacks alloca_probe");
        Function probe=getFunctionAt(toAddr(CODE_START));
        require(probe!=null,"missing analyzed stack-probe function at code start");
        require(probe.getName().startsWith("FUN_") || probe.getName().equals("__chkstk"),
            "stack probe has a conflicting reviewed name");
        probe.setName("__chkstk",SourceType.USER_DEFINED);
        // Installed x86win.cspec: ESP = ESP + 4 - EAX; no custom injection.
        probe.setCallFixup("alloca_probe");
    }

    private String imageHash() throws Exception {
        MessageDigest digest=MessageDigest.getInstance("SHA-256");
        byte[] buffer=new byte[65536];
        for(long offset=0;offset<IMAGE_SIZE;) {
            monitor.checkCancelled();
            int n=(int)Math.min(buffer.length,IMAGE_SIZE-offset);
            if(currentProgram.getMemory().getBytes(toAddr(offset),buffer,0,n)!=n)
                throw new IllegalArgumentException("incomplete image memory");
            digest.update(buffer,0,n);offset+=n;
        }
        return HexFormat.of().formatHex(digest.digest());
    }

    private static int matchedPattern(byte[] code,int i) {
        if((code[i]&255)!=0xe8 || code[i+1]!=8 || code[i+2]!=0 ||
            code[i+3]!=0 || code[i+4]!=0 || (code[i+13]&255)!=0x58) return -1;
        int load=((code[i+14]&255)<<8)|(code[i+15]&255);
        int arithmetic=((code[i+20]&255)<<8)|(code[i+21]&255);
        int store=((code[i+22]&255)<<8)|(code[i+23]&255);
        for(int p=0;p<PATTERNS.length;p++)
            if(load==PATTERNS[p][0] && arithmetic==PATTERNS[p][1] && store==PATTERNS[p][2]) return p;
        return -1;
    }

    private long protectedEnd(long entry) {
        // The inclusive coroutine resume-IP endpoint is not an instruction byte owned by this descriptor.
        long end=entry+descriptors.get(entry).get("code_extent_inclusive").getAsLong()-1;
        Long other=originals.higherKey(entry);
        return other==null?end:Math.min(end,other-1);
    }

    private void restoreDefaultJump(Instruction instruction,Address entry,AddressSet bounds) throws Exception {
        if(instruction.getFlowOverride()!=FlowOverride.CALL_RETURN) return;
        Address address=instruction.getAddress();
        int opcode=currentProgram.getMemory().getByte(address)&255;
        int second=opcode==0x0f?currentProgram.getMemory().getByte(address.add(1))&255:-1;
        boolean conditional=(opcode>=0x70 && opcode<=0x7f && instruction.getLength()==2) ||
            (opcode==0x0f && second>=0x80 && second<=0x8f && instruction.getLength()==6);
        if(!conditional && (opcode!=0xe9 || instruction.getLength()!=5) &&
            (opcode!=0xeb || instruction.getLength()!=2)) return;
        var defaultFlow=instruction.getPrototype().getFlowType(instruction.getInstructionContext());
        if(!defaultFlow.isJump() || defaultFlow.isConditional()!=conditional) return;
        Address[] targets=instruction.getDefaultFlows();
        if(targets==null || targets.length!=1 || !bounds.contains(targets[0]) ||
            originals.containsKey(targets[0].getOffset())) return;
        long displacement=instruction.getLength()==2?currentProgram.getMemory().getByte(address.add(1)):
            currentProgram.getMemory().getInt(address.add(opcode==0x0f?2:1));
        require(address.add(instruction.getLength()+displacement).equals(targets[0]),
            "raw relative branch disagrees with default flow at "+address);
        Address nativeFallThrough=instruction.getPrototype().getFallThrough(instruction.getInstructionContext());
        require(conditional?address.add(instruction.getLength()).equals(nativeFallThrough) &&
            bounds.contains(nativeFallThrough) && !originals.containsKey(nativeFallThrough.getOffset()):
            nativeFallThrough==null,"raw branch has unexpected/protected native fallthrough");
        Function helper=getFunctionAt(targets[0]);
        Function parent=getFunctionAt(entry);
        require(parent!=null && parent.getName().equals(originals.get(entry.getOffset())),
            "reviewed parent name differs before restoring raw JMP");
        Instruction targetInstruction=null;
        if(helper!=null) {
            if(!helper.getName().startsWith("FUN_") || helper.getSymbol().getSource()!=SourceType.DEFAULT) return;
            require(bounds.contains(helper.getBody()),"raw branch targets an unbounded autogenerated function");
        } else {
            // A prior merge can remove the FUN_ entry. Prove its destination in the existing native CFG instead.
            targetInstruction=getInstructionAt(targets[0]);
            Function owner=getFunctionContaining(targets[0]);
            if(targetInstruction==null || targetInstruction.getPcode(false).length==0 ||
                (owner!=null && !owner.equals(parent))) return;
            require(bounds.contains(targetInstruction.getMinAddress(),targetInstruction.getMaxAddress()),
                "raw branch CFG destination crosses descriptor/protected bounds");
        }
        PcodeOp[] raw=instruction.getPcode(false), previous=instruction.getPcode(true);
        instruction.setFlowOverride(FlowOverride.NONE);
        PcodeOp[] restored=instruction.getPcode(true);
        require(raw.length==restored.length,"restored raw JMP pcode length differs");
        int branches=0;
        for(int i=0;i<raw.length;i++) {
            require(raw[i].getOpcode()==restored[i].getOpcode() &&
                Objects.equals(raw[i].getOutput(),restored[i].getOutput()) &&
                Arrays.equals(raw[i].getInputs(),restored[i].getInputs()),"restored raw JMP pcode differs");
            if(raw[i].getOpcode()==(conditional?PcodeOp.CBRANCH:PcodeOp.BRANCH)) {
                branches++;
                require(raw[i].getInput(0).getAddress().equals(targets[0]),"raw JMP pcode target differs");
            }
        }
        require(branches==1 && instruction.getFlowType().isJump() &&
            instruction.getFlowType().isConditional()==conditional &&
            Objects.equals(instruction.getFallThrough(),nativeFallThrough) &&
            Arrays.equals(instruction.getFlows(),targets),"restored raw branch flow differs");
        Map<String,Object> evidence=new LinkedHashMap<>();
        evidence.put("instruction_address",address.toString());evidence.put("parent_entry",entry.toString());
        evidence.put("target_address",targets[0].toString());
        evidence.put("target_default_function",helper==null?null:helper.getName());
        evidence.put("target_provenance",helper==null?
            "Original-entry reachable raw native CFG branch to an existing instruction; no foreign function owner":
            "Bounded non-original DEFAULT-source FUN_ entry");
        if(targetInstruction!=null) evidence.put("target_existing_instruction_raw_pcode",pcodeText(targetInstruction.getPcode(false)));
        evidence.put("raw_opcode",opcode==0x0f?String.format("%02x%02x",opcode,second):String.format("%02x",opcode));
        evidence.put("instruction_length",instruction.getLength());evidence.put("conditional",conditional);
        evidence.put("native_fallthrough",nativeFallThrough==null?null:nativeFallThrough.toString());
        evidence.put("previous_flow_override","CALL_RETURN");evidence.put("restored_flow_override","NONE");
        evidence.put("raw_pcode",pcodeText(raw));evidence.put("previous_overridden_pcode",pcodeText(previous));
        evidence.put("restored_pcode",pcodeText(restored));evidence.put("raw_branch_pcode_preserved",true);
        restoredJumps.add(evidence);
    }

    private AddressSet executableFlow(Address entry,AddressSet bounds,boolean decodeFrontiers) throws Exception {
        AddressSet body=new AddressSet();
        Set<Address> visited=new HashSet<>();
        Deque<Address> pending=new ArrayDeque<>();
        pending.add(entry);
        AddressSet disassemblyBounds=decodeFrontiers?new AddressSet(bounds):null;
        if(decodeFrontiers) {
            // A later exact get-PC CALL must become an instruction before repair, not decode its inline data.
            for(long candidate:matches.keySet())
                if(bounds.contains(toAddr(candidate),toAddr(candidate+27)))
                    disassemblyBounds.delete(toAddr(candidate+5),toAddr(candidate+12));
        }
        while(!pending.isEmpty()) {
            monitor.checkCancelled();
            Address address=pending.removeFirst();
            if(!bounds.contains(address) || !visited.add(address)) continue;
            Instruction instruction=getInstructionAt(address);
            if(instruction==null && decodeFrontiers &&
                currentProgram.getListing().getUndefinedDataAt(address)!=null) {
                // Existing-entry disassembly is a no-op; seed only an undefined frontier reached from that entry.
                DisassembleCommand command=new DisassembleCommand(address,disassemblyBounds,true);
                command.enableCodeAnalysis(false);
                require(command.applyTo(currentProgram,monitor),
                    "cannot disassemble descriptor-bounded executable frontier at "+address);
                instruction=getInstructionAt(address);
                require(instruction!=null,"frontier did not become an executable instruction at "+address);
            }
            if(instruction==null) continue;
            require(bounds.contains(instruction.getMinAddress(),instruction.getMaxAddress()),
                "executable instruction crosses descriptor/protected bounds at "+address);
            body.add(instruction.getMinAddress(),instruction.getMaxAddress());
            restoreDefaultJump(instruction,entry,bounds);
            // Resume this exact inline CALL only after its validated BRANCH override is installed.
            if(matches.containsKey(address.getOffset()) && instruction.getFlowType().isCall()) continue;
            Address fallThrough=instruction.getFallThrough();
            if(fallThrough!=null) pending.add(fallThrough);
            if(instruction.getFlowType().isJump())
                for(Address target:instruction.getFlows()) pending.add(target);
        }
        return body;
    }

    private void requireOriginalNames() {
        for(Map.Entry<Long,String> original:originals.entrySet()) {
            Function function=getFunctionAt(toAddr(original.getKey()));
            require(function!=null && function.getName().equals(original.getValue()),
                "missing/conflicting reviewed original function "+original.getValue());
        }
    }

    private void require(boolean condition,String message) {
        if(!condition) throw new IllegalArgumentException(message);
    }

    private void checkClearBoundary(Address start,Address end) {
        // clearCodeUnits expands to whole intersecting units: never clear outside these eight bytes.
        for(Address at=start;at.compareTo(end)<=0;) {
            CodeUnit unit=currentProgram.getListing().getCodeUnitContaining(at);
            if(unit==null) { at=at.add(1);continue; }
            require(unit.getMinAddress().compareTo(start)>=0 && unit.getMaxAddress().compareTo(end)<=0,
                "constant overlaps a code unit outside its eight bytes at "+at);
            at=unit.getMaxAddress().add(1);
        }
    }

    private List<String> pcodeText(PcodeOp[] operations) {
        List<String> text=new ArrayList<>();
        for(PcodeOp operation:operations) text.add(operation.toString());
        return text;
    }

    private void checkPcode(Instruction call,Address constant,Address target) {
        PcodeOp[] raw=call.getPcode(false), overridden=call.getPcode(true);
        require(raw.length==overridden.length,"flow override changed pcode length at "+call.getAddress());
        Address esp=currentProgram.getRegister("ESP").getAddress();
        boolean subtract=false, returnAddressStore=false;
        Map<Varnode,Long> copiedConstants=new HashMap<>();
        int branches=0;
        for(int i=0;i<raw.length;i++) {
            PcodeOp a=raw[i], b=overridden[i];
            int expected=a.getOpcode();
            if(expected==PcodeOp.CALL) {
                expected=PcodeOp.BRANCH;branches++;
                require(a.getInput(0).getAddress().equals(target),"unexpected raw CALL target");
            }
            require(b.getOpcode()==expected && Objects.equals(a.getOutput(),b.getOutput()) &&
                Arrays.equals(a.getInputs(),b.getInputs()),"flow override changed non-flow semantics at "+call.getAddress());
            if(a.getOpcode()==PcodeOp.INT_SUB && a.getOutput()!=null &&
                a.getOutput().getAddress().equals(esp) && a.getOutput().getSize()==4 &&
                a.getInput(0).getAddress().equals(esp) && a.getInput(1).isConstant() &&
                a.getInput(1).getOffset()==4) subtract=true;
            if(a.getOpcode()==PcodeOp.COPY) {
                Varnode input=a.getInput(0);
                Long value=input.isConstant()?input.getOffset():copiedConstants.get(input);
                copiedConstants.remove(a.getOutput());
                if(value!=null) copiedConstants.put(a.getOutput(),value);
            }
            if(a.getOpcode()==PcodeOp.STORE && subtract && a.getInput(1).getAddress().equals(esp) &&
                a.getInput(1).getSize()==4 && a.getInput(2).getSize()==4) {
                Varnode input=a.getInput(2);
                Long value=input.isConstant()?input.getOffset():copiedConstants.get(input);
                if(value!=null && value==constant.getOffset()) returnAddressStore=true;
            }
        }
        require(branches==1 && subtract && returnAddressStore,
            "unproved x86 push-return-address semantics at "+call.getAddress());
        require(call.getFlowType().isJump() && call.getFallThrough()==null &&
            Arrays.equals(call.getFlows(),new Address[]{target}),"unexpected overridden instruction flow");
    }

    public void run() throws Exception {
        String[] args=getScriptArgs();
        require(args.length==3,"ORIGINAL_FUNCTIONS_JSON COMPILED_BINDINGS_JSON OUTPUT_DIRECTORY required");
        require(currentProgram.getName().equals("supercan-overlay.bin") &&
            currentProgram.getMemory().getMinAddress().getOffset()==0 &&
            currentProgram.getMemory().getMaxAddress().getOffset()+1==IMAGE_SIZE &&
            !currentProgram.getLanguage().isBigEndian() &&
            currentProgram.getLanguage().getLanguageDescription().getSize()==32 &&
            currentProgram.getRegister("ESP")!=null,"expected original little-endian x86 decoded image at base zero");
        require(Integer.toUnsignedLong(currentProgram.getMemory().getInt(toAddr(13)))==CODE_START &&
            Integer.toUnsignedLong(currentProgram.getMemory().getInt(toAddr(21)))==CODE_END,
            "unexpected decoded code region");
        JsonArray metadata=JsonParser.parseString(Files.readString(Paths.get(args[0]))).getAsJsonArray();
        require(metadata.size()==857,"expected all 857 original compiled function names");
        for(JsonElement item:metadata) {
            JsonObject row=item.getAsJsonObject();
            long address=Long.parseUnsignedLong(row.get("decoded_image_offset").getAsString(),16);
            require(address>=CODE_START && address<CODE_END &&
                originals.put(address,row.get("name").getAsString())==null,"invalid original function entry");
        }
        JsonObject bindings=JsonParser.parseString(Files.readString(Paths.get(args[1]))).getAsJsonObject();
        JsonObject image=bindings.getAsJsonObject("image");
        require(image.get("sha256").getAsString().equals(IMAGE_SHA256) &&
            image.get("size").getAsLong()==IMAGE_SIZE,"compiled bindings describe a different image");
        for(JsonElement item:bindings.getAsJsonArray("bindings")) {
            JsonObject row=item.getAsJsonObject();
            if(!row.get("kind").getAsString().equals("function")) continue;
            long entry=row.get("decoded_target_offset").getAsLong();
            long extent=row.get("code_extent_inclusive").getAsLong();
            long descriptor=row.get("descriptor_offset").getAsLong();
            require(row.get("name").getAsString().equals(originals.get(entry)) &&
                row.get("confidence").getAsString().equals("CONFIRMED") &&
                extent>0 && entry+extent<=CODE_END &&
                descriptor>=0 && descriptor+16<=IMAGE_SIZE &&
                row.getAsJsonArray("descriptor_source").size()>0 &&
                descriptors.put(entry,row)==null,"invalid/conflicting compiled function descriptor");
            require(Integer.toUnsignedLong(currentProgram.getMemory().getInt(toAddr(descriptor)))==extent,
                "compiled descriptor extent disagrees with image at "+toAddr(descriptor));
        }
        require(descriptors.size()==857 && descriptors.keySet().equals(originals.keySet()),
            "expected agreeing descriptors for all 857 original functions");
        requireOriginalNames();
        String before=imageHash();
        require(before.equals(IMAGE_SHA256),"unexpected decoded image SHA-256 before repair");
        byte[] code=new byte[(int)(CODE_END-CODE_START)];
        require(currentProgram.getMemory().getBytes(toAddr(CODE_START),code)==code.length,"incomplete code region");
        for(int i=0;i+28<=code.length;i++) {
            if((i&65535)==0) monitor.checkCancelled();
            int pattern=matchedPattern(code,i);
            if(pattern>=0) matches.put(CODE_START+i,pattern);
        }
        require(matches.containsKey(CAMERA_CALL),"known camera inline constant pattern missing");
        require(Objects.equals(matches.get(PF_CALL),4),"known pf inline constant dd83/dc08/db9d pattern missing");
        List<Map<String,Object>> repaired=new ArrayList<>(), skipped=new ArrayList<>();
        int transaction=currentProgram.startTransaction("Repair evidenced inline doubles");
        boolean success=false;
        try {
            applyStackProbe();
            Set<Long> handled=new HashSet<>();
            Map<Long,AddressSet> flows=new HashMap<>();
            boolean additional;
            do {
                additional=false;
                for(Map.Entry<Long,Integer> match:matches.entrySet()) {
                    monitor.checkCancelled();
                    long offset=match.getKey();
                    if(handled.contains(offset)) continue;
                    Address callAddress=toAddr(offset), constant=callAddress.add(5), target=callAddress.add(13);
                    Instruction call=getInstructionAt(callAddress);
                    if(call==null || call.getLength()!=5 || !call.getMnemonicString().equals("CALL")) continue;
                    Map.Entry<Long,String> original=originals.floorEntry(offset);
                    require(original!=null,"pattern precedes original function metadata");
                    long entry=original.getKey(), boundEnd=protectedEnd(entry)+1;
                    require(offset+28<=boundEnd && !originals.containsKey(target.getOffset()),
                        "pattern crosses descriptor/protected original function bounds at "+callAddress);
                    AddressSet bounds=new AddressSet(toAddr(entry),toAddr(boundEnd-1));
                    AddressSet existingFlow=flows.get(entry);
                    if(existingFlow==null) {
                        existingFlow=executableFlow(toAddr(entry),bounds,false);
                        flows.put(entry,existingFlow);
                    }
                    if(!existingFlow.contains(callAddress)) continue;
                    Function parent=getFunctionAt(toAddr(entry));
                    require(parent!=null && parent.getName().equals(original.getValue()),
                        "conflicting reviewed parent name before annotation write");
                    require(bounds.contains(parent.getBody()),"parent body crosses descriptor/protected bounds");
                    require(call.getFlowOverride()==FlowOverride.NONE || call.getFlowOverride()==FlowOverride.BRANCH,
                        "conflicting flow override at "+callAddress);
                    Function helper=getFunctionAt(target);
                    String removed=helper==null?null:helper.getName();
                    checkClearBoundary(constant,constant.add(7));
                    PcodeOp[] raw=call.getPcode(false);
                    call.setFlowOverride(FlowOverride.BRANCH);
                    checkPcode(call,constant,target);
                    currentProgram.getListing().clearCodeUnits(constant,constant.add(7),false,monitor);
                    createData(constant,DoubleDataType.dataType);
                    AddressSet body=executableFlow(toAddr(entry),bounds,true);
                    int[] lengths={1,6,2,6}, offsets={0,1,7,9};
                    String[] mnemonics=match.getValue()<4?
                        new String[]{"POP","FILD","FDIV","FSTP"}:new String[]{"POP","FLD","FMUL","FISTP"};
                    for(int i=0;i<offsets.length;i++) {
                        Instruction instruction=getInstructionAt(target.add(offsets[i]));
                        require(instruction!=null && instruction.getLength()==lengths[i] &&
                            instruction.getMnemonicString().equals(mnemonics[i]),
                            "unexpected exact-pattern continuation instruction at "+target.add(offsets[i]));
                    }
                    require(body.contains(callAddress,callAddress.add(4)) && body.contains(target,target.add(14)) &&
                        !body.intersects(constant,constant.add(7)),"repaired inline continuation is not executable parent flow");
                    List<Function> fragments=new ArrayList<>();
                    Iterator<Function> overlaps=currentProgram.getFunctionManager().getFunctionsOverlapping(body);
                    while(overlaps.hasNext()) {
                        Function fragment=overlaps.next();
                        if(fragment.equals(parent)) continue;
                        require(fragment.getBody().intersects(body) && bounds.contains(fragment.getBody()) &&
                            bounds.contains(fragment.getEntryPoint()) &&
                            !originals.containsKey(fragment.getEntryPoint().getOffset()) &&
                            fragment.getName().startsWith("FUN_") &&
                            fragment.getSymbol().getSource()==SourceType.DEFAULT,
                            "executable parent flow overlaps protected/unbounded function "+fragment.getName());
                        fragments.add(fragment);
                    }
                    List<Map<String,Object>> removedFragments=new ArrayList<>();
                    for(Function fragment:fragments) {
                        Map<String,Object> evidence=new LinkedHashMap<>();
                        evidence.put("entry",fragment.getEntryPoint().toString());
                        evidence.put("name",fragment.getName());
                        evidence.put("reason","DEFAULT FUN_ fragment actually overlapping descriptor-bounded original-entry executable flow");
                        removedFragments.add(evidence);
                        require(currentProgram.getFunctionManager().removeFunction(fragment.getEntryPoint()),
                            "cannot remove bounded autogenerated fragment");
                    }
                    require(parent.getName().equals(original.getValue()),"reviewed parent name changed before body write");
                    parent.setBody(body);
                    flows.put(entry,body);
                    int index=(int)(offset-CODE_START);
                    long bits=ByteBuffer.wrap(code,index+5,8).order(ByteOrder.LITTLE_ENDIAN).getLong();
                    double value=Double.longBitsToDouble(bits);
                    JsonObject descriptor=descriptors.get(entry);
                    long inclusiveEnd=entry+descriptor.get("code_extent_inclusive").getAsLong();
                    int[] pattern=PATTERNS[match.getValue()];
                    Map<String,Object> row=new LinkedHashMap<>();
                    row.put("call_address",callAddress.toString());row.put("constant_address",constant.toString());
                    row.put("target_address",target.toString());row.put("constant_length",8);
                    row.put("value",Double.isFinite(value)?(Object)value:Double.toString(value));
                    row.put("constant_bits_le",HexFormat.of().formatHex(Arrays.copyOfRange(code,index+5,index+13)));
                    row.put("parent_function",original.getValue());row.put("parent_entry",parent.getEntryPoint().toString());
                    row.put("parent_bound_end_exclusive",toAddr(boundEnd).toString());row.put("removed_function",removed);
                    row.put("matched_pattern",String.format("%04x/%04x/%04x",pattern[0],pattern[1],pattern[2]));
                    row.put("matched_mnemonics",mnemonics);
                    row.put("descriptor_offset",toAddr(descriptor.get("descriptor_offset").getAsLong()).toString());
                    row.put("descriptor_source",descriptor.getAsJsonArray("descriptor_source"));
                    row.put("descriptor_metadata_path",args[1]);
                    row.put("code_extent_inclusive",descriptor.get("code_extent_inclusive").getAsLong());
                    row.put("descriptor_end_inclusive",toAddr(inclusiveEnd).toString());
                    row.put("resume_lookup_endpoint_inclusive",toAddr(inclusiveEnd).toString());
                    row.put("descriptor_instruction_end_exclusive",toAddr(inclusiveEnd).toString());
                    row.put("body_end_exclusive",toAddr(boundEnd).toString());
                    row.put("removed_fragments",removedFragments);
                    row.put("flow_override","BRANCH");row.put("raw_pcode",pcodeText(raw));
                    row.put("overridden_pcode",pcodeText(call.getPcode(true)));
                    row.put("push_return_address_pcode_preserved",true);repaired.add(row);
                    handled.add(offset);additional=true;
                }
            } while(additional);
            for(long offset:matches.keySet()) {
                if(handled.contains(offset)) continue;
                Instruction call=getInstructionAt(toAddr(offset));
                Map<String,Object> skip=new LinkedHashMap<>();
                skip.put("call_address",toAddr(offset).toString());
                skip.put("reason",call==null || call.getLength()!=5 || !call.getMnemonicString().equals("CALL")?
                    "raw pattern is not an existing five-byte CALL instruction":
                    "existing CALL is not descriptor-bounded executable flow from an original entry");
                skipped.add(skip);
            }
            require(repaired.stream().anyMatch(row->row.get("call_address").equals(toAddr(CAMERA_CALL).toString())),
                "known camera CALL was not repaired");
            require(repaired.stream().anyMatch(row->row.get("call_address").equals(toAddr(PF_CALL).toString()) &&
                row.get("target_address").equals(toAddr(0x581392).toString()) &&
                row.get("matched_pattern").equals("dd83/dc08/db9d")),"known pf CALL was not repaired");
            requireOriginalNames();
            String after=imageHash();
            require(after.equals(IMAGE_SHA256) && before.equals(after),"decoded image bytes changed during annotation repair");
            Map<String,Object> report=new LinkedHashMap<>();
            report.put("image_sha256_before",before);report.put("image_sha256_after",after);
            report.put("image_bytes_unchanged",true);report.put("code_start",toAddr(CODE_START).toString());
            report.put("code_end_exclusive",toAddr(CODE_END).toString());
            Map<String,Object> stackProbe=new LinkedHashMap<>();
            stackProbe.put("address",toAddr(CODE_START).toString());stackProbe.put("name","__chkstk");
            stackProbe.put("call_fixup","alloca_probe");
            stackProbe.put("installed_pcode","ESP = ESP + 4 - EAX;");
            stackProbe.put("helper_length",STACK_PROBE_LENGTH);stackProbe.put("helper_sha256",STACK_PROBE_SHA256);
            stackProbe.put("digest_provenance","47 bytes observed in analysis/assets/supercan-overlay.bin at decoded offset 0x2aaa61");
            stackProbe.put("exact_helper_digest_validated",true);report.put("stack_probe",stackProbe);
            report.put("repaired",repaired);report.put("skipped",skipped);
            report.put("compiled_bindings_metadata",args[1]);report.put("validated_original_descriptors",descriptors.size());
            report.put("restored_default_jumps",restoredJumps);report.put("restored_default_jump_count",restoredJumps.size());
            Path output=Paths.get(args[2]);Files.createDirectories(output);
            Files.writeString(output.resolve("repaired-inline-constants.json"),new Gson().toJson(report)+"\n");
            success=true;
        } finally {
            currentProgram.endTransaction(transaction,success);
        }
        println("Repaired inline double idioms="+repaired.size()+", raw non-instruction matches skipped="+
            skipped.size()+"; decoded image SHA-256 unchanged");
    }
}
