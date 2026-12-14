import ghidra.app.script.GhidraScript;
import ghidra.program.model.lang.Language;
import ghidra.pcode.emu.PcodeThread;
import ghidra.pcode.exec.PcodeExecutorStatePiece.Reason;
import java.nio.ByteBuffer;

public abstract class TcBase extends GhidraScript {
    protected final java.util.Random rnd = new java.util.Random();
    static final String[] GPR = ("zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 " +
        "s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp s8 ra").split(" ");

    static class State {
        final Language lang;
        final PcodeThread<byte[]> thread;
        final long[] cp = new long[32];
        int fcsr;

        State(Language l, PcodeThread<byte[]> t) {
            lang = l;
            thread = t;
            cp[12] = 0x20000000;
            cp[15] = 0xb22;
        }

        long read(String name) {
            var reg = lang.getRegister(name);
            var buf = ByteBuffer.wrap(thread.getState().getVar(reg, Reason.INSPECT));
            return buf.remaining()==8 ? buf.getLong() : Integer.toUnsignedLong(buf.getInt());
        }

        void write(String name, long v) {
            var reg = lang.getRegister(name);
            thread.getState().setVar(reg, reg.getBitLength()==64 ?
                ByteBuffer.allocate(8).putLong(v).array() : ByteBuffer.allocate(4).putInt((int)v).array());
        }

        void pc(long pc) {
            thread.overrideCounter(lang.getDefaultSpace().getAddress(pc & 0xffffffffL));
        }

        int load(int addr) {
            var a = lang.getDefaultSpace().getAddress(Integer.toUnsignedLong(addr));
            return ByteBuffer.wrap(thread.getState().getVar(a,4,false,Reason.INSPECT)).getInt();
        }
    }
}
