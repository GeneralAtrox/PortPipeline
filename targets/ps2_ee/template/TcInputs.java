import java.util.*;

/** A project's own input rules for Ghidra scripts. The judge's vectors come from ee_compare.py. */
public abstract class TcInputs extends TcBase {
    public long[] makeVec(int index) {
        long[] r = new long[32];
        for (int i=1; i<32; i++) r[i] = rnd.nextInt();
        for (int j=4; j<12; j++) r[j] = 0x01000000 + (j-4)*0x4000 + 16*(index & 31);
        r[29] = 0x01f00000;
        r[31] = 0x01fffff0;
        return r;
    }
}
