/* Guest animated pointers are composed only for desktop presentation.
 * Keep the original indices, screenshot, frame hash and replay unchanged. */
#include "w32_files.h"
#include "w32_loader.h"
#include "w32_history.h"
#include "w32_windows.h"

typedef struct { char name[260]; u32 frames,jiffies; } Pointer;
static Pointer pointers[64];
static HCURSOR current;
static char loaded[260];
static u32 *surface;
static u32 capacity;

void w_state_cursor(Snapshot *s) { SAVE(pointers); }

void w_drop_cursor(void)
{
    if (current) DestroyCursor(current);
    current=NULL; loaded[0]=0;
    free(surface); surface=NULL; capacity=0;
}

static u32 load(const char *name)
{
    WPath path;
    if (!w_path(&path,name,0)) return 0;
    for (u32 i=0;i<64;++i)
        if (!_stricmp(pointers[i].name,path.media)) return 0x30000+i;
    FILE *file=NULL;
    if (fopen_s(&file,path.media,"rb")) return 0;
    u32 header[14];
    int ok=fread(header,sizeof header,1,file)==1 && header[0]==0x46464952 &&
        header[2]==0x4e4f4341 && header[3]==0x68696e61 && header[4]==36;
    fclose(file);
    if (!ok || !header[7] || header[7]>256) return 0;
    for (u32 i=0;i<64;++i) if (!pointers[i].name[0]) {
        Pointer *p=pointers+i;
        strcpy_s(p->name,sizeof p->name,path.media);
        p->frames=header[7]; p->jiffies=header[12] ? header[12] : 1;
        if (w_trace) fprintf(stderr,"cursor %s steps=%u\n",name,p->frames);
        return 0x30000+i;
    }
    return 0;
}

u32 w_load_pointer(u32 name,int from_file)
{
    if (from_file) return load(w_str(name));
    const char *leaf=name>65535 ? w_str(name) :
        name==32514 ? "HOURGLASS" : name==32649 ? "HAND_LINK" : name==32651 ? "QUESTIONMARK" : "CURSOR";
    char path[260];
    if (strlen(leaf)<230 && !strpbrk(leaf,".\\/:")) {
        snprintf(path,sizeof path,GUEST_ROOT "CURSORS\\%s.ANI",leaf);
        u32 id=load(path);
        if (id) return id;
    }
    return 0x20000+(name&65535);
}

u32 *w_pointer_frame(u32 *pixels,u32 width,u32 height)
{
    u32 index=w_visible_pointer()-0x30000;
    if (index>=64 || !pointers[index].name[0] || w_x>=width || w_y>=height) return pixels;
    Pointer *ptr=pointers+index;
    if (strcmp(loaded,ptr->name)) {
        if (current) DestroyCursor(current);
        current=LoadCursorFromFileA(ptr->name);
        strcpy_s(loaded,sizeof loaded,ptr->name);
    }
    if (!current) return pixels;
    if (width*height>capacity) {
        u32 *next=realloc(surface,(size_t)width*height*4);
        if (!next) return pixels;
        surface=next; capacity=width*height;
    }
    HDC dc=CreateCompatibleDC(NULL);
    if (!dc) return pixels;
    BITMAPINFO info={0};
    info.bmiHeader.biSize=40; info.bmiHeader.biWidth=32; info.bmiHeader.biHeight=-32;
    info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
    void *bits=NULL;
    HBITMAP bmp=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,NULL,0);
    if (!bmp) { DeleteDC(dc); return pixels; }
    SelectObject(dc,bmp);
    u32 cols=width-w_x<32 ? width-w_x : 32,rows=height-w_y<32 ? height-w_y : 32;
    for (u32 i=0;i<rows;++i) memcpy((u32 *)bits+i*32,pixels+(w_y+i)*width+w_x,cols*4);
    u32 step=(u32)(((u64)w_ms*60/1000/ptr->jiffies)%ptr->frames);
    if (DrawIconEx(dc,0,0,current,32,32,step,NULL,DI_NORMAL)) {
        GdiFlush();
        memcpy(surface,pixels,(size_t)width*height*4);
        for (u32 i=0;i<rows;++i) memcpy(surface+(w_y+i)*width+w_x,(u32 *)bits+i*32,cols*4);
        pixels=surface;
    }
    DeleteDC(dc); DeleteObject(bmp);
    return pixels;
}
