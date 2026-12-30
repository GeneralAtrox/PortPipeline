"""Check the stock SH-4 pre-decrement constructors without a Ghidra install."""
import unittest

from targets.dreamcast_sh4.ghidra_lang import install_lang as il


PREDEC_STOCK = (
    "# text    mov.b <REG_M>,@-<REG_N>\n:mov.b M_0t,N_0t_at_neg     is OP_0=0x2 & N_0t_at_neg & M_0t & OP_1=0x4 {\n"
    "\tN_0t_at_neg = N_0t_at_neg - 1;\n\t*:1 ( N_0t_at_neg ) = M_0t:1;\n}\n"
    "# text    mov.w <REG_M>,@-<REG_N>\n:mov.w M_0t,N_0t_at_neg     is OP_0=0x2 & N_0t_at_neg & M_0t & OP_1=0x5 {\n"
    "\tN_0t_at_neg = N_0t_at_neg - 2;\n\t*:2 ( N_0t_at_neg ) = M_0t:2;\n}\n"
    "# text    mov.l <REG_M>,@-<REG_N>\n:mov.l M_0t,N_0t_at_neg     is OP_0=0x2 & N_0t_at_neg & M_0t & OP_1=0x6 {\n"
    "\tN_0t_at_neg = N_0t_at_neg - 4;\n\t*:4 ( N_0t_at_neg ) = M_0t;\n}\n")


class Predec(unittest.TestCase):
    def test_store_before_decrement(self):
        out = il.patch_predec(PREDEC_STOCK)
        for size, mv in ((1, "M_0t:1"), (2, "M_0t:2"), (4, "M_0t")):
            self.assertIn(f"\tlocal predec:4 = N_0t_at_neg - {size};\n\t*:{size} ( predec ) = {mv};\n"
                          f"\tN_0t_at_neg = predec;\n}}", out)
        self.assertNotIn("N_0t_at_neg = N_0t_at_neg -", out)
        self.assertEqual(out.count(":mov."), 3)

    def test_stock_blank_line(self):
        stock = PREDEC_STOCK.replace("{\n", "{\n\n")
        self.assertEqual(il.patch_predec(stock).count("N_0t_at_neg = predec;"), 3)

    def test_missing_block_fails(self):
        with self.assertRaises(SystemExit):
            il.patch_predec(PREDEC_STOCK.split("# text    mov.l")[0])
