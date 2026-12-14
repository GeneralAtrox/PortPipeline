/** Args are the jump, table, and entry count. Recover the input to a preceding scaled index. */
public class TcSwitchPass extends TcBase {
    @Override public void run() throws Exception {
        String[] args = getScriptArgs();
        var jump = getInstructionAt(toAddr(Long.parseLong(args[0],16)));
        var table = toAddr(Long.parseLong(args[1],16));
        int count = Integer.parseInt(args[2]);
        TcSwitchBody.attach(currentProgram,jump,table,count);
        int tracked = jump.getInt(0) >>> 21 & 31;
        var ins = jump.getPrevious();
        for (int i=0; ins!=null && i<16; ++i,ins=ins.getPrevious()) {
            int w = ins.getInt(0), op = w>>>26, t = w>>>16 & 31, d = w>>>11 & 31;
            if (op==35 && t==tracked) tracked = w>>>21 & 31;
            else if (op==0 && d==tracked && (w&63)==33) tracked = t;
            else if (op==0 && d==tracked && (w&2047)==128) {
                for (int k=0;k<count;k++) println("case "+GPR[t]+" "+k);
                break;
            }
        }
    }
}
