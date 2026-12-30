import ghidra.app.script.GhidraScript;

/** Shared by the target's scripts and a project's TcInputs. */
public abstract class TcBase extends GhidraScript {
    protected final java.util.Random rnd = new java.util.Random();
    static final String[] GPR = ("zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 " +
        "s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp s8 ra").split(" ");
}
