// The switch tables of the function under test that Ghidra's decompiler resolved, as rule R8's one exception (TcBank):
// MSVC puts a switch's table of targets in the code range right after the bctr, so its entries are instruction bytes
// to R8, and every vector that took a case above index 0 (the load sits 12 bytes before the table, inside TcBank's
// fetch window, only for index 0) faulted and was dropped (Too Human 82c6f098, 82ccf058, 82d89388, 82dcde50,
// 82e0a108). Not a script itself.
//
// The ranges come from TcPrepare's own decompile (HighFunction.getJumpTables with DecompInterface.toggleJumpLoads:
// each JumpTable's LoadTable {address, entry size, entries}), never from the translator. A table counts only when its
// switch is in the function and the whole table lies within the function's extent; a read is data only when it is one
// whole, aligned entry of such a table. Every other read of code stays R8. Without a resolved table nothing changes.
// The emulator still reads the image's real bytes, so a kept vector's expected results are the original's own.
//
// Each resolved switch's cases (JumpTable.getCases, the default too) also bound its inputs (stray): a run whose switch
// bctr goes to none of them is invalid input, like a fault. A switch without a bound check (the caller guarantees
// the index) reads past its table for an index the game never passes: instruction words (Viva Pinata 82138620's lwzx
// at index -1..-3 reads its own mtctr/bctr, inside TcBank's fetch window, so R8 never sees it), another table's
// entries (Full Auto 82148aa8's .rdata halfwords: jumps into the middle of a case), or input memory (target 0 or a
// heap word). The C has only the table's cases, so such a vector compared a jump the original never makes in the
// game. Every switch is one of the function's own (TcPrepare decompiles it); a bctr through a pointer has no table.
// Ghidra resolves no table without a bound check ("Could not recover jumptable ... Too many branches": Kameo 820bf218,
// 82102078, 822775c0, 82278a70), so inline adds MSVC's own layout too: the words right after a bctr, while each is an
// aligned address in the body, up to the first target past it (at least two; translate jtab.inline_count's walk), or
// else MSVC's offset table elsewhere (outline: lis/addi T; lbzx|lhzx rE,T,rI; lis/addi B; add rT,B,rE; mtctr rT;
// bctr), the entries while B + entry is such an address (jtab.outline_count: Full Auto 82148aa8's .rdata halfwords).
// An inline table's words are read as data too, as a resolved one's are (without it only index 0, inside TcBank's
// fetch window, ever ran: Soulcalibur IV 821632a0 and 821d83d0, Viva Pinata 823bc670 kept no vector).
// An outline table ends before the next offset table any code in the image indexes (offsetTables): MSVC packs them back
// to back in .rdata, and the next table's entries also read as targets in the body, mid-case (Soulcalibur IV 823b7c80:
// 80 entries, then 823af880's table at 820bda80 gave 823b7cbc and 823b90d0, inside cases 0 and 73: vectors whose index
// the game never passes). translate jtab.offset_tables walks the same bytes the same way, so both count alike.
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSetView;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.pcode.HighFunction;
import ghidra.program.model.pcode.JumpTable;
import java.util.*;

public class TcJumpTables {
    static final long MAX_ENTRIES = 4096;  // the translator's bound too (translate.jump_table)

    final List<long[]> tables = new ArrayList<>();  // {first byte, end, entry size}
    final Map<Long, Set<Long>> cases = new HashMap<>();  // switch (bctr) address: its case addresses

    // The load tables of hf's switches, for the function whose code spans [lo, hi).
    static TcJumpTables of(HighFunction hf, long lo, long hi) {
        TcJumpTables t = new TcJumpTables();
        JumpTable[] jts = hf == null ? null : hf.getJumpTables();
        if (jts == null) return t;
        for (JumpTable jt : jts) {
            long sw = jt.getSwitchAddress() == null ? -1 : jt.getSwitchAddress().getOffset();
            JumpTable.LoadTable[] lts = jt.getLoadTables();
            if (sw < lo || sw >= hi) continue;
            Address[] cs = jt.getCases();
            if (cs != null && cs.length > 0) {
                Set<Long> to = t.cases.computeIfAbsent(sw, k -> new HashSet<>());
                for (Address c : cs) to.add(c.getOffset() & 0xffffffffL);
            }
            if (lts == null) continue;
            for (JumpTable.LoadTable lt : lts) t.add(lt.getAddress().getOffset(), lt.getSize(), lt.getNum(), lo, hi);
        }
        return t;
    }

    // Adds the table of num entries of size bytes at at, when it lies whole within [lo, hi).
    void add(long at, long size, long num, long lo, long hi) {
        if (size <= 0 || size > 8 || num <= 0 || num > MAX_ENTRIES) return;
        long end = at + size * num;
        if (at < lo || end > hi) return;
        tables.add(new long[] {at, end, size});
    }

    // Is the read of size bytes at a one whole entry of a resolved table?
    boolean covers(long a, int size) {
        for (long[] t : tables) {
            if (a >= t[0] && a + size <= t[1] && size == t[2] && (a - t[0]) % t[2] == 0) return true;
        }
        return false;
    }

    // The cases of each unconditional bctr in body that has none from Ghidra: the table right after it (see above).
    void inline(Memory mem, AddressSetView body) {
        for (Address a : body.getAddresses(true)) {
            long pc = a.getOffset();
            if ((pc & 3) != 0 || cases.containsKey(pc) || (word(mem, a) & 0xFFE0FFFFL) != 0x4E800420L) continue;
            Set<Long> to = new HashSet<>();
            long lo = -1, end = pc + 4;  // the lowest target past the bctr: the table ends there (a target may lie before the bctr)
            for (long at = pc + 4; at < pc + 4 + 4 * MAX_ENTRIES && (lo < 0 || at < lo); at += 4) {
                long w = word(mem, a.getNewAddress(at));
                if (w < 0 || (w & 3) != 0 || pc < w && w <= at || !body.contains(a.getNewAddress(w))) break;
                to.add(w);
                if (w > pc) lo = lo < 0 ? w : Math.min(lo, w);
                end = at + 4;
            }
            long first = body.getMinAddress().getOffset(), last = body.getMaxAddress().getOffset() + 1;
            if (to.size() >= 2) add(pc + 4, 4, (end - pc - 4) / 4, first, last);
            if (to.size() < 2) to = outline(mem, body, a);
            if (to.size() >= 2) cases.put(pc, to);
        }
    }

    // The cases of an offset table read by the straight-line code just before the bctr at a (none: empty).
    static Set<Long> outline(Memory mem, AddressSetView body, Address a) {
        Set<Long> to = new HashSet<>();
        int k = 1;
        while (k <= 12 && body.contains(a.subtract(4 * k)) && !branch(word(mem, a.subtract(4 * k)))) k++;
        long[] val = new long[32];
        boolean[] known = new boolean[32];
        long table = -1, size = 0, base = -1;
        int entry = -1, target = -1;
        for (int j = k - 1; j >= 1; j--) {
            long w = word(mem, a.subtract(4 * j));
            int op = (int) (w >>> 26), d = (int) (w >>> 21) & 31, ra = (int) (w >>> 16) & 31, rb = (int) (w >>> 11) & 31;
            int xo = (int) (w >>> 1) & 0x3ff;
            long imm = (short) w;
            boolean ld = op == 31 && (xo == 87 || xo == 279) && known[ra];
            boolean add = op == 31 && xo == 266 && (ra == entry && known[rb] || rb == entry && known[ra]);
            if (op == 15 && ra == 0 || op == 14 && (ra == 0 || known[ra])) {
                val[d] = ((op == 15 ? imm << 16 : imm) + (ra == 0 ? 0 : val[ra])) & 0xffffffffL;
                known[d] = true;
                continue;
            }
            if (ld) {
                table = val[ra];
                size = xo == 87 ? 1 : 2;
                entry = d;
            } else if (add) {
                base = ra == entry ? val[rb] : val[ra];
                target = d;
            } else if ((w & 0xFC1FFFFFL) == 0x7C0903A6L && d == target && table >= 0) {
                long limit = Math.min(MAX_ENTRIES, entriesBeforeNext(mem, table, size));
                for (long n = 0; n < limit; n++) {
                    long e = size == 1 ? byteAt(mem, a.getNewAddress(table + n)) : half(mem, a.getNewAddress(table + 2 * n));
                    long t = (base + e) & 0xffffffffL;
                    if (e < 0 || (t & 3) != 0 || t <= a.getOffset() || !body.contains(a.getNewAddress(t))) break;
                    to.add(t);
                }
                return to;
            }
            if (op != 24 || w != 0x60000000L) known[d] = false;  // anything else may change rD (a nop changes nothing)
        }
        return new HashSet<>();
    }

    static final Map<Memory, long[]> STARTS = Collections.synchronizedMap(new WeakHashMap<>());

    // How many size-byte entries of the table at table come before the next offset table's start (MAX_ENTRIES: none).
    static long entriesBeforeNext(Memory mem, long table, long size) {
        long[] s = STARTS.computeIfAbsent(mem, TcJumpTables::offsetTables);
        int i = Arrays.binarySearch(s, table + 1);
        if (i < 0) i = -i - 1;
        return i < s.length ? (s[i] - table) / size : MAX_ENTRIES;
    }

    // The sorted starts of every offset table the image's code indexes: for each unconditional bctr word in the image's
    // block, the table read by the lis/addi T; lbzx|lhzx|lhax rE,T,rI; lis/addi B; add rT,B,rE; mtctr rT run before it.
    static long[] offsetTables(Memory mem) {
        TreeSet<Long> found = new TreeSet<>();
        try {
            MemoryBlock b = mem.getBlock(mem.getMinAddress().getNewAddress(TcBase.IMAGE_LO));
            byte[] buf = new byte[(int) b.getSize()];
            b.getBytes(b.getStart(), buf);
            long[] w = new long[buf.length / 4];
            for (int i = 0; i < w.length; i++) {
                w[i] = (buf[4 * i] & 0xffL) << 24 | (buf[4 * i + 1] & 0xffL) << 16 | (buf[4 * i + 2] & 0xffL) << 8 | buf[4 * i + 3] & 0xffL;
            }
            for (int k = 0; k < w.length; k++) {
                long t = (w[k] & 0xFFE0FFFFL) == 0x4E800420L ? tableBefore(w, k) : -1;
                if (t >= 0) found.add(t);
            }
        } catch (Exception e) {
            // no image block: no table ends known, as before
        }
        long[] out = new long[found.size()];
        int i = 0;
        for (long t : found) out[i++] = t;
        return out;
    }

    // The offset table read by the straight-line words before w[k] (a bctr), or -1 (outline's walk, on words).
    static long tableBefore(long[] w, int k) {
        int j = 1;
        while (j <= 12 && k - j >= 0 && !branch(w[k - j])) j++;
        long[] val = new long[32];
        boolean[] known = new boolean[32];
        long table = -1;
        int entry = -1, target = -1;
        for (int m = k - j + 1; m < k; m++) {
            long x = w[m];
            int op = (int) (x >>> 26), d = (int) (x >>> 21) & 31, ra = (int) (x >>> 16) & 31, rb = (int) (x >>> 11) & 31;
            int xo = (int) (x >>> 1) & 0x3ff;
            long imm = (short) x;
            if (op == 15 && ra == 0 || op == 14 && (ra == 0 || known[ra])) {
                val[d] = ((op == 15 ? imm << 16 : imm) + (ra == 0 ? 0 : val[ra])) & 0xffffffffL;
                known[d] = true;
                continue;
            }
            if (op == 31 && (xo == 87 || xo == 279 || xo == 343) && known[ra]) {
                table = val[ra];
                entry = d;
            } else if (op == 31 && xo == 266 && (ra == entry && known[rb] || rb == entry && known[ra])) {
                target = d;
            } else if ((x & 0xFC1FFFFFL) == 0x7C0903A6L && d == target && table >= 0) {
                return table;
            }
            if (x != 0x60000000L) known[d] = false;
        }
        return -1;
    }

    static boolean branch(long w) {
        int op = (int) (w >>> 26);
        long xo = (w >>> 1) & 0x3ff;
        return w < 0 || op == 16 || op == 18 || op == 19 && (xo == 16 || xo == 528);
    }

    static long byteAt(Memory mem, Address a) {
        try {
            return mem.getByte(a) & 0xffL;
        } catch (Exception e) {
            return -1;
        }
    }

    static long half(Memory mem, Address a) {
        try {
            return mem.getShort(a) & 0xffffL;
        } catch (Exception e) {
            return -1;
        }
    }

    static long word(Memory mem, Address a) {
        try {
            return mem.getInt(a) & 0xffffffffL;
        } catch (Exception e) {
            return -1;
        }
    }

    // A bcctr at pc (word) taken with CTR = target, noted in bctrs (TcSwitchHits). "" unless it is the unconditional bctr
    // of a resolved switch and target is none of its cases; then why the run is invalid.
    String stray(List<long[]> bctrs, long pc, long word, long target) {
        bctrs.add(new long[] {pc, target});
        Set<Long> to = cases.get(pc);
        if (to == null || (word & 0xFFE0FFFFL) != 0x4E800420L || to.contains(target & 0xffffffffL)) return "";
        return String.format("switch at %08x jumps to %08x, none of its %d cases (an index outside its table)", pc,
            target & 0xffffffffL, to.size());
    }

    @Override
    public String toString() {
        StringBuilder b = new StringBuilder();
        for (long[] t : tables) {
            b.append(b.length() > 0 ? " " : "").append(String.format("%08x+%dx%d", t[0], t[2], (t[1] - t[0]) / t[2]));
        }
        if (!cases.isEmpty()) b.append(b.length() > 0 ? "; " : "").append(cases.size()).append(" switch(es) bound to their cases");
        return b.length() > 0 ? b.toString() : "none";
    }
}
