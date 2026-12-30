import ghidra.program.model.address.*;
import ghidra.program.model.symbol.SourceType;
import java.nio.file.*;

/** Create the functions of an entries file ("start end compiler [name]" per line), passed as @PATH, with exactly those
 *  bodies. Ghidra's own search for function starts is off: the file is the catalogue. */
public class TcSetup extends TcBase {
    static final String TAG = "catalogued";

    @Override public void run() throws Exception {
        for (String option : new String[] {"Function Start Search", "Aggressive Instruction Finder", "Shared Return Calls",
                "Non-Returning Functions - Discovered"})     // a wrong guess there clears the functions after the call
            if (getCurrentAnalysisOptionsAndValues(currentProgram).containsKey(option))
                setAnalysisOption(currentProgram,option,"false");
        int made = 0, failed = 0;
        for (String arg : getScriptArgs()) {
            if (!arg.startsWith("@")) continue;
            for (String line : Files.readAllLines(Path.of(arg.substring(1)))) {
                String[] part = line.trim().split("\\s+");
                if (part.length < 2) continue;
                monitor.checkCancelled();
                Address start = toAddr(Long.parseLong(part[0],16)), last = toAddr(Long.parseLong(part[1],16) - 1);
                var body = new AddressSet(start,last);
                disassemble(start);
                var old = getFunctionAt(start);
                if (old != null) currentProgram.getFunctionManager().removeFunction(start);
                try {
                    String name = part.length > 3 ? part[3] : "fn_" + part[0];
                    var fn = currentProgram.getFunctionManager().createFunction(name,start,body,SourceType.IMPORTED);
                    fn.addTag(TAG);
                    createBookmark(start,TAG,part[1]);
                    made++;
                } catch (ghidra.program.database.function.OverlappingFunctionException error) {
                    println("overlaps: " + line);
                    failed++;
                }
            }
        }
        println("TcSetup: " + made + " functions made, " + failed + " refused");
        if (failed > 0) throw new IllegalArgumentException(failed + " catalogue entries overlap");
    }
}
