import ghidra.app.plugin.assembler.*;
import ghidra.pcode.emu.PcodeEmulator;
import ghidra.pcode.exec.PcodeExecutorStatePiece.Reason;
import java.math.BigInteger;
import java.nio.file.*;
import java.util.*;

/** One instruction at a time through Ghidra's p-code, as evidence that shares nothing with the target's Python or C.
 *  Arguments: CASES OUT. A case is hex: word s t d hi lo sa; sa counts bytes, the language counts bits. Out: mnemonic, then s t d hi lo. */
public class TcPcode extends TcBase {
    private byte[] little(BigInteger v, int size) {
        byte[] out = new byte[size];
        for (int i=0; i<size; i++) out[i] = v.shiftRight(8*i).byteValue();
        return out;
    }

    private String hex(byte[] b) {
        var v = BigInteger.ZERO;
        for (int i=b.length-1; i>=0; i--) v = v.shiftLeft(8).or(BigInteger.valueOf(b[i] & 255));
        return v.toString(16);
    }

    @Override public void run() throws Exception {
        String[] args = getScriptArgs();
        var lang = currentProgram.getLanguage();
        var space = lang.getDefaultSpace();
        var out = new ArrayList<String>();
        var names = new TreeSet<String>();
        for (var r : lang.getRegisters())
            if (r.getBitLength() == 128 || r.getName().toLowerCase().matches("hi.*|lo.*|sa.*")) names.add(r.getName() + ":" + r.getBitLength());
        out.add("# " + names);
        for (String line : Files.readAllLines(Path.of(args[0]))) {
            monitor.checkCancelled();
            String[] f = line.split(" ");
            long word = Long.parseLong(f[0],16);
            int s = (int)(word >> 21 & 31), t = (int)(word >> 16 & 31), d = (int)(word >> 11 & 31);
            var emulator = new PcodeEmulator(lang);
            var thread = emulator.newThread();
            var at = space.getAddress(0x100000);
            emulator.getSharedState().setVar(at,8,false,little(BigInteger.valueOf(word),8));
            String[] regs = {wide(s),wide(t),wide(d),"hi_qw","lo_qw"};
            try {
                for (int i=4; i>=0; i--) {
                    if (i < 3 && regs[i].equals(wide(0))) continue;
                    var reg = lang.getRegister(regs[i]);
                    thread.getState().setVar(reg,little(new BigInteger(f[1+i],16),reg.getNumBytes()));
                }
                var sa = lang.getRegister("fsa");
                if (sa != null) thread.getState().setVar(sa,little(new BigInteger(f[6],16).shiftLeft(3),sa.getNumBytes()));
                thread.overrideCounter(at);
                thread.stepInstruction();
                var text = new StringBuilder(thread.getInstruction() == null ? "?" : thread.getInstruction().getMnemonicString());
                for (String name : regs)
                    text.append(' ').append(hex(thread.getState().getVar(lang.getRegister(name),Reason.INSPECT)));
                out.add(text.toString());
            } catch (Exception error) {
                out.add("! " + error.getClass().getSimpleName() + " " + String.valueOf(error.getMessage()).split("\n")[0]);
            }
        }
        Files.write(Path.of(args[1]),out);
    }

    private String wide(int i) { return GPR[i] + "_qw"; }
}
