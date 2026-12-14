/** Manual instruction boundaries where stock MIPS p-code differs from the VR4300. */
public final class TcFixups {
    static long convert(double x, int mode, boolean wide) {
        double y = switch(mode) {
            case 0 -> Math.rint(x);
            case 1 -> x < 0 ? Math.ceil(x) : Math.floor(x);
            case 2 -> Math.ceil(x);
            default -> Math.floor(x);
        };
        if (wide) return y >= -0x1p63 && y < 0x1p63 ? (long)y : Long.MAX_VALUE;
        return y >= -2147483648.0 && y < 2147483648.0 ? (int)y : Integer.MAX_VALUE;
    }

    static double flush(double x, boolean single, int fcsr) {
        double min = single ? Float.MIN_NORMAL : Double.MIN_NORMAL;
        return (fcsr & 0x1000000)!=0 && Math.abs(x)<min ? Math.copySign(0.0,x) : x;
    }

    static String fp(int index, boolean single) {
        return single ? "f"+index : "f"+index+"_"+(index+1);
    }

    static double readFp(TcBase.State state, int index, boolean single) {
        long bits = state.read(fp(index,single));
        return flush(single ? Float.intBitsToFloat((int)bits) : Double.longBitsToDouble(bits),
                     single,state.fcsr);
    }

    static boolean apply(TcBase.State state, int word) {
        int op = word >>> 26, s = word >>> 21 & 31, t = word >>> 16 & 31;
        int d = word >>> 11 & 31, h = word >>> 6 & 31, fn = word & 63;
        String rt = TcBase.GPR[t];
        if (op==17 && (s==16 || s==17) && fn<=4 && (state.fcsr & 0x1000000)!=0) {
            boolean single = s==16;
            double x = readFp(state,d,single), y = readFp(state,t,single);
            double result = switch(fn) {
                case 0 -> x+y;
                case 1 -> x-y;
                case 2 -> x*y;
                case 3 -> x/y;
                default -> Math.sqrt(x);
            };
            result = flush(single ? (float)result : result,single,state.fcsr);
            state.write(fp(h,single),single ? Float.floatToRawIntBits((float)result) :
                Double.doubleToRawLongBits(result));
        } else if (op==17 && (s==16 || s==17) && (fn==36 || fn==37 || fn>=8 && fn<=15)) {
            double x = s==16 ? Float.intBitsToFloat((int)state.read("f"+d)) :
                Double.longBitsToDouble(state.read("f"+d+"_"+(d+1)));
            boolean wide = fn==37 || fn<12;
            String dest = wide ? "f"+h+"_"+(h+1) : "f"+h;
            state.write(dest, convert(flush(x,s==16,state.fcsr), (fn>=36 ? state.fcsr : fn)&3,wide));
        } else if (op==17 && s==6 && d==31) {
            state.fcsr = (int)state.read(rt);
            state.write("fcsr",state.fcsr);
        } else if (op==17 && s==2) {
            if (t!=0) state.write(rt, d==31 ? state.fcsr : 0xa00);
        } else if (op==34 || op==38) {
            int addr = (int)state.read(TcBase.GPR[s]) + (short)word;
            int old = (int)state.read(rt), data = state.load(addr & ~3);
            int shift = 8*(op==34 ? addr&3 : 3-(addr&3));
            int value = op==34 ? data<<shift | old & ~(-1<<shift) : data>>>shift | old & ~(-1>>>shift);
            if (t!=0) state.write(rt,value);
        } else if (op==16 && (s==0 || s==1 || s==4 || s==5)) {
            if (s>=4) state.cp[d] = s==4 ? (int)state.read(rt) : state.read(rt);
            else if (t!=0) state.write(rt,s==0 ? (int)state.cp[d] : state.cp[d]);
        } else return false;
        return true;
    }
}
