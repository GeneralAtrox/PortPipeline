"""Exact PPC and generated-body SHA-256 prefixes (128 bits), indexed by first word and byte count."""

SIGNATURES = [
    ("cos", "dbe1fff8", 196, "1e1f697e604055e22fb07ba615e05ad7", "46212e6ec1ef44cc20197f11fa858a05"),
    ("cos", "dbe1fff8", 196, "6c8550d673ba367f080f58b0d06457be", "f095128dcd3f5bea40471ae8a5ea7f3f"),
    ("cos", "dbe1fff8", 196, "bbec09d155b0383935620b81bc9c732f", "a13bfad93dc8b25a385331dc92430f5d"),
    ("memcmp", "7c6b1b78", 60, "6a43b093b6811d49894da1a481d2e092", "01202f8679d052b6efc0249f88fcac30"),
    ("memcpy", "f861fff8", 1056, "848a111a1f9ae812cf2277cdc34f2288", "021ec0705e798669b53c355e782051ec"),
    ("memcpy", "f861fff8", 1056, "f848c76137aa80fcf2cad3c8f8fab70b", "d27c091ae2a608c7e0b0d47bb4768e9d"),
    ("memcpy", "f861fff8", 1160, "b58acfd13eca317586498bdc5d3631b3", "56c8aa2b028c525bdfd0aada63af71e4"),
    ("memmove", "7c032000", 188, "0f8d5ff9ff5a9e268ac2974a44f86874", "456097ef1b1572c350c57f6f14292637"),
    ("memmove", "7c032000", 188, "19301c3498fe64ce814a0459f3304531", "bdfd71b4ba0c625f386008cfb7a8856a"),
    ("memmove", "7c032000", 188, "2c42f540d7125391380a2bdd3615c63c", "1c9bd60cafe7b56cf3bfa154e8aeb805"),
    ("memmove", "7c032000", 188, "2c42f540d7125391380a2bdd3615c63c", "b263c654a8159d22a88acd421e79822a"),
    ("memmove", "7c032000", 188, "2edf839bba5ee83d75d76fec5110b61e", "55aa860edcf670cf26cf81468db554d7"),
    ("memmove", "7c032000", 188, "443a89c3e7e1ef717ad2cddb2e1c59d4", "3ea7ded0bda5188feeae6adbf192de2c"),
    ("memset", "38050001", 160, "b89e717560e2a52f7975ff89a362a830", "1c3a10c1920e572873195ea9700f1125"),
    ("pow", "7d8802a6", 1252, "0fe9ec041782f2e2c76bd90f71ec5654", "ceec456e7fa35eb71ee94e27b3316490"),
    ("pow", "7d8802a6", 1252, "20908d4007ae877dd27531889586baf5", "5bda62bf39f76ec2b21a6f0fa5d1698a"),
    ("pow", "7d8802a6", 1260, "1ac3ec115b8b03b7c649937bb0b908b3", "61cc17ec342fb564b1b9dc628550bbca"),
    ("sin", "dbc1fff0", 224, "178340fad0d5017ea74fb78fc362082e", "77caf7a14a8896ca70ef1d3a7665b192"),
    ("sin", "dbc1fff0", 224, "72651125e5fcae10f1f32e134f96a117", "1099b5f1eccb4ed70f3d3804cc3e9366"),
    ("sin", "dbc1fff0", 224, "b3425b6c5da280c0f45518f66a7c96a2", "2eba68ca6cc74a200ef1ef4fb3cff705"),
    ("sqrt", "fc20082c", 8, "1adef1223194cbdeaf327b3843dc80ca", "143283445f01fbc0726c1677cc465b73"),
    ("xmemcpy", "7d8802a6", 352, "88e74d205b092bb0ead42a88b8b0f0eb", "250867a0079a026d05cf130a8fc925f3"),
    ("xmemcpy", "7d8802a6", 736, "2b6cbd8ae1ef14d4e0db108c8da19c9a", "e1be83bfaa582f24d49d81d03fcb607a"),
]

# Masked lis/lfd and lis/addi pairs. Each linked constant pool retains its own C digest.
RELOCATED = [
    ("atan2", "3d600000d8210010d8410018396b0000", 304, "ed87ba0e42ff9365ad13addf956ac3a7", "c10d9ba852883ef0d0767f1a59af09a0"),
    ("atan2", "3d600000d8210010d8410018396b0000", 304, "ed87ba0e42ff9365ad13addf956ac3a7", "ba96574d4c826bcb380c09e9101f1e36"),
    ("atan2", "3d600000d8210010d8410018396b0000", 304, "ed87ba0e42ff9365ad13addf956ac3a7", "f79c54bcbac9165ef4c837cd1300de64"),
    ("floor", "fd800e5e3d600000fd600a103d400000", 60, "0211fd170bad71402620a9ef58dc2f98", "81ef4f461975851f0609b63be7a0f796"),
    ("floor", "fd800e5e3d600000fd600a103d400000", 60, "0211fd170bad71402620a9ef58dc2f98", "8bb99569a0b4b854d1d7a6bd08dc0ef0"),
    ("floor", "fd800e5e3d600000fd600a103d400000", 60, "0211fd170bad71402620a9ef58dc2f98", "195ffcd9b2c83f899c2dbdc90099b7e0"),
]
