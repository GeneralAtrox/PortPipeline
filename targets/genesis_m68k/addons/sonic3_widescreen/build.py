"""Only the three verified 2 MiB retail revisions share these instruction boundaries."""
ROMS = {
    "9a2a9a93cdb906628a9dafe6e0e16b2f5505498be12de46b43e69a60d291fc69": 0xcb054a19,
    "d6404843c5ba32486f4c8c744acb7e1932069376960d886b1de37969787d3f9c": 0x18fd6549,
    "f3314b3603fa717cbfecacab3e4b39e03a130d61d058d53fa0acceed17b07012": 0x228cf9ee,
}
HOOK_PCS = (
    0x802, 0x392d8, 0x4968, 0xbbe, 0x39c42, 0x39d1e, 0x3b196,
    0x1938e, 0x193b2, 0x193b8, 0x19478, 0x193ce,
    0x195ee, 0x19628, 0x19678, 0x196c0,
    0x19702, 0x1970a, 0x1975c, 0x19764,
    0x197cc, 0x197d4, 0x19834, 0x1983c,
)
