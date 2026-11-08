// Seed original lite-C function names from the supplied decoded overlay. No execution or relocking.
// Addresses are decoded-image offsets, NOT original runtime VAs: this image is dynamically allocated.
// @category SuperCan
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import com.google.gson.Gson;

public class RecoverOverlay extends GhidraScript {
    long u32(long offset) throws Exception {
        return Integer.toUnsignedLong(currentProgram.getMemory().getInt(toAddr(offset)));
    }
    public void run() throws Exception {
        String[] args=getScriptArgs();
        if(args.length!=1) throw new IllegalArgumentException("OUTPUT required");
        long end=currentProgram.getMemory().getMaxAddress().getOffset()+1;
        if(end!=10645504 || currentProgram.getMemory().getByte(toAddr(0))!=(byte)0xe9)
            throw new IllegalArgumentException("expected reference decoded image at base zero");
        long data=u32(5), code=u32(13), table=u32(29), tableEnd=table+u32(33);
        if(data>=end || code>=end || tableEnd>end) throw new IllegalArgumentException("invalid image regions");
        List<long[]> records=new ArrayList<>();
        long cursor=table;
        while(cursor+8<=tableEnd && u32(cursor)!=0) {
            records.add(new long[]{u32(cursor),u32(cursor+4)});
            cursor+=8;
        }
        if(cursor+8>tableEnd) throw new IllegalArgumentException("missing function sentinel");
        cursor+=8;
        List<Map<String,Object>> exported=new ArrayList<>();
        for(long[] record:records) {
            StringBuilder name=new StringBuilder();
            while(cursor<tableEnd) {
                byte value=currentProgram.getMemory().getByte(toAddr(cursor++));
                if(value==0) break;
                if(value<32 || value>126) throw new IllegalArgumentException("non-ASCII function name");
                name.append((char)value);
            }
            if(data+record[1]+4>code) throw new IllegalArgumentException("function slot outside data");
            long offset=code+u32(data+record[1]);
            if(offset<code || offset>=u32(21)) throw new IllegalArgumentException("function outside code region");
            Address address=toAddr(offset);
            disassemble(address);
            Function f=getFunctionAt(address);
            if(f==null) f=createFunction(address,name.toString());
            else f.setName(name.toString(),SourceType.USER_DEFINED);
            if(f!=null) f.setComment("CONFIRMED original compiled symbol; address is decoded-image offset, dynamic runtime base unknown. ABI/purpose not yet reviewed.");
            Map<String,Object> row=new LinkedHashMap<>();
            row.put("name",name.toString());row.put("decoded_image_offset",String.format("%08x",offset));
            row.put("code_relative_offset",String.format("%08x",offset-code));
            row.put("function_pointer_slot",String.format("%08x",data+record[1]));
            row.put("opaque_record_field",record[0]);row.put("name_confidence","CONFIRMED");
            row.put("runtime_address_confidence","UNKNOWN; loader dynamically allocates image");
            exported.add(row);
        }
        if(cursor!=tableEnd) throw new IllegalArgumentException("function names do not consume declared table");
        Path out=Paths.get(args[0]);Files.createDirectories(out);
        Files.writeString(out.resolve("compiled-functions.json"),new Gson().toJson(exported)+"\n",StandardCharsets.UTF_8);
        println("Seeded original compiled functions: "+exported.size()+"; code begins "+Long.toHexString(code));
    }
}
