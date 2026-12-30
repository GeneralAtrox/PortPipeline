// Lists functions marked non-returning; with "fix" and addresses, clears the
// mark on those functions, removes the call-terminator overrides Ghidra put
// on their call sites, disassembles past the calls and repairs the callers'
// bodies. A wrong non-returning mark truncates every caller at that call.
// Arguments: none (list), or "fix" followed by function entry addresses.
//@category PS2

import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.FlowOverride;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.symbol.Reference;

public class Ps2NoReturn extends GhidraScript {
	@Override
	protected void run() throws Exception {
		String[] args = getScriptArgs();
		if (args.length == 0 || !args[0].equals("fix")) {
			FunctionIterator functions = currentProgram.getFunctionManager().getFunctions(true);
			while (functions.hasNext()) {
				Function function = functions.next();
				if (function.hasNoReturn()) {
					int calls = getReferencesTo(function.getEntryPoint()).length;
					println("noreturn " + function.getEntryPoint() + " refs " + calls
							+ " size " + function.getBody().getNumAddresses());
				}
			}
			return;
		}
		for (int i = 1; i < args.length; i++) {
			Function function = getFunctionAt(toAddr(Long.decode(args[i])));
			if (function == null) {
				println(args[i] + ": no function");
				continue;
			}
			function.setNoReturn(false);
			int repaired = 0;
			for (Reference ref : getReferencesTo(function.getEntryPoint())) {
				Instruction call = getInstructionAt(ref.getFromAddress());
				if (call == null) {
					continue;
				}
				if (call.getFlowOverride() == FlowOverride.CALL_RETURN) {
					call.setFlowOverride(FlowOverride.NONE);
				}
				// The delay slot follows the call; execution resumes after it.
				Address resume = call.getDefaultFallThrough();
				if (resume != null) {
					Instruction slot = getInstructionAt(resume);
					if (slot != null && slot.isInDelaySlot()) {
						resume = slot.getMaxAddress().next();
					}
					disassemble(resume);
				}
				Function caller = getFunctionContaining(ref.getFromAddress());
				if (caller != null) {
					CreateFunctionCmd.fixupFunctionBody(currentProgram, caller, monitor);
					repaired++;
				}
			}
			println(function.getEntryPoint() + ": cleared, callers repaired " + repaired);
		}
	}
}
