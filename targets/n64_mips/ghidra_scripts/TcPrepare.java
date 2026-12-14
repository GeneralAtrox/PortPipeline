import java.nio.file.*;
import java.util.*;

/** Independent Ghidra register oracle, for comparison with n64ref on bounded leaf functions. */
public class TcPrepare extends TcInputs {
    @Override public void run() throws Exception {
        var args = getScriptArgs();
        var entry = toAddr(Long.parseLong(args[0],16));
        var fn = getFunctionAt(entry);
        if (fn==null || !fn.getBody().getMinAddress().equals(entry))
            throw new IllegalArgumentException("expected entry");
        var length = Math.toIntExact(fn.getBody().getMaxAddress().subtract(entry)+1);
        byte[] code = getBytes(entry,length);
        int dev = Integer.parseInt(args[3]), hidden = Integer.parseInt(args[4]);
        rnd.setSeed(Long.parseLong(args[5]));
        var packet = Files.createDirectories(Path.of(args[1]));
        var work = Files.createDirectories(Path.of(args[2]));
        var lines = new ArrayList<String>();
        for (var ins : currentProgram.getListing().getInstructions(fn.getBody(),true))
            lines.add(ins.getAddress()+"  "+ins);
        Files.write(packet.resolve("asm.txt"),lines);
        try (var output = Files.newBufferedWriter(work.resolve("pcode.tsv"))) {
            for (int i=0;i<dev+hidden;i++) {
                monitor.checkCancelled();
                long[] regs = makeVec(i);
                var input = new StringBuilder(args[0]+" "+HexFormat.of().formatHex(code));
                for (int j=1;j<32;j++) input.append(" "+GPR[j]+"="+Long.toHexString(regs[j]));
                var result = TcOracle.execute(currentProgram.getLanguage(),input.toString());
                output.write((i<dev?"dev":"hidden")+"\t"+input+"\t"+result+"\n");
            }
        }
    }
}
