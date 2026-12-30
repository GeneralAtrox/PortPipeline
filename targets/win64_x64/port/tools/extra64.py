"""Named PE32+ imports introduced by the Win64 OpenGL and audio packs."""
EXTRA = {
    "rpcrt4": ["UuidCreate","UuidCreateSequential"],
    "advapi32": ["CryptAcquireContextA","CryptGenRandom","CryptReleaseContext","SystemFunction036"],
    "libopenglrecorder": """
        ogrInitConfig ogrSetSavedName ogrPrepareCapture ogrCapture ogrStopCapture ogrDestroy
        ogrRegGeneralCallback ogrRegStringCallback ogrRegIntCallback ogrCapturing
        ogrRegReadPixelsFunction ogrRegPBOFunctions
    """.split(),
    "avrt": """
        AvRevertMmThreadCharacteristics AvSetMmThreadCharacteristicsW AvSetMmThreadPriority
    """.split(),
    "dnsapi": """
        DnsFree DnsQuery_W
    """.split(),
    "gdi32": """
        ChoosePixelFormat DescribePixelFormat GetPixelFormat SetPixelFormat SwapBuffers
    """.split(),
    "hid": """
        HidD_GetAttributes HidD_GetHidGuid HidD_SetOutputReport
    """.split(),
    "iphlpapi": """
        GetAdaptersAddresses
    """.split(),
    "kernel32": """
        GetFileSize GetFileSizeEx HeapReAlloc MoveFileExA MoveFileA FatalAppExitA LocalFileTimeToFileTime CreateMutexA ReleaseMutex
        AreFileApisANSI CreateFileMappingW CreateMutexW DeleteFileA DeleteFileW FlushFileBuffers
        FlushViewOfFile FormatMessageA GetDiskFreeSpaceA GetDiskFreeSpaceW GetFileAttributesA
        GetFileAttributesExW GetFullPathNameA GetSystemTime GetTempPathA GetTempPathW GetTempPath2W GetVersionExW
        HeapCompact HeapCreate HeapDestroy HeapSize HeapValidate LockFile LockFileEx SetEndOfFile
        UnlockFile UnlockFileEx
        AddVectoredExceptionHandler CancelIo CreateEventW CreateFileA CreateSemaphoreA
        CreateSemaphoreW DuplicateHandle FormatMessageW GetCurrentThread GetEnvironmentVariableW
        GetHandleInformation GetLocaleInfoA GetModuleHandleExW GetOverlappedResult
        GetProcessAffinityMask GetShortPathNameW GetThreadContext GetThreadPriority GetTickCount
        GetTimeZoneInformation GlobalAlloc GlobalMemoryStatusEx IsDBCSLeadByteEx IsDebuggerPresent
        OpenProcess OutputDebugStringW RaiseException ReleaseSemaphore
        RemoveVectoredExceptionHandler ResumeThread RtlAddFunctionTable RtlCaptureContext
        RtlLookupFunctionEntry RtlUnwindEx RtlVirtualUnwind SetConsoleTextAttribute SetFilePointerEx
        SetLastError SetProcessAffinityMask SetThreadContext SuspendThread SystemTimeToFileTime
        TryEnterCriticalSection UnhandledExceptionFilter WaitForMultipleObjects
        WaitForSingleObjectEx __C_specific_handler
    """.split(),
    "libcurl": """
        curl_easy_cleanup curl_easy_init curl_easy_perform curl_easy_setopt curl_easy_strerror
        curl_global_cleanup curl_global_init curl_slist_append curl_slist_free_all
    """.split(),
    "ole32": """
        CLSIDFromString CoCreateInstance CoInitialize PropVariantClear StringFromCLSID
    """.split(),
    "opengl32": """
        glClear glClearColor glFinish glFlush glGetError glGetIntegerv glGetString glReadPixels
        glAlphaFunc glOrtho glBindTexture glBlendFunc glClearDepth glClearStencil glColor4f glColorMask glColorPointer
        glCopyTexSubImage2D glCullFace glDeleteTextures glDepthFunc glDepthMask glDisable
        glDisableClientState glDrawArrays glDrawBuffer glDrawElements glEnable glEnableClientState
        glFrontFace glGenTextures glGetBooleanv glGetFloatv glGetTexParameteriv glIsTexture
        glLoadIdentity glLoadMatrixf glMatrixMode glMultMatrixf glNormalPointer glPixelStorei
        glPolygonMode glPolygonOffset glReadBuffer glScissor glStencilMask glTexCoordPointer
        glTexImage2D glTexParameterf glTexParameteri glTexSubImage2D glVertexPointer wglShareLists
        glViewport wglCreateContext wglDeleteContext wglGetCurrentContext wglGetCurrentDC
        wglGetProcAddress wglMakeCurrent wglSwapBuffers
    """.split(),
    "sdl2": """
        SDL_GL_CreateContext SDL_GL_DeleteContext SDL_GL_GetDrawableSize SDL_GL_GetProcAddress
        SDL_GL_SetAttribute SDL_GL_SetSwapInterval SDL_GL_SwapWindow SDL_GameControllerGetJoystick
        SDL_GameControllerMapping SDL_GameControllerRumble SDL_GetDesktopDisplayMode
        SDL_GetDisplayDPI SDL_GetDisplayMode SDL_GetDisplayOrientation SDL_GetNumDisplayModes
        SDL_GetNumTouchDevices SDL_GetWindowPixelFormat SDL_GetWindowPosition SDL_GetWindowWMInfo
        SDL_HapticClose SDL_HapticOpenFromJoystick SDL_HapticRumbleInit SDL_HapticRumblePlay
        SDL_HapticSetAutocenter SDL_HasAVX2 SDL_HasSSE41 SDL_HasScreenKeyboardSupport
        SDL_JoystickCurrentPowerLevel SDL_JoystickInstanceID SDL_JoystickNumButtons SDL_NumSensors
        SDL_RaiseWindow SDL_SensorClose SDL_SensorFromInstanceID SDL_SensorGetDeviceType
        SDL_SensorGetInstanceID SDL_SensorOpen SDL_SetTextInputRect SDL_SetWindowPosition
        SDL_SetWindowResizable SDL_ShowCursor SDL_Vulkan_CreateSurface SDL_Vulkan_GetDrawableSize
        SDL_Vulkan_GetInstanceExtensions SDL_Vulkan_GetVkGetInstanceProcAddr SDL_WarpMouseGlobal
        SDL_setenv
    """.split(),
    "setupapi": """
        SetupDiDestroyDeviceInfoList SetupDiEnumDeviceInterfaces SetupDiGetClassDevsW
        SetupDiGetDeviceInterfaceDetailW
    """.split(),
    "shell32": """
        SHGetSpecialFolderPathW
    """.split(),
    "ucrt": """
        remove setbuf cosh tanh _close _open _wopen wcstombs
        ___lc_codepage_func ___mb_cur_max_func __argc __argv __doserrno __getmainargs __initenv
        __iob_func __lconv_init __set_app_type _acmdln _aligned_free _aligned_malloc _amsg_exit
        _ctime64 _difftime64 _fdopen _filelengthi64 _findclose _fmode _fstat64 _getcwd _getpid
        _hypot _lock _lseeki64 _mktime64 _onexit _read setjmp _setjmp __intrinsic_setjmpex _snprintf _stat64 _ultoa _unlock
        _vsnprintf _vsnwprintf _waccess _wchdir _wfindfirst64 _wfindnext64 _wfullpath _wgetcwd
        _wstat64 atol fgetpos fopen fprintf frexp fsetpos getc getwc isalnum iscntrl islower isupper
        iswctype log10 mbstowcs printf putc putwc rewind setlocale sinh sprintf sscanf strcat
        strcoll strxfrm towlower towupper ungetwc vfprintf wcscmp wcscoll wcscpy wcsftime wcsxfrm
    """.split(),
    "user32": """
        ClientToScreen CreateWindowExW DefWindowProcW DispatchMessageW EmptyClipboard
        GetForegroundWindow PeekMessageW PostQuitMessage RegisterClassExW SetClipboardData
        TranslateMessage
    """.split(),
    "winmm": """
        timeEndPeriod timeGetTime waveInAddBuffer waveInClose waveInGetDevCapsW waveInGetNumDevs
        waveInOpen waveInPrepareHeader waveInReset waveInStart waveInStop waveInUnprepareHeader
        waveOutClose waveOutGetDevCapsW waveOutGetNumDevs waveOutOpen waveOutPrepareHeader
        waveOutUnprepareHeader waveOutWrite waveInGetDevCapsA waveOutGetDevCapsA
        waveOutGetPosition waveOutReset waveOutGetErrorTextW
        midiInClose midiInGetDevCapsA midiInGetErrorTextA midiInGetNumDevs midiInOpen midiInStart midiInStop
    """.split(),
    "ws2_32": """
        WSAConnect WSARecvFrom WSASendTo freeaddrinfo getaddrinfo
    """.split(),
    "wsock32": """
        WSACleanup WSAGetLastError WSAStartup __WSAFDIsSet accept bind closesocket connect
        gethostbyaddr gethostbyname getsockname getsockopt htonl htons inet_addr recv send inet_ntoa ioctlsocket listen
        ntohl ntohs recvfrom select sendto setsockopt shutdown socket
    """.split(),
}
