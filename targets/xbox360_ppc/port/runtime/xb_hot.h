/* Forced include on a hot translated unit only. COFF links contributions
 * with this suffix together, including the indirect dispatch thunks. */
#pragma code_seg(".text$hot")
