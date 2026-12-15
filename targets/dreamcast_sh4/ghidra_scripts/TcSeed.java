// Post-analysis: find functions that auto-analysis missed because nothing calls them directly
// (callbacks, function tables, code reached only through pointers). Run after auto-analysis, before TcCatalog.
// Passes: mirror references (P0/P2 to P1), prologue pointers, gaps, then strided handler tables.
// Optional argument 2: blocked entries from catalog_overrides.txt or JSON.
// Each round creates the new functions, re-runs analysis, and repeats until nothing is added.
//@category PortPipeline
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.lang.Register;
import ghidra.program.model.symbol.*;
import ghidra.program.util.ContextEvaluatorAdapter;
import ghidra.program.util.SymbolicPropogator;
import java.util.*;
import com.google.gson.*;

public class TcSeed extends GhidraScript {
    private static final int GAP_REACH = 0x400;
    private static final int SETUP_WORDS = 8;
    private static final int LEAF_WORDS = 128;

    private Memory mem;
    private Listing listing;
    private long lo;
    private long hi;
    private AddressSet img; // initialized bytes of the image (a combined image has uninitialized gaps)

    private boolean inImg(long a, int n) {
        return a >= lo && a + n <= hi && img.contains(toAddr(a)) && img.contains(toAddr(a + n - 1));
    }

    /** The 16-bit word at a, or 0 (padding) outside the image's initialized bytes. */
    private int u16(long a) throws Exception {
        return inImg(a, 2) ? mem.getShort(toAddr(a)) & 0xffff : 0;
    }

    /** A word that starts a compiled C function: a register push, sts.l pr, an fmov push or a frame allocation. */
    private static boolean isPrologue(int w) {
        if ((w & 0xff0f) == 0x2f06 && ((w >> 4) & 0xf) >= 8) return true; // mov.l r8..r14,@-r15
        if (w == 0x4f22) return true;                                     // sts.l pr,@-r15
        if ((w & 0xff0f) == 0xff0b) return true;                           // fmov.s frN,@-r15
        return (w & 0xff80) == 0x7f80;                                     // add #-n,r15
    }

    /** Argument/constant setup a compiler may schedule before the prologue: mov #imm, PC-relative loads, mov Rm,Rn. */
    private static boolean isSetup(int w) {
        int top = w >> 12;
        return top == 0xE || top == 0xD || top == 0x9 || (w & 0xff00) == 0xC700 || (w & 0xf00f) == 0x6003;
    }

    private static boolean endsFlow(int w) {
        int top = w >> 12;
        return w == 0x000b || top == 0xA || top == 0xB || (w & 0xf0ff) == 0x402b || (w & 0xf0ff) == 0x400b
            || (w & 0xff00) == 0x8900 || (w & 0xff00) == 0x8b00 || (w & 0xff00) == 0x8d00 || (w & 0xff00) == 0x8f00;
    }

    private boolean known(long a) {
        Address at = toAddr(a);
        return listing.getInstructionContaining(at) != null || listing.getDefinedDataContaining(at) != null
            || getFunctionContaining(at) != null;
    }

    private boolean prologueStart(long a) throws Exception {
        for (int i = 0; i < SETUP_WORDS && a + 2 * i + 2 <= hi; i++) {
            int w = u16(a + 2 * i);
            if (isPrologue(w)) return true;
            if (!isSetup(w)) return false;
        }
        return false;
    }

    /** A leaf: reaches rts within LEAF_WORDS without running into known code/data or impossible words. */
    private boolean leafStart(long a) throws Exception {
        for (int i = 0; i < LEAF_WORDS && a + 2 * i + 2 <= hi; i++) {
            long p = a + 2 * i;
            if (i > 0 && known(p)) return false;
            int w = u16(p);
            if (w == 0x0000 || w == 0xffff || w == 0xfffd) return false;
            if (w == 0x000b) return true;
        }
        return false;
    }

    private boolean create(long a) throws Exception {
        if (blocked.contains(a)) return false;
        Address at = toAddr(a);
        disassemble(at);
        Instruction in = listing.getInstructionAt(at);
        for (int i = 0; i < 8 && in != null; i++) {
            if (in.getMnemonicString().startsWith("?")) {
                clearListing(at, in.getMaxAddress());
                return false;
            }
            if (endsFlow(u16(in.getAddress().getOffset()))) break;
            in = in.getNext();
        }
        Instruction[] last = new Instruction[1];
        if (TcPrune.runsIntoNonCode(listing, at, last) != null) { // data that decodes for a word or two (TcPrune)
            clearListing(at, last[0].getMaxAddress());
            return false;
        }
        return listing.getInstructionAt(at) != null && createFunction(at, null) != null;
    }

    /** An image address seen through the P0 or P2 mirror as its 0x8c... form; else unchanged. */
    private long fold(long v) {
        long p = (v & 0x1fffffffL) | 0x80000000L;
        if ((v >>> 29 == 0 || v >>> 29 == 5) && lo <= p && p < hi) return p;
        return v;
    }

    /** Move references off unmapped RAM mirrors, preserving type, operand and source. */
    private int retargetMirrorRefs() throws Exception {
        ReferenceManager rm = currentProgram.getReferenceManager();
        List<Reference> refs = new ArrayList<>();
        Address from = toAddr(lo & 0x1fffffffL), to = toAddr((hi - 1) & 0x1fffffffL);
        AddressSet mirrors = new AddressSet(from, to);
        mirrors.add(from.add(0xa0000000L), to.add(0xa0000000L));
        AddressIterator it = rm.getReferenceDestinationIterator(mirrors, true);
        while (it.hasNext()) for (Reference r : rm.getReferencesTo(it.next())) refs.add(r);
        int moved = 0;
        for (Reference r : refs) {
            if (mem.contains(r.getToAddress())) continue;
            long t = fold(r.getToAddress().getOffset());
            Address ta = toAddr(t);
            RefType type = r.getReferenceType();
            if (type.isCall() && getFunctionAt(ta) == null && (t & 1) == 0
                    && listing.getInstructionContaining(ta) == null) create(t);
            rm.delete(r);
            Reference nr = rm.addMemoryReference(r.getFromAddress(), ta, type, r.getSource(), r.getOperandIndex());
            if (r.isPrimary()) rm.setPrimary(nr, true);
            moved++;
        }
        return moved;
    }

    /** The register a `jsr @rN` / `jmp @rN` goes through, or -1. */
    private static int indirectReg(int w) {
        return ((w & 0xf0ff) == 0x400b || (w & 0xf0ff) == 0x402b) ? (w >> 8) & 0xf : -1;
    }

    /** Constant propagation sees mirror addresses but makes no call reference to unmapped memory. */
    private int mirrorCalls() throws Exception {
        int added = 0;
        ReferenceManager rm = currentProgram.getReferenceManager();
        List<Function> funcs = new ArrayList<>();
        for (Function f : currentProgram.getFunctionManager().getFunctions(true)) funcs.add(f);
        for (Function f : funcs) {
            List<Instruction> open = new ArrayList<>();
            for (Instruction in : listing.getInstructions(f.getBody(), true)) {
                if (indirectReg(u16(in.getAddress().getOffset())) < 0) continue;
                boolean hasCall = false;
                for (Reference r : in.getReferencesFrom()) hasCall |= r.getReferenceType().isCall();
                if (!hasCall) open.add(in);
            }
            if (open.isEmpty()) continue;
            SymbolicPropogator sp = new SymbolicPropogator(currentProgram);
            sp.flowConstants(f.getEntryPoint(), f.getBody(), new ContextEvaluatorAdapter(), false, monitor);
            for (Instruction in : open) {
                int w = u16(in.getAddress().getOffset());
                Register reg = currentProgram.getRegister("r" + indirectReg(w));
                SymbolicPropogator.Value v = sp.getRegisterValue(in.getAddress(), reg);
                if (v == null || v.isRegisterRelativeValue()) continue;
                long raw = v.getValue() & 0xffffffffL;
                long t = fold(raw);
                if (t == raw || !inImg(t, 2) || (t & 1) != 0) continue;
                Address ta = toAddr(t);
                if (getFunctionAt(ta) == null && listing.getInstructionContaining(ta) == null) create(t);
                if (getFunctionAt(ta) == null) continue;
                rm.addMemoryReference(in.getAddress(), ta, (w & 0xf0ff) == 0x400b ? RefType.COMPUTED_CALL
                    : RefType.COMPUTED_CALL_TERMINATOR, SourceType.ANALYSIS, 0);
                added++;
            }
        }
        return added;
    }

    private static final int MAX_STRIDE = 64;
    private static final int NULL_GAP = 3;
    private static final int TABLE_MIN = 3;
    private static final int MIN_NEW = 4;
    private final Set<Long> blocked = new HashSet<>();
    private final TcOrphans orphans = new TcOrphans();
    private ghidra.app.util.PseudoDisassembler decoder;

    // Pipeline callers supply TcOverride's normalized text. Also accept the project or its overrides as JSON.
    private void readOverrides(String file) throws Exception {
        String text = java.nio.file.Files.readString(java.nio.file.Path.of(file)).trim();
        if (text.startsWith("{")) {
            JsonObject rules = JsonParser.parseString(text).getAsJsonObject();
            if (rules.has("catalog_overrides")) rules = rules.getAsJsonObject("catalog_overrides");
            for (String kind : List.of("not_entry", "data"))
                if (rules.has(kind)) for (JsonElement e : rules.getAsJsonArray(kind))
                    blocked.add(fold(Long.parseLong(e.getAsString().replaceFirst("^0[xX]", ""), 16)));
        } else for (String line : text.split("\\R")) {
            String[] p = line.trim().split("\\s+");
            if (p.length == 2 && (p[0].equals("not_entry") || p[0].equals("data")))
                blocked.add(fold(Long.parseLong(p[1], 16)));
        }
    }

    // The branch consumes its register before the slot executes. A pop in the slot still needs its save.
    private boolean entrySane(long a) throws Exception {
        Set<String> written = new HashSet<>(List.of("r4", "r5", "r6", "r7", "r15"));
        Set<Integer> pushed = new HashSet<>();
        boolean slot = false;
        for (int i = 0; i < 64 || slot; i++, a += 2) {
            int w = u16(a), n = (w >> 8) & 15, op = w & 0xf0ff;
            if ((indirectReg(w) >= 0 || op == 0x0023 || op == 0x0003) && !written.contains("r" + n)) return false;
            if ((w & 0xff0f) == 0x2f06) pushed.add((w >> 4) & 15);
            if (w == 0x4f22) pushed.add(16); // PR
            if (w == 0x4f26 && !pushed.remove(16)) return false;
            if (op == 0x60f6 && n >= 8 && n <= 14 && !pushed.remove(n)) return false;
            if (slot || (w & 0xfd00) == 0x8900) break;
            slot = endsFlow(w) || op == 0x0023 || op == 0x0003;
            if (!slot) {
                Instruction in = decoder.disassemble(toAddr(a));
                if (in == null) return false;
                for (Object r : in.getResultObjects()) if (r instanceof Register reg) written.add(reg.getName());
            }
        }
        return true;
    }

    // Score without changing the listing. Follow both conditional paths, stopping at known entries and tail jumps.
    private NavigableSet<Long> flow(long t, Set<Long> starts, Set<Long> pools) throws Exception {
        NavigableSet<Long> seen = new TreeSet<>();
        Address entry = toAddr(t);
        if (blocked.contains(t) || pools.contains(t & ~3L) || known(t) || orphans.loadedAsData(entry)) return seen;
        Deque<Long> todo = new ArrayDeque<>();
        todo.add(t);
        try {
            if (!entrySane(t)) return seen;
            while (!todo.isEmpty()) {
                long pc = todo.pop();
                while (!starts.contains(pc) && seen.add(pc)) {
                    if (seen.size() > 4096 || !inImg(pc, 2) || getFunctionContaining(toAddr(pc)) != null)
                        return Collections.emptyNavigableSet();
                    Instruction in = decoder.disassemble(toAddr(pc));
                    if (in == null || in.getLength() != 2) return Collections.emptyNavigableSet();
                    FlowType ft = in.getFlowType();
                    if (ft.isJump() && !ft.isComputed())
                        for (Address dest : in.getFlows()) todo.push(dest.getOffset());
                    pc += 2;
                    if (in.getDelaySlotDepth() > 0) {
                        Instruction slot = decoder.disassemble(toAddr(pc));
                        if (slot == null || slot.getFlowType() != RefType.FALL_THROUGH) return Collections.emptyNavigableSet();
                        seen.add(pc);
                        pc += 2;
                    }
                    if (ft.isTerminal() || ft.isJump() && !ft.isConditional()) break;
                }
            }
        } catch (ghidra.program.model.lang.InsufficientBytesException | ghidra.program.model.lang.UnknownInstructionException
                 | ghidra.program.model.lang.UnknownContextException e) {
            return Collections.emptyNavigableSet();
        }
        return seen;
    }

    private int seedStridedTables() throws Exception {
        TcPrune prune = new TcPrune();
        prune.set(state, monitor, writer);
        Set<Long> pools = new HashSet<>(), starts = new HashSet<>();
        for (long a : prune.movaPools().keySet())
            for (long p = a; p < a + 0x40; p += 4) pools.add(p);
        long low = hi, high = lo;
        for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
            if (!img.contains(f.getEntryPoint())) continue;
            starts.add(f.getEntryPoint().getOffset());
            low = Math.min(low, f.getBody().getMinAddress().getOffset());
            high = Math.max(high, f.getBody().getMaxAddress().getOffset() + 1);
        }
        // Positive = pointer, zero = null field, negative = break (including uninitialized gaps).
        long[] words = new long[(int) ((hi - lo) / 4)];
        List<Integer> pointers = new ArrayList<>();
        for (int i = 0; i < words.length; i++) {
            long a = lo + 4L * i;
            words[i] = -1;
            if (!inImg(a, 4)) continue;
            Address p = toAddr(a);
            long t = fold(mem.getInt(p) & 0xffffffffL);
            if (t == 0) words[i] = 0;
            if ((t & 1) != 0 || !inImg(t, 2) || pools.contains(a) || listing.getInstructionContaining(p) != null
                    || listing.getInstructionContaining(p.add(2)) != null || getFunctionContaining(p) != null
                    || orphans.loadedAsData(p) || orphans.localTarget(p, toAddr(t))) continue;
            words[i] = t;
            pointers.add(i);
        }
        Map<Long, NavigableSet<Long>> flows = new HashMap<>();
        Set<Long> seeds = new TreeSet<>();
        BitSet visited = new BitSet(words.length);
        List<Long> run = new ArrayList<>();
        for (int s = 1; s <= MAX_STRIDE; s++) {
            monitor.checkCancelled();
            visited.clear();
            for (int first : pointers) {
                if (visited.get(first)) continue;
                run.clear();
                int known = 0, gap = 0;
                boolean inside = true;
                for (int i = first; i < words.length; i += s) {
                    long t = words[i];
                    if (t < 0) break;
                    if (t == 0) {
                        if (++gap > NULL_GAP) break;
                        continue;
                    }
                    gap = 0;
                    visited.set(i);
                    run.add(t);
                    if (starts.contains(t)) known++;
                    inside &= low <= t && t <= high + 0x2000;
                }
                if (run.size() < TABLE_MIN || known == run.size() || known == 0 && !inside) continue;
                int minimum = s > 1 && 2 * known >= run.size() ? 2 : MIN_NEW;
                Set<Long> fresh = new HashSet<>(), nested = new HashSet<>();
                int good = known;
                for (long t : run) if (!starts.contains(t)) {
                    if (!flows.containsKey(t)) flows.put(t, flow(t, starts, pools));
                    if (flows.get(t).size() >= minimum) {
                        good++;
                        fresh.add(t);
                    }
                }
                if (good < TABLE_MIN || 2 * good < run.size() || known == 0 && good != run.size()) continue;
                for (long t : fresh) {
                    NavigableSet<Long> span = flows.get(t);
                    for (long u : fresh) if (t != u && span.first() < u && u <= span.last()) nested.add(u);
                }
                if (2 * nested.size() >= fresh.size()) continue;
                fresh.removeAll(nested);
                seeds.addAll(fresh);
            }
        }
        int added = 0;
        for (long t : seeds) {
            Address p = toAddr(t);
            if (!known(t) && !orphans.loadedAsData(p) && TcPrune.decodes(currentProgram, p, monitor)
                    && createFunction(p, null) != null) added++;
        }
        return added;
    }

    @Override
    public void run() throws Exception {
        mem = currentProgram.getMemory();
        listing = currentProgram.getListing();
        img = new AddressSet();
        for (MemoryBlock b : mem.getBlocks())
            if (b.isInitialized() && b.getStart().getOffset() >= 0x8c010000L && b.getEnd().getOffset() < 0x8d000000L)
                img.add(b.getStart(), b.getEnd());
        lo = img.getMinAddress().getOffset();
        hi = img.getMaxAddress().getOffset() + 1;
        orphans.set(state, monitor, writer);
        decoder = new ghidra.app.util.PseudoDisassembler(currentProgram);
        String[] args = getScriptArgs();
        if (args.length > 2) readOverrides(args[2]);
        int total = 0;
        for (int round = 0; round < 20; round++) {
            int moved = retargetMirrorRefs();
            if (moved > 0) println("TcSeed round " + round + ": " + moved + " reference(s) moved off the mirror");
            int added = mirrorCalls();
            if (added > 0) println("TcSeed round " + round + ": " + added + " call(s) through a mirror resolved");
            for (long off = lo; off + 4 <= hi; off += 4) {
                if (!inImg(off, 4) || listing.getInstructionContaining(toAddr(off)) != null) continue;
                long v = fold(mem.getInt(toAddr(off)) & 0xffffffffL);
                if (!inImg(v, 2) || (v & 1) != 0 || known(v)) continue;
                if (prologueStart(v) && create(v)) added++;
            }
            Deque<Long> ends = new ArrayDeque<>();
            for (Function f : currentProgram.getFunctionManager().getFunctions(true))
                ends.add(f.getBody().getMaxAddress().getOffset() + 1);
            while (!ends.isEmpty()) {
                long end = ends.poll();
                long a = (end + 1) & ~1L;
                while (a + 2 <= hi && a < end + GAP_REACH && listing.getInstructionContaining(toAddr(a)) == null
                       && (listing.getDefinedDataContaining(toAddr(a)) != null || u16(a) == 0x0009 || u16(a) == 0))
                    a += 2;
                if (a + 2 > hi || a >= end + GAP_REACH || !inImg(a, 2) || known(a)) continue;
                if ((prologueStart(a) || leafStart(a)) && create(a)) {
                    added++;
                    Function nf = getFunctionAt(toAddr(a));
                    if (nf != null) ends.add(nf.getBody().getMaxAddress().getOffset() + 1);
                }
            }
            if (added == 0) added = seedStridedTables();  // score once the earlier passes have settled
            if (added > 0) analyzeChanges(currentProgram);
            total += added;
            println("TcSeed round " + round + ": " + added + " function(s) added");
            if (added == 0) break;
        }
        println("TcSeed: " + total + " function(s) added in total");
    }
}
