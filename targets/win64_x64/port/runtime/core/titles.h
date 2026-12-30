/* What each supported game is called, how it aims and whether it makes sound. */
/* These games aim with the system's pointer. The others turn with the mouse. */
#if defined(W64_D3D11) || defined(W64_ZEMEROTH)
static int mouse_mode=PG_MOUSE_POINTER;
#else
static int mouse_mode=PG_MOUSE_LOOK;
#endif
/* A game that ships no sound cannot prove any. Every other one must be heard. */
#if defined(W64_ZEMEROTH)
enum { SILENT_GAME=1 };
#else
enum { SILENT_GAME=0 };
#endif
#define TITLE(game,stage) const PortConsole port_console={"win64","Win64",game,stage,1280,720,60,PORT_CONSOLE_FPSCAP,0,NULL,NULL,NULL}
#if defined(W64_VAMPIRE_SURVIVORS)
TITLE("Vampire Survivors","W64 Stage 6");
#elif defined(W64_ZEMEROTH)
TITLE("Zemeroth","W64 Stage 7");
#elif defined(W64_TEEWORLDS)
TITLE("Teeworlds","W64 Stage 8");
#elif defined(W64_D3D12)
TITLE("The Witcher 3","W64 Stage 5");
#elif defined(W64_D3D11)
TITLE("Factorio Demo","W64 Stage 4");
#elif defined(W64_GL)
TITLE("SuperTuxKart","W64 Stage 3");
#elif defined(W64_ICD)
TITLE("vkQuake","W64 Stage 2");
#else
const PortConsole port_console={"win64","Win64","Chocolate Doom","W64 Stage 1",320,200,35,PORT_CONSOLE_FPSCAP,0,NULL,NULL,NULL};
#endif
