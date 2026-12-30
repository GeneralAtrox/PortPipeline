// Disassembles and creates functions at the given entry addresses, reporting
// any address where Ghidra cannot create one.
// Arguments: one or more entry addresses.
//@category PS2

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;

public class Ps2CreateFunctions extends GhidraScript {
	@Override
	protected void run() throws Exception {
		for (String arg : getScriptArgs()) {
			Address entry = toAddr(Long.decode(arg));
			Function existing = getFunctionContaining(entry);
			if (existing != null) {
				println(entry + ": inside " + existing.getEntryPoint());
				continue;
			}
			disassemble(entry);
			Function created = createFunction(entry, null);
			println(entry + (created == null ? ": not created" : ": created, body " + created.getBody().getNumAddresses()));
		}
	}
}
