/* Include only in units whose writable statics belong to the guest machine.
 * Separate PE sections keep the SDK's private tables (including lib_ctx's
 * HostCoro pointers) together without copying the CRT, device or file state.
 * The loader supplies their exact bounds, including zero-initialised data. */
#if defined(_M_IX86) && !defined(__SANITIZE_ADDRESS__)
#pragma data_seg(".dcdata")
#pragma bss_seg(".dcbss")
#endif
