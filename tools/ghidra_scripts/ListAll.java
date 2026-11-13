// Usage (post-script): ListAll.java <output path> [entry address ...]
// Disassembles from each entry address given, runs analysis, then writes the functions and
// every instruction in address order. For reading code; the output holds game code, so keep it in work/.
// Prints every instruction (address, bytes, text) and every defined data item, in address order.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
public class ListAll extends GhidraScript {
    @Override public void run() throws Exception {
        String out = getScriptArgs().length > 0 ? getScriptArgs()[0] : "listing.txt";
        for (int k = 1; k < getScriptArgs().length; k++) {
            ghidra.program.model.address.Address a = toAddr(getScriptArgs()[k]);
            disassemble(a); if (getFunctionAt(a) == null) createFunction(a, null);
        }
        analyzeAll(currentProgram);
        try (java.io.PrintWriter w = new java.io.PrintWriter(out)) {
            Listing l = currentProgram.getListing();
            for (Function f : currentProgram.getFunctionManager().getFunctions(true))
                w.println("FUNC " + f.getEntryPoint() + " " + f.getName() + " " + f.getBody().getNumAddresses());
            for (Instruction i : l.getInstructions(true)) {
                Function f = getFunctionContaining(i.getAddress());
                if (f != null && f.getEntryPoint().equals(i.getAddress())) w.println("\n" + f.getName() + ":");
                w.println(i.getAddress() + "  " + i);
            }
        }
    }
}
