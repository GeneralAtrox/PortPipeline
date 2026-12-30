"""Whole XDK bodies from libmatch. Link tuples verify external helpers reached by the fast path."""

CRT = {
    1: {
        (829, "75fa722a0818a192b8c11841445ef5fdee20e70901b667ab95c432bf6896bf87"),
        (829, "830216d9501c6ff2565ccf955aa7f13991cb472ae8c04d03ef54f801ed89beae"),
        (829, "8a59dc426c48c70cd4828be7b8b6ea0b4369c0beca1bade109e0b31ebd46e8ea"),
        (829, "8e20caa6f9e2a923e2738c66942136028029102edbfaa7206119bc1ecc12edcf"),
        (829, "fceb915d9a179f1980cbed79ecf341b29fb159c79fdb01ccc1a05b70db2a2237"),
    },
    4: {
        (170, "8964dcf0d769cb61dd4354feac00491ae8c1b34eb9627a4c5ec2d4350243d395"),
    },
    5: {
        (178, "e1fcf7fc916461a2c414a1e217732d003803a01b8364a6acb293366906fcc724"),
    },
    6: {
        (104, "84d17e172ff5e6bce23b7837cc15439649f685d00b3cdff9cc07cae79a0a88f2"),
    },
    7: {
        (117, "e85ca4198a284fa33b4141d18479ff2edfded90a25e35567ac9d55bd2bccb611"),
    },
    8: {
        (149, "106b501e819fc91bbe63e9d1399d58966a0ad64e9db30078334ccdf21f01fdf8"),
    },
    9: {
        (31, "909b1a39b7337f2fa8d8626167f578bf92643cf163ee37f401893b5b813db166"),
    },
    10: {
        (33, "f028a2bb21a2463601e9046f5105991b09f90af85bae56b363c014dafc609ea6"),
    },
    19: {
        (96, "c3010ed152f76e82a56de41e447b89eba25ae1fdcdfcf2ded2e14b231c21d7f1"),
    },
    21: {
        (139, "5044fc769fb26ae1772d18e3e1ef5ffc16757c910207278cab8d90af3557a7f0"),
    },
    22: {
        (136, "b88e392a72effabe7a1bc73017ee600186707911d4eda5691e692edb744e0c9c"),
    },
    23: {
        (57, "591725832adb8343cdb0b00cb336d17f54bf82c34875ede3bece382072dd0644"),
    },
}

ROUTINES = {
    "xbox.crt.atan2f": {
        "symbol": "xbp_math_atan2f", "shared": "atan2",
        "calling_conv": "cdecl(float y, float x), ret 0, st0 = atan2(y, x)",
        "bodies": {"0d0bdf55d2109243dd459f61a871ebb726dcb8c477dbf262aa1047b2c100c6cb":
                   {"length": 11, "code": {}, "loads": {}}},
    },
    # Both known relative calls are part of the fingerprint. The native
    # branch never calls the error handler. All other exits stay translated.
    "xbox.crt.math_exit": {
        "symbol": "xbp_math_exit", "shared": "__math_exit",
        "calling_conv": "saved control word on stack, ret 0",
        "bodies": {h: {"length": 42, "code": {}, "loads": {}} for h in (
            "320c7bb0e8462bba067f902e04d7e21e4428702187de085efb183114bc7d0cc6",
            "b07b48b08cf7d6d69eb0f1d69564cf93c7b16dbcc3efdb48be5c88b7f89c026a")},
    },
    "xbox.crt.ftol2": {
        "symbol": "xbp_math_ftol2",
        "shared": "__ftol2",
        "calling_conv": "x87 stack, ret 0",
        "bodies": {
            "5333b186c02836974c6f792303aeb2c00d856316b93ccbbe65f51def6ae661b4": {
                "length": 117, "code": {}, "loads": {},
            },
        },
    },
    "xbox.crt.pow": {
        "symbol": "xbp_math_pow",
        "shared": "__CIpow_default",
        "calling_conv": "x87 stack, ret 0",
        "ci": 241,
        "flag": 127,
        "bodies": {
            "645464b8183af29b315cb5028f758ebb37208f1bb5a60d4ec2bc30b5730055db": {
                "length": 527, "code": {127: 5126800}, "loads": {},
                "links": [
                    (77, 18, "05746163579765407a62a229a3c733ace8ac8b0b72610abafe0b92e7fa897e7d"),
                    (114, 21, "2dce0bc1ec224128643a743b9a3cab6795651b19324ae7b387a872b7d615ab3b"),
                    (134, 13, "b0971b5d2cb4945dc056293d2dac8d989fc1d1488b22edb4125e67fdf93c85bd"),
                ],
            },
            "b0adeee2901f4870db749f73483a2654129e7b8b3fd9d3952ab02119ab633207": {
                "length": 527, "code": {127: 2506224}, "loads": {},
                "links": [
                    (77, 18, "05746163579765407a62a229a3c733ace8ac8b0b72610abafe0b92e7fa897e7d"),
                    (114, 21, "2dce0bc1ec224128643a743b9a3cab6795651b19324ae7b387a872b7d615ab3b"),
                    (134, 13, "b0971b5d2cb4945dc056293d2dac8d989fc1d1488b22edb4125e67fdf93c85bd"),
                ],
            },
            "a565ef88ec4d4f9b2b29af80be624bbbac85b5a07b1e7985b8cb28d0fe8db97e": {
                "length": 527, "code": {127: 5209148}, "loads": {},
                "links": [
                    (77, 18, "05746163579765407a62a229a3c733ace8ac8b0b72610abafe0b92e7fa897e7d"),
                    (114, 21, "2dce0bc1ec224128643a743b9a3cab6795651b19324ae7b387a872b7d615ab3b"),
                    (134, 13, "b0971b5d2cb4945dc056293d2dac8d989fc1d1488b22edb4125e67fdf93c85bd"),
                ],
            },
            "08b684f4de126944f4b411734da77f96eb3f2b61f80ae5e3e9a448eda038608b": {
                "length": 527, "code": {127: 13789572}, "loads": {},
                "links": [
                    (77, 18, "05746163579765407a62a229a3c733ace8ac8b0b72610abafe0b92e7fa897e7d"),
                    (114, 21, "2dce0bc1ec224128643a743b9a3cab6795651b19324ae7b387a872b7d615ab3b"),
                    (134, 13, "b0971b5d2cb4945dc056293d2dac8d989fc1d1488b22edb4125e67fdf93c85bd"),
                ],
            },
        },
    },
    "xbox.d3dx.transform": {
        "symbol": "xbp_math_transform",
        "shared": "_D3DXVec3Transform@12",
        "calling_conv": "stdcall(out, vec3, matrix), ret 12, eax = out",
        "bodies": {
            "7cb3e78dce201353fae9a1ead4f6393fc05a7b862f199e37b7ed2d7c47de6465": {
                "length": 139, "code": {}, "loads": {},
            },
        },
    },
    "xbox.d3dx.transpose": {
        "symbol": "xbp_math_transpose",
        "shared": "_D3DXMatrixTranspose@8",
        "calling_conv": "stdcall(out, matrix), ret 8, eax = out",
        "bodies": {
            "82f8b720db01ca44d029032b0a2d9c499e95fc5d47a4f3e2da90245c081ec110": {
                "length": 109, "code": {}, "loads": {},
            },
        },
    },
    "xbox.crt.sin": {
        "symbol": "xbp_math_sin",
        "shared": "__CIsin",
        "calling_conv": "x87 stack, ret 0",
        "ci": 254,
        "flag": 60,
        "bodies": {
            "82ea29d7d77cb2f3a59bd1cf4d0edba53cb123cdc5ad23adb98177736d0c2030": {
                "length": 174, "code": {60: 13789572}, "loads": {},
                "links": [
                    (7, 17, "e99fe285821487437f194973f35589f4241fab005a514ee19c3c3f3c65c3ca40"),
                    (67, 13, "b0971b5d2cb4945dc056293d2dac8d989fc1d1488b22edb4125e67fdf93c85bd"),
                ],
            },
        },
    },
    "xbox.crt.cos": {
        "symbol": "xbp_math_cos",
        "shared": "__CIcos",
        "calling_conv": "x87 stack, ret 0",
        "ci": 255,
        "flag": 60,
        "bodies": {
            "5ed296c6d452f67337111106ce604df2f23ade0c3a6763eacedcbc936e754e7a": {
                "length": 174, "code": {60: 13789572}, "loads": {},
                "links": [
                    (7, 17, "e99fe285821487437f194973f35589f4241fab005a514ee19c3c3f3c65c3ca40"),
                    (67, 13, "b0971b5d2cb4945dc056293d2dac8d989fc1d1488b22edb4125e67fdf93c85bd"),
                ],
            },
        },
    },
    "xbox.crt.sqrt": {
        "symbol": "xbp_math_sqrt",
        "shared": "__CIsqrt",
        "calling_conv": "x87 stack, ret 0",
        "ci": 250,
        "flag": 64,
        "bodies": {
            "92c368907053726ff4b6e87baad75c74a730860f3f4ab335a4e0c83f71ea650c": {
                "length": 186, "code": {64: 13789572}, "loads": {},
                "links": [
                    (7, 17, "e99fe285821487437f194973f35589f4241fab005a514ee19c3c3f3c65c3ca40"),
                    (71, 13, "b0971b5d2cb4945dc056293d2dac8d989fc1d1488b22edb4125e67fdf93c85bd"),
                ],
            },
        },
    },
}
