import java.util.*;

public abstract class TcInputs extends TcBase {
    public long[] makeVec(int index) {
        long[] r = new long[32];
        for (int i=1; i<32; i++) r[i] = rnd.nextInt();
        for (int j=4; j<12; j++) r[j] = 0x80701000 + (j-4)*0x4000 + 8*(index & 31);
        r[29] = 0x80700000;
        r[31] = 0x80fffff0;
        return r;
    }
}
