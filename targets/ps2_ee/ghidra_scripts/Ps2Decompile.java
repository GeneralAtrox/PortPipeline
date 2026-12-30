// Writes the decompiled C of the functions containing the given addresses,
// with each function's callers, to an output file.
// Arguments: output file, then one or more addresses.
//@category PS2

import java.io.PrintWriter;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;

public class Ps2Decompile extends GhidraScript {
	@Override
	protected void run() throws Exception {
		String[] args = getScriptArgs();
		DecompInterface decompiler = new DecompInterface();
		decompiler.openProgram(currentProgram);
		try (PrintWriter out = new PrintWriter(args[0], "UTF-8")) {
			for (int i = 1; i < args.length; i++) {
				Address address = toAddr(Long.decode(args[i]));
				Function function = getFunctionContaining(address);
				if (function == null) {
					out.println("// " + address + ": no function");
					continue;
				}
				out.println("// ==== " + function.getEntryPoint() + " (for " + address + ")");
				StringBuilder callers = new StringBuilder();
				for (Reference ref : getReferencesTo(function.getEntryPoint())) {
					Function caller = getFunctionContaining(ref.getFromAddress());
					callers.append(' ').append(ref.getFromAddress());
					if (caller != null) {
						callers.append('(').append(caller.getEntryPoint()).append(')');
					}
				}
				out.println("// callers:" + callers);
				DecompileResults result = decompiler.decompileFunction(function, 60, monitor);
				out.println(result.decompileCompleted()
						? result.getDecompiledFunction().getC()
						: "// decompile failed: " + result.getErrorMessage());
			}
		} finally {
			decompiler.dispose();
		}
	}
}
