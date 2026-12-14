import java.io.*;
import ghidra.program.database.ProgramDB;
import ghidra.app.script.*;
import ghidra.util.task.TaskMonitor;
import java.nio.file.*;
import java.util.*;
import generic.jar.ResourceFile;
import ghidra.GhidraApplicationLayout;
import ghidra.framework.*;
import ghidra.program.model.lang.*;
import ghidra.program.util.DefaultLanguageService;
import ghidra.program.model.mem.ByteMemBufferImpl;
import ghidra.app.util.PseudoInstruction;

// Load the target-local module alongside the installed processor modules.
public class N64Headless extends GhidraApplicationLayout {
    static ResourceFile module;

    N64Headless(File root) throws IOException { super(root); }

    @Override
    protected Map<String, GModule> findGhidraModules() throws IOException {
        var modules = new LinkedHashMap<>(super.findGhidraModules());
        modules.put("N64", new GModule(List.of(module.getParentFile()), module));
        return modules;
    }

    public static void main(String[] args) throws Exception {
        module = new ResourceFile(args[1]);
        Application.initializeApplication(new N64Headless(new File(args[0])), new HeadlessGhidraApplicationConfiguration());
        Language lang = DefaultLanguageService.getLanguageService()
            .getLanguage(new LanguageID("MIPS:BE:64:n64_fr0"));
        Register pair = lang.getRegister("f0_1");
        if (pair.getBitLength() != 64 || lang.getRegister("f0").getOffset() != pair.getOffset()+4 ||
            lang.getRegister("f1").getOffset() != pair.getOffset())
            throw new IllegalStateException("bad FR=0 alias");
        if (args[2].equals("project")) {
            project(lang,Path.of(args[3]),Path.of(args[4]),Long.parseLong(args[5],16));
            return;
        }
        if (args[2].equals("oracle")) {
            TcOracle.batch(lang, Path.of(args[3]), Path.of(args[4]));
            return;
        }
        var context = new ProcessorContextImpl(lang);
        try (var output = Files.newBufferedWriter(Path.of(args[4]))) {
            for (String line : Files.readAllLines(Path.of(args[3]))) {
                String[] fields = line.split(" ");
                var address = lang.getDefaultSpace().getAddress(Long.parseLong(fields[0],16));
                var buf = new ByteMemBufferImpl(address, HexFormat.of().parseHex(fields[1]+"00000000"), true);
                try {
                    var inst = new PseudoInstruction(address, lang.parse(buf,context,false),buf,context);
                    output.write(inst.toString());
                } catch (UnknownInstructionException ex) {
                    output.write("invalid");
                }
                output.newLine();
            }
        }
    }

    static void execute(GhidraState state, GhidraScript script, String... args) throws Exception {
        script.setScriptArgs(args);
        script.execute(state,new ScriptControls(System.out,System.err,TaskMonitor.DUMMY));
    }

    static void project(Language lang, Path input, Path folder, long pc) throws Exception {
        Object owner = new Object();
        var program = new ProgramDB("N64",lang,lang.getDefaultCompilerSpec(),owner);
        int tx = program.startTransaction("import");
        try (var stream = Files.newInputStream(input)) {
            Files.createDirectories(folder);
            var entry = lang.getDefaultSpace().getAddress(pc);
            program.getMemory().createInitializedBlock("main",entry,stream,Files.size(input),TaskMonitor.DUMMY,false);
            var state = new GhidraState(null,null,program,null,null,null);
            execute(state,new TcSetup());
            execute(state,new TcCatalog(),folder.resolve("catalog.json").toString(),
                folder.resolve("ranges.txt").toString(),folder.resolve("bodies.txt").toString());
            execute(state,new TcPrepare(),Long.toHexString(pc),folder.toString(),folder.toString(),"48","48","1");
        } finally {
            program.endTransaction(tx,false);
            program.release(owner);
        }
    }
}
