import ghidra.program.model.lang.Language;
import ghidra.pcode.emu.*;
import ghidra.program.model.address.AddressSpace;
import ghidra.program.model.pcode.PcodeOp;
import java.util.TreeMap;
import java.nio.file.*;
import java.util.HexFormat;
import java.io.*;

public class TcOracle extends TcBase {
    static final class Trace implements PcodeEmulationCallbacks<byte[]> {
        final TreeMap<Long,Byte> writes = new TreeMap<>();
        final StringBuilder events = new StringBuilder();
        int calls;

        static long physical(byte[] address) {
            long a = 0;
            for (byte b : address) a = (a<<8) | (b&255);
            return a & 0x1fffffff;
        }

        @Override public void afterStore(PcodeThread<byte[]> thread, PcodeOp op, AddressSpace space,
                                         byte[] address, int size, byte[] value) {
            long a = physical(address);
            for (int i=0; i<size; i++) writes.put(a+i,value[i]);
            if (a>=0x800000) events.append(" W"+Long.toHexString(a)+"="+HexFormat.of().formatHex(value));
        }

        @Override public void afterLoad(PcodeThread<byte[]> thread, PcodeOp op, AddressSpace space,
                                        byte[] address, int size, byte[] value) {
            long a = physical(address);
            if (a>=0x800000) events.append(" R"+Long.toHexString(a)+"="+HexFormat.of().formatHex(value));
        }

        void mock(State state) {
            events.append(" C"+Long.toHexString(state.thread.getCounter().getOffset()));
            for (int j=4; j<12; j++) events.append(","+Long.toHexString(state.read(GPR[j])));
            for (String reg : new String[]{"f12_13","f14_15"}) events.append(","+Long.toHexString(state.read(reg)));
            state.write("v0",17L*++calls);
            state.pc(state.read("ra"));
        }

        String report() {
            StringBuilder buf = new StringBuilder();
            writes.forEach((a,b)->buf.append(" "+Long.toHexString(a)+"="+Integer.toHexString(b&255)));
            return buf.append(events).toString();
        }
    }

    static String execute(Language lang, String line) {
        String[] fields = line.split(" ");
        long pc = Long.parseLong(fields[0],16);
        byte[] code = HexFormat.of().parseHex(fields[1]);
        var trace = new Trace();
        var machine = new PcodeEmulator(lang,trace);
        var thread = machine.newThread();
        var state = new State(lang,thread);
        state.pc(pc);
        for (String reg : GPR) state.write(reg,0);
        for (int j=0;j<32;j++) state.write("f"+j,0);
        state.write("fcsr",0);
        thread.getState().setVar(thread.getCounter(),code.length,false,code);
        for (int i=2;i<fields.length;i++) {
            var pair = fields[i].split("=");
            if (pair[0].startsWith("@")) {
                var addr = lang.getDefaultSpace().getAddress(Long.parseLong(pair[0].substring(1),16));
                byte[] data = HexFormat.of().parseHex(pair[1]);
                thread.getState().setVar(addr,data.length,false,data);
            } else {
                state.write(pair[0],Long.parseUnsignedLong(pair[1],16));
                if (pair[0].equals("fcsr")) state.fcsr=(int)state.read("fcsr");
            }
        }
        int fuel = 4096;
        while (thread.getCounter().getOffset()>=pc && thread.getCounter().getOffset()<pc+code.length) {
            if (--fuel == 0) throw new IllegalStateException("p-code budget");
            long here = thread.getCounter().getOffset();
            int word = state.load((int)here);
            if (TcFixups.apply(state, word)) state.pc(here+4);
            else {
                thread.stepInstruction();
                if ((word>>>26)==3 || (word & 0xfc00003f)==9) trace.mock(state);
            }
        }
        return Long.toHexString(state.read("v0"))+" "+Long.toHexString(state.read("v1"))+" "+
               Long.toHexString(state.read("f0_1"))+" "+Long.toHexString(thread.getCounter().getOffset())+trace.report();
    }

    public static void batch(Language lang, Path input, Path output) throws IOException {
        try (var writer = Files.newBufferedWriter(output)) {
            for (String line : Files.readAllLines(input)) {
                writer.write(execute(lang,line));
                writer.newLine();
            }
        }
    }

    @Override public void run() throws Exception {
        batch(currentProgram.getLanguage(),Path.of(getScriptArgs()[0]),Path.of(getScriptArgs()[1]));
    }
}
