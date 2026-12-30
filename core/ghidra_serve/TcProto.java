// TcServe's JVM-wide store of Ghidra's own prototypes (config "serve_hold_proto", or DP_SERVE_PROTO=1 as the trial
// hook; set by core/ghidra_server.jvm_env). Nearest existing: TcHold.java - it holds TcPrepare's class, not the
// script instance's memo; TcServe.java is at the 400-line limit, so this lives apart.
//
// Why: TcBase.ghidraProto keeps each function's Ghidra prototype in the script instance's ghidraMemo (a decompile
// and TcStack.paramReads each), and TcServe makes a new TcPrepare per request, so every request decompiles its
// callees again. ghidraProto reads only the read-only program (no facts, no script argument), and the server's key
// (core/ghidra_server.key_of) restarts it when the scripts or the catalog change.
//
// SH-4 opts in through target.json. The slot's read-only Program owns the image, bodies and
// decompiler options. key_of restarts the JVM on script, catalogue, slot or JVM option changes.
// Recheck the Program generation and request options here. A failed or cancelled request poisons
// the whole generation. Only raw prototypes are shared: TcSig's depth, overrides, and cycle
// fallback stay request-local. TcSum separately opts in for context-independent register masks.
//
// The old PenPen trial filled every request from every prior entry. Copy only a requested prototype,
// after checking VERIFY repeated results against fresh computations. Bound both stores independently.
import ghidra.program.model.listing.Program;
import java.util.LinkedHashMap;
import java.lang.reflect.Field;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

final class TcProto {
    static final boolean ON = "1".equals(System.getenv("DP_SERVE_PROTO"));
    static final int VERIFY = 8;  // kept entries compared with a fresh compute before the store fills a request
    private static <V> Map<Object, V> bounded(int limit) {
        return new LinkedHashMap<>(64, 0.75f, true) {
            @Override protected boolean removeEldestEntry(Map.Entry<Object, V> eldest) {
                return size() > limit;
            }
        };
    }

    private final Map<Object, Object> kept = bounded(512);
    private final Map<Object, List<Integer>> summaries = bounded(4096);
    private final Set<Object> given = new HashSet<>();
    private ClassLoader loader;
    private Program program;
    private long version;
    private List<String> options;
    private Map<Object, Object> live;
    private boolean pending, off;
    private int compared;
    private long reused, made;

    private void clear() {
        kept.clear();
        summaries.clear();
        compared = 0;
        live = null;
    }

    // The scripts and TcServe are different OSGi bundles. Opt in by field, as for ghidraMemo.
    private static Field summaryStore(ClassLoader cl) {
        try {
            return field(Class.forName("TcSum", false, cl), "servedMasks");
        } catch (ClassNotFoundException e) {
            return null;
        }
    }

    private static String arg(String[] args, int i) {
        return args.length > i ? args[i] : "-";
    }

    @SuppressWarnings("unchecked")
    void fill(Object script, Program p, String[] args) {
        if (!ON || off) return;
        ClassLoader cl = script.getClass().getClassLoader();
        // TcPrepare's content-addressed ABI facts, FPSCR.SZ and return overrides. Per-entry
        // vector, hardware and hint arguments don't enter ghidraProto or pure TcFlow summaries.
        List<String> opts = List.of(arg(args, 9), arg(args, 13), arg(args, 15));
        if (pending || cl != loader || program != p || version != p.getModificationNumber() || !opts.equals(options)) {
            clear();
            loader = cl;
            program = p;
            version = p.getModificationNumber();
            options = opts;
        }
        Field f = field(script.getClass(), "ghidraMemo");
        if (f == null) {
            off = true;
            return;
        }
        given.clear();
        try {
            Map<Object, Object> m = new HashMap<>() {
                @Override public Object get(Object k) {
                    Object v = super.get(k);
                    if (v != null || compared < VERIFY || off) return v;
                    Object stored = kept.get(k);
                    if (stored == null) return null;
                    try {
                        v = thaw(stored);
                        put(k, v);
                        given.add(k);
                        reused++;
                        return v;
                    } catch (ReflectiveOperationException | RuntimeException e) {
                        disable(String.valueOf(k), "restore " + e);
                        return null;
                    }
                }
            };
            m.putAll((Map<Object, Object>) f.get(script));
            f.set(script, m);
            Field masks = summaryStore(cl);
            if (masks != null) masks.set(null, summaries); // resetStatics puts null back before each request
            live = m;
            pending = true;
        } catch (ReflectiveOperationException | RuntimeException e) {
            disable("-", "fill " + e);
        }
    }

    // The script puts a placeholder into ghidraMemo before decompilation. Never publish it mid-request.
    void harvest(boolean cancelled) {
        if (live == null || off) return;
        if (cancelled || version != program.getModificationNumber()) {
            clear();
            return;
        }
        pending = false;
        try {
            for (Map.Entry<Object, Object> e : live.entrySet()) {
                Object k = e.getKey(), v = e.getValue();
                if (given.contains(k)) continue;
                if (field(v, "unsupported") instanceof String u && u.startsWith("decompile failed")) {
                    kept.remove(k);
                    continue;
                }
                Object frozen = freeze(v);
                Object old = kept.put(k, frozen);
                if (old == null) made++;
                else if (!old.equals(frozen)) {
                    disable(String.valueOf(k), "prototype mismatch");
                    return;
                } else compared++;
            }
        } catch (ReflectiveOperationException | RuntimeException e) {
            disable("-", "harvest " + e);
        }
        live = null;
    }

    String report() {
        return ON ? " (proto hold: " + (off ? "off, " : "") + "kept " + kept.size() + ", made " + made
            + ", reused " + reused + ", compared " + compared + ", summaries " + summaries.size() + ")" : "";
    }

    private void disable(String addr, String why) {
        off = true;
        clear();
        System.out.println("TcServe: proto hold disabled " + addr + " " + why.replace('\n', ' '));
        System.out.flush();
    }

    private record Member(Field field, Object value) {}
    private record Snapshot(Class<?> type, List<Member> members) {}

    // Freeze the small, acyclic Proto and Param records. Refuse new mutable field types.
    private static Object freeze(Object o) throws ReflectiveOperationException {
        if (o == null || o instanceof String || o instanceof Boolean || o instanceof Integer) return o;
        if (o instanceof List<?> l) {
            List<Object> items = new ArrayList<>(l.size());
            for (Object x : l) items.add(freeze(x));
            return List.copyOf(items);
        }
        if (o.getClass().getName().contains(".")) throw new IllegalStateException("unexpected " + o.getClass());
        List<Member> members = new ArrayList<>();
        for (Field f : fields(o.getClass())) members.add(new Member(f, freeze(f.get(o))));
        return new Snapshot(o.getClass(), List.copyOf(members));
    }

    private static Object thaw(Object o) throws ReflectiveOperationException {
        if (o instanceof List<?> l) {
            List<Object> items = new ArrayList<>(l.size());
            for (Object x : l) items.add(thaw(x));
            return items;
        }
        if (!(o instanceof Snapshot s)) return o;
        var ctor = s.type().getDeclaredConstructor();
        ctor.setAccessible(true);
        Object out = ctor.newInstance();
        for (Member m : s.members()) m.field().set(out, thaw(m.value()));
        return out;
    }

    private static List<Field> fields(Class<?> c) {
        List<Field> out = new ArrayList<>();
        for (; c != null && c != Object.class; c = c.getSuperclass()) {
            for (Field f : c.getDeclaredFields()) {
                if (Modifier.isStatic(f.getModifiers()) || f.isSynthetic()) continue;
                f.setAccessible(true);
                out.add(f);
            }
        }
        return out;
    }

    private static Field field(Class<?> c, String n) {
        for (; c != null; c = c.getSuperclass()) {
            try {
                Field f = c.getDeclaredField(n);
                f.setAccessible(true);
                return f;
            } catch (NoSuchFieldException e) {
                // declared in a superclass
            }
        }
        return null;
    }

    private static Object field(Object o, String n) throws IllegalAccessException {
        Field f = o == null ? null : field(o.getClass(), n);
        return f == null ? null : f.get(o);
    }

    /** At the server's quit: dispose the decompiler TcDi kept open (DP_SERVE_DECOMP=1; a system property, as the
     * scripts' statics are reset per request). Returns "" or a note for the quit line. */
    static String dropDecompiler() {
        Object o = System.getProperties().remove("dp.tc.decompiler");
        if (!(o instanceof ghidra.app.decompiler.DecompInterface di)) return "";
        di.dispose();
        return ", decompiler kept open";
    }
}
