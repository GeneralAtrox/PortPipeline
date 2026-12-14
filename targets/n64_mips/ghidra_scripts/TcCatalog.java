import java.nio.file.*;
import java.util.*;
import com.google.gson.Gson;

public class TcCatalog extends TcBase {
    @Override public void run() throws Exception {
        String[] args = getScriptArgs();
        var list = new ArrayList<Map<String,Object>>();
        var listing = currentProgram.getListing();
        try (var ranges = Files.newBufferedWriter(Path.of(args[1]));
             var bodies = Files.newBufferedWriter(Path.of(args[2]))) {
            for (var fn : listing.getFunctions(true)) {
                monitor.checkCancelled();
                long entry = fn.getEntryPoint().getOffset();
                var flow = new TcFlow();
                for (var ins : listing.getInstructions(fn.getBody(),true)) flow.visit(ins);
                if (flow.count==0) continue;
                var row = new LinkedHashMap<String,Object>();
                row.put("addr","%08x".formatted(entry));
                row.put("name",fn.getName());
                row.put("size",fn.getBody().getNumAddresses());
                row.put("insns",flow.count);
                row.put("cyclo",1+flow.branches);
                row.put("fpu_special",flow.fp);
                row.put("fp_mode",flow.mode);
                row.put("jump_tables",flow.tables);
                row.put("indirect_calls",flow.indirect);
                row.put("callees",flow.calls.size());
                row.put("globals",flow.globals.size());
                row.put("live_in",flow.inputs);
                row.put("unaligned",flow.unaligned);
                row.put("cop0",flow.cop0);
                row.put("tlb",flow.tlb);
                list.add(row);
                for (var range : fn.getBody().getAddressRanges()) {
                    String span = "%08x %08x\n".formatted(range.getMinAddress().getOffset(),
                        range.getMaxAddress().getOffset()+1);
                    ranges.write(span);
                    bodies.write("%08x ".formatted(entry)+span);
                }
            }
        }
        Files.writeString(Path.of(args[0]),new Gson().toJson(Map.of("functions",list)));
    }
}
