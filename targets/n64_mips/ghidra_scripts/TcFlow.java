import ghidra.program.model.listing.*;
import ghidra.program.model.lang.Register;
import java.util.*;

public final class TcFlow {
    final Set<String> inputs = new LinkedHashSet<>();
    final Set<String> written = new HashSet<>();
    final Set<Long> calls = new HashSet<>();
    final Set<Long> globals = new HashSet<>();
    int count, branches, indirect, fp, mode, tables, unaligned, cop0, tlb;

    public void visit(Instruction i) {
        String n = i.getMnemonicString().toLowerCase(Locale.ROOT);
        count++;
        var flow = i.getFlowType();
        if (flow.isConditional()) branches++;
        if (flow.isCall()) {
            if (flow.isComputed()) indirect++;
            for (var a : i.getFlows()) calls.add(a.getOffset());
        }
        if (flow.isJump() && flow.isComputed() && !flow.isTerminal()) tables++;
        if (n.contains(".") || n.endsWith("c1")) fp++;
        if (n.equals("ctc1") || n.equals("mtc0")) mode++;
        if (n.endsWith("c0") || n.equals("eret")) cop0++;
        if (n.startsWith("tlb")) tlb++;
        if (n.matches("[ls][wd][lr]")) unaligned++;
        for (Object obj : i.getInputObjects()) {
            if (obj instanceof Register r) {
                String reg = r.getName().replaceFirst("_(lo|hi)$","");
                if (!written.contains(reg) && reg.matches("a[0-3]|t[0-3]|f1[2-9](_1[3579])?"))
                    inputs.add(reg);
            }
        }
        for (Object obj : i.getResultObjects())
            if (obj instanceof Register r) written.add(r.getName().replaceFirst("_(lo|hi)$",""));
        for (var ref : i.getReferencesFrom())
            if (ref.getReferenceType().isData() && ref.getToAddress().isMemoryAddress())
                globals.add(ref.getToAddress().getOffset());
    }
}
