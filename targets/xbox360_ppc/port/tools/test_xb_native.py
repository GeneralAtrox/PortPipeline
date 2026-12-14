"""Xbox 360 native rewrites must work for direct and indirect guest calls."""
import unittest

from xb_build_flags import native_defines


class NativeDefines(unittest.TestCase):
    def test_body_only(self):
        for manifest in (["81234560"], {"81234560": "game.c"}, {"81234560": {"thunk": False}}):
            with self.subTest(manifest=manifest):
                self.assertEqual(native_defines("fn_81234560", manifest), ["/Dfn_81234560=fn_81234560_tx"])

    def test_indirect_opt_in_is_per_function(self):
        manifest = {"81234560": {"thunk": True}, "81234580": "body only"}
        self.assertEqual(native_defines("fn_81234560", manifest),
                         ["/Dfn_81234560=fn_81234560_tx", "/Dxg_81234560=xg_81234560_tx"])
        self.assertEqual(native_defines("fn_81234580", manifest), ["/Dfn_81234580=fn_81234580_tx"])


if __name__ == "__main__":
    unittest.main()
