/* A supplied, frame-indexed input route for headless verification. Repeating
   frames after a rewind repeats their events, because nothing here has state
   beyond the parsed file. The first line is the last frame; then one event per
   line: "F scan down", "F move x y", "F button mask", "F wheel n" or "F shot name". */
#include "w64.h"

enum { ROUTE_KEY,ROUTE_MOVE,ROUTE_BUTTON,ROUTE_WHEEL,ROUTE_SHOT };
typedef struct RouteStep { u32 frame,kind,a,b; char name[32]; } RouteStep;
static RouteStep steps[2048];
static u32 last,count,shots;

static int parse(const char *line,RouteStep *s)
{
    char word[32];
    if(sscanf(line,"%u %31s",&s->frame,word)!=2 || !s->frame || s->frame>=last) return 0;
    if(!strcmp(word,"move")){
        s->kind=ROUTE_MOVE;
        return sscanf(line,"%*u %*s %u %u",&s->a,&s->b)==2 && s->a<32768 && s->b<32768;
    }
    if(!strcmp(word,"button")){
        s->kind=ROUTE_BUTTON;
        return sscanf(line,"%*u %*s %u",&s->a)==1 && s->a<8;
    }
    if(!strcmp(word,"wheel")){
        int n=0;
        s->kind=ROUTE_WHEEL;
        int ok=sscanf(line,"%*u %*s %d",&n)==1 && n>=-20 && n<=20;
        s->a=(u32)n;return ok;
    }
    if(!strcmp(word,"shot")){
        s->kind=ROUTE_SHOT;shots++;
        return sscanf(line,"%*u %*s %31[a-z0-9_]",s->name)==1;
    }
    s->kind=ROUTE_KEY;
    /* Scan 63 is F6, which belongs to the rewind host. */
    return sscanf(line,"%*u %u %u",&s->a,&s->b)==2 && s->a<512 && s->a!=63 && s->b<2;
}

/* Returns the last frame, or 0 for a missing or malformed route. */
u32 w_route_load(const char *path)
{
    char line[128];
    FILE *file=fopen(path,"r");
    if(!file) return 0;
    count=shots=0;
    int ok=fgets(line,sizeof line,file) && sscanf(line,"%u",&last)==1 && last>=240 && last<=360000;
    while(ok && fgets(line,sizeof line,file)){
        if(line[strspn(line," \t\r\n")]==0 || line[0]=='#') continue;
        ok=count<2048 && parse(line,steps+count);
        if(ok) count++;
    }
    fclose(file);
    return ok?last:0;
}

int w_route_has_shots(void){return shots!=0;}

/* Apply this frame's events. Returns the capture name when one is due. */
const char *w_route_play(Machine *m)
{
    const char *shot=NULL;
    Device *d=&m->d;
    for(u32 i=0;i<count;i++){
        const RouteStep *s=steps+i;
        if(s->frame!=d->frames) continue;
        switch(s->kind){
        case ROUTE_KEY:w_event(m,s->a,(int)s->b);break;
        case ROUTE_MOVE:d->dx=(s32)s->a-d->mouse_x;d->dy=(s32)s->b-d->mouse_y;break;
        case ROUTE_BUTTON:d->buttons=s->a;break;
        case ROUTE_WHEEL:d->wheel=(s32)s->a;break;
        default:shot=s->name;
        }
    }
    return shot;
}
