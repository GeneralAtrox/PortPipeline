API(dsetup, DirectXSetupGetVersion, 2, create_ddraw)
API(ddraw, DirectDrawCreate, 3, create_ddraw)
API(ddraw, DirectDrawEnumerateA, 2, create_ddraw)
#if !defined(W32_REGISTER) || !defined(W32_HAS_D3D7)
API(ddraw, DirectDrawCreateEx, 4, detect)
API(ddraw, DirectDrawEnumerateExA, 3, detect)
#endif
