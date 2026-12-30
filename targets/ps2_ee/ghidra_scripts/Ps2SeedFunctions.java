// Seeds functions in a flat PS2 memory image before auto-analysis.
// A stripped EE program has no symbols, so functions start at the ELF entry
// and at every stack-frame prologue "addiu sp,sp,-N" (0x27bd8000 | -N).
// Arguments: entry address, then optional start/end address pairs to scan
// (default: the whole initialised memory).
//@category PS2

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.mem.MemoryBlock;

public class Ps2SeedFunctions extends GhidraScript {
	private static final int PROLOGUE_MASK = 0xffff8000;
	private static final int PROLOGUE = 0x27bd8000;

	@Override
	protected void run() throws Exception {
		String[] args = getScriptArgs();
		int seeded = 0;
		if (args.length > 0) {
			Address entry = toAddr(Long.decode(args[0]));
			disassemble(entry);
			createFunction(entry, null);
			seeded++;
		}
		for (MemoryBlock block : currentProgram.getMemory().getBlocks()) {
			if (!block.isInitialized()) {
				continue;
			}
			long start = block.getStart().getOffset();
			long end = block.getEnd().getOffset();
			for (int i = 1; i + 1 < args.length; i += 2) {
				start = Math.max(start, Long.decode(args[i]));
				end = Math.min(end, Long.decode(args[i + 1]));
			}
			for (long at = (start + 3) & ~3L; at + 4 <= end; at += 4) {
				Address address = toAddr(at);
				int word = currentProgram.getMemory().getInt(address);
				if ((word & PROLOGUE_MASK) != PROLOGUE || getFunctionAt(address) != null) {
					continue;
				}
				if (disassemble(address) && createFunction(address, null) != null) {
					seeded++;
				}
				if (monitor.isCancelled()) {
					return;
				}
			}
		}
		println("Ps2SeedFunctions: seeded " + seeded + " functions");
	}
}
