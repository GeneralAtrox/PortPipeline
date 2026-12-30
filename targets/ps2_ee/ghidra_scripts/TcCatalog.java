import ghidra.program.model.lang.Register;
import java.nio.file.*;
import java.util.*;
import com.google.gson.Gson;

/** catalog.json, code_ranges.txt and function_bodies.txt of the functions TcSetup made, with their given ends. */
public class TcCatalog extends TcBase {
    /** TcSetup's notes, one per catalogue entry: analysis can turn a function into a thunk, which loses its comment. */
    private List<ghidra.program.model.listing.Bookmark> marks() {
        var out = new ArrayList<ghidra.program.model.listing.Bookmark>();
        currentProgram.getBookmarkManager().getBookmarksIterator("Note").forEachRemaining(out::add);
        out.sort(Comparator.comparing(ghidra.program.model.listing.Bookmark::getAddress));
        return out;
    }

    @Override public void run() throws Exception {
        String[] args = getScriptArgs();
        var list = new ArrayList<Map<String,Object>>();
        var listing = currentProgram.getListing();
        try (var ranges = Files.newBufferedWriter(Path.of(args[1]));
             var bodies = Files.newBufferedWriter(Path.of(args[2]))) {
            for (var mark : marks()) {
                monitor.checkCancelled();
                if (!mark.getCategory().equals("catalogued")) continue;
                long start = mark.getAddress().getOffset(), end = Long.parseLong(mark.getComment(),16);
                var fn = getFunctionAt(mark.getAddress());
                int count = 0, branches = 0, fp = 0, vu = 0, mmi = 0, tables = 0, indirect = 0, system = 0;
                var calls = new TreeSet<Long>();
                var globals = new TreeSet<Long>();
                var inputs = new LinkedHashSet<String>();
                var written = new HashSet<String>();
                var body = new ghidra.program.model.address.AddressSet(toAddr(start),toAddr(end - 1));
                for (var ins : listing.getInstructions(body,true)) {
                    int w = ins.getInt(0), op = w >>> 26;
                    var flow = ins.getFlowType();
                    count++;
                    if (flow.isConditional()) branches++;
                    if (op == 17 || op == 49 || op == 57) fp++;
                    if (op == 18 || op == 54 || op == 62) vu++;
                    if (op == 28) mmi++;
                    if (op == 16 || op == 0 && (w & 63) == 12) system++;
                    if (op == 0 && (w & 63) == 9) indirect++;
                    if (op == 0 && (w & 63) == 8 && (w >>> 21 & 31) != 31) tables++;
                    if (flow.isCall()) for (var a : ins.getFlows()) calls.add(a.getOffset());
                    for (Object item : ins.getInputObjects())
                        if (item instanceof Register r && !written.contains(r.getName())
                                && r.getName().matches("a[0-3]|t[0-3]|f1[2-9]")) inputs.add(r.getName());
                    for (Object item : ins.getResultObjects())
                        if (item instanceof Register r) written.add(r.getName());
                    for (var ref : ins.getReferencesFrom())
                        if (ref.getReferenceType().isData() && ref.getToAddress().isMemoryAddress())
                            globals.add(ref.getToAddress().getOffset());
                }
                var row = new LinkedHashMap<String,Object>();
                row.put("addr","%08x".formatted(start));
                row.put("name",fn == null ? "fn_%08x".formatted(start) : fn.getName());
                row.put("size",end - start);
                row.put("insns",count);
                row.put("cyclo",1 + branches);
                row.put("fpu_special",fp);
                row.put("vu0",vu);
                row.put("mmi",mmi);
                row.put("jump_tables",tables);
                row.put("indirect_calls",indirect);
                row.put("callees",calls.size());
                row.put("globals",globals.size());
                row.put("live_in",inputs);
                row.put("cop0",system);
                list.add(row);
                ranges.write("%08x %08x\n".formatted(start,end));
                bodies.write("%08x %08x %08x\n".formatted(start,start,end));
            }
        }
        Files.writeString(Path.of(args[0]),new Gson().toJson(Map.of("functions",list)));
        println("TcCatalog: " + list.size() + " functions");
    }
}
