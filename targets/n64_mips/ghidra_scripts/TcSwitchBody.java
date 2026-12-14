import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;

/** Attach validated table entries, never stealing an existing function's body. */
public final class TcSwitchBody {
    public static void attach(Program program, Instruction jump, Address table, int count) throws Exception {
        var listing = program.getListing();
        var fn = listing.getFunctionContaining(jump.getAddress());
        if (fn==null || count<2 || count>4096 || !jump.getFlowType().isComputed())
            throw new IllegalArgumentException("invalid switch dispatch");
        var body = new AddressSet(fn.getBody());
        Address[] entries = new Address[count];
        for (int i=0; i<count; ++i) {
            int raw = program.getMemory().getInt(table.add(4L*i));
            var dest = table.getAddressSpace().getAddress(Integer.toUnsignedLong(raw));
            var owner = listing.getFunctionContaining(dest);
            if (listing.getInstructionAt(dest)==null || owner!=null && !owner.equals(fn))
                throw new IllegalArgumentException("case outside function");
            entries[i] = dest;
            var ins = listing.getInstructionAt(dest);
            while (ins!=null && !body.contains(ins.getAddress())) {
                var other = listing.getFunctionContaining(ins.getAddress());
                if (other!=null && !other.equals(fn)) break;
                body.addRange(ins.getAddress(),ins.getMaxAddress());
                if (ins.getFallThrough()==null) break;
                ins = listing.getInstructionAt(ins.getFallThrough());
            }
        }
        fn.setBody(body);
        for (var dest : entries)
            jump.addOperandReference(0,dest,RefType.COMPUTED_JUMP,SourceType.ANALYSIS);
    }
}
