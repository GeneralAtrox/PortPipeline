import java.math.BigInteger;

/** Import a normalized main segment at its adjusted entry PC. */
public class TcSetup extends TcBase {
    @Override public void run() throws Exception {
        var memory = currentProgram.getMemory();
        var base = toAddr(0x80000000L);
        var entry = memory.getMinAddress();
        var end = memory.getMaxAddress();
        long before = entry.subtract(base);
        long after = 0x807fffffL - end.getOffset();
        if (before<0 || after<0) throw new IllegalArgumentException("main segment outside RDRAM");
        memory.getBlock(entry).setExecute(true);
        if (before>0) memory.createUninitializedBlock("low",base,before,false);
        if (after>0) memory.createUninitializedBlock("bss",end.add(1),after,false);
        memory.createByteMappedBlock("KSEG1",toAddr(0xa0000000L),base,0x800000L,false);
        for (String arg : getScriptArgs()) {
            if (arg.startsWith("gp:")) {
                var gp = currentProgram.getRegister("gp");
                currentProgram.getProgramContext().setValue(gp,entry,end,
                    new BigInteger(arg.substring(3).replace("0x",""),16));
            }
        }
        currentProgram.getSymbolTable().addExternalEntryPoint(entry);
        disassemble(entry);
        createFunction(entry,"entry");
    }
}
