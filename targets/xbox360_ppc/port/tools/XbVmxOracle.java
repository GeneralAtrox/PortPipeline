// Drive the repository's independent VMX executor without loading a title or Ghidra.
import java.io.*;
import java.util.*;

public class XbVmxOracle implements TcVmx.Mem {
    final byte[] data = new byte[16];
    public byte[] read(long p, int n) {
        byte[] result = new byte[n];
        System.arraycopy(data, (int)p, result, 0, n);
        return result;
    }
    public void write(long p, byte[] bytes) {
        System.arraycopy(bytes, 0, data, (int)p, bytes.length);
    }

    static final int[] EDGE = {
        0, 0x80000000, 1, 0x80000001, 0x007fffff, 0x807fffff, 0x00800000, 0x80800000,
        0x7f800000, 0xff800000, 0x7fc12345, 0xff812345, 0x7f7fffff, 0xff7fffff,
        0x3f800000, 0xbf800000, 0xffffffff, 0x7fffffff, 0x80007fff, 0x7f80817f,
        0x4f000000, 0x4f800000, 0xcf000000, 0x3f000000, 0x00800001, 0x00010203
    };

    public static void main(String[] args) throws IOException {
        var cpu = new TcVmx();
        var mem = new XbVmxOracle();
        var rng = new Random(0x360144L);
        var op = new TcVmx.Op();
        op.va = op.vs = 1; op.vb = 2; op.vc = 3; op.vd = 4; op.rb = 5; op.ra = 0;
        long[] gpr = new long[32];
        int[] d = new int[4];
        int exact = 0;
        try (var out = new DataOutputStream(new BufferedOutputStream(new FileOutputStream("cases.bin")))) {
            for (int i = 0; i < Integer.parseInt(args[0]); ++i) {
                cpu.v[4] = d;
                for (int r = 1; r <= 4; ++r) {
                    for (int j = 0; j < 4; ++j) {
                        int x = i < 1024 ? EDGE[rng.nextInt(EDGE.length)] : rng.nextInt();
                        cpu.v[r][j] = x;
                        out.writeInt(Integer.reverseBytes(x));
                    }
                }
                op.uimm = i & 31; op.perm = i & 255; op.sh = i & 15;
                op.z = (i >> 4) & 3; op.mask = (i >> 6) & 3; op.simm = (i & 31) - 16;
                gpr[5] = i & 15;
                for (int k = 1; k < args.length; ++k) {
                    op.mn = args[k];
                    op.imm = op.mn.contains("d3d") ? i % 6 : i & 15;
                    cpu.v[4] = d.clone();
                    for (int j = 0; j < 16; ++j)
                        mem.data[j] = (byte)(d[j/4] >>> (24-8*(j%4)));
                    try {
                        cpu.exec(op, gpr, mem);
                    } catch (RuntimeException e) {
                        // Unconfirmed on hardware. Compare with the independent exact
                        // mathematical result and report these cases separately.
                        if (!e.getMessage().startsWith("vmsum unconfirmed case")) throw e;
                        ++exact;
                        Arrays.fill(cpu.v[4], TcVmxFloat.dotExact(cpu.v[1], cpu.v[2], op.mn.charAt(5)-'0'));
                    }
                    if (op.mn.startsWith("st")) out.write(mem.data);
                    else for (int word : cpu.v[4]) out.writeInt(Integer.reverseBytes(word));
                }
            }
        }
        System.out.println("dotExact model-only rows: " + exact);
    }
}
