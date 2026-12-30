/* DirectInput8 A/W. Standard keyboard, mouse and joystick layouts.
   State, queued transitions and independent immediate cursors live in guest RAM. */
#include "base.h"
#include "w64.h"
#define INVALID_ARG 0x80070057u
#define NO_DEVICE 0x80070074u
#define NO_INTERFACE 0x80004002u
enum { ROOT, KEYBOARD, MOUSE, PAD };
static const u32 ids[]={0,0x6f1d2b61,0x6f1d2b60,0x6f1d2b70};
static const u32 types[]={0,0x413,0x212,0x115};
static const char *const labels[]={"","Keyboard","Mouse","Gamepad"};

typedef struct Event { u32 offset,data,time,sequence; u64 app; } Event;
typedef struct Buffer {
    u64 events,next;
    u32 capacity,first,count,sequence,overflow,relative,cooperative;
    u32 pad[16],origin[5];
    u16 mapping[256]; /* offset+1, zero means excluded by SetDataFormat */
} Buffer;
static Buffer *buffer(Machine *m,u64 obj){return (Buffer *)M(obj+304,sizeof(Buffer));}

static int attached(u32 kind)
{
    HostPad pad[HOST_PADS]={0};
    return kind!=PAD || (host_pads_read(pad)&1);
}
static u64 object(Machine *m,u32 kind,u32 wide,u64 out)
{
    u32 count=kind?32:11;
    u64 obj=w_alloc(m,kind?304+sizeof(Buffer):48+8*count);
    PUT(out,8,obj);
    if(!obj) return 0x8007000e;
    PUT(obj,8,obj+48);PUT(obj+8,4,1);PUT(obj+12,4,kind);PUT(obj+16,4,wide);
    for(u32 k=0;k<count;k++) PUT(obj+48+8*k,8,INPUTPROC+8*k);
    if(kind){
        Buffer *q=buffer(m,obj);
        q->relative=kind==MOUSE;
        q->next=GET(m->d.scratch+120,8);PUT(m->d.scratch+120,8,obj);
    }
    return 0;
}
static void describe(Machine *m,u64 p,u32 kind,u32 wide,u32 size)
{
    memset(M(p,size),0,size);
    PUT(p,4,size);
    for(u32 i=4;i<=20;i+=16){
        PUT(p+i,4,ids[kind]);PUT(p+i+4,4,0x11cfd5a0);
        PUT(p+i+8,8,0x000054534544c7bfull);
    }
    PUT(p+36,4,types[kind]);
    u32 stride=wide?2:1;
    for(u32 i=0;labels[kind][i];i++){
        PUT(p+40+i*stride,1,labels[kind][i]);
        PUT(p+40+(260+i)*stride,1,labels[kind][i]);
    }
}
static u64 root(Machine *m,u32 k,u32 wide)
{
    u64 b=A(1),c=A(2),context=A(3);
    if(k==4){
        if(!c) return INVALID_ARG;
        u32 size=wide?1100:580;
        u64 p=w_alloc(m,size);
        if(!p) return 0x8007000e;
        for(u32 i=1;i<=3;i++){
            u32 cls=i==MOUSE?2:i==KEYBOARD?3:4;
            if(b && b!=1 && b!=cls && b!=(types[i]&255)) continue;
            if(!attached(i)) continue;
            describe(m,p,i,wide,size);
            if(!(u32)w_call(m,c,p,context,0,0)) break;
        }
        w_free(m,p);return 0;
    }
    if(k==3 || k==5){
        if(!b || (k==3 && !c)) return INVALID_ARG;
        if(k==3) PUT(c,8,0);
        for(u32 i=1;i<=3;i++) if(GET(b,4)==ids[i] && attached(i))
            return k==3?object(m,i,wide,c):0;
        return NO_DEVICE;
    }
    return 0x80004001;
}
static int layout(u32 kind,u32 size)
{
    if(kind==KEYBOARD) return size==256;
    if(kind==MOUSE) return size==16 || size==20;
    return size==80 || size==272;
}
static int pad_state(u32 *v)
{
    static const u32 buttons[]={HOST_PAD_A,HOST_PAD_B,HOST_PAD_X,HOST_PAD_Y,
        HOST_PAD_LB,HOST_PAD_RB,HOST_PAD_BACK,HOST_PAD_START,HOST_PAD_L3,HOST_PAD_R3};
    HostPad pads[HOST_PADS]={0};
    if(!(host_pads_read(pads)&1)) return 0;
    HostPad pad=pads[0];
    s8 x=0,y=0;host_pad_right_stick(0,&x,&y);
    v[0]=32768+256*pad.x;v[1]=32768+256*pad.y;
    v[2]=32768+128*((int)pad.l-pad.r);
    v[3]=32768+256*x;v[4]=32768+256*y;v[5]=~0u;
    if(pad.buttons&HOST_PAD_UP) v[5]=0;
    else if(pad.buttons&HOST_PAD_RIGHT) v[5]=9000;
    else if(pad.buttons&HOST_PAD_DOWN) v[5]=18000;
    else if(pad.buttons&HOST_PAD_LEFT) v[5]=27000;
    for(u32 i=0;i<10;i++) v[6+i]=pad.buttons&buttons[i]?128:0;
    return 1;
}
static u32 pad_offset(u32 i){return i<5?4*i:i==5?32:48+i-6;}
static void push(Machine *m,Buffer *q,u32 offset,u32 data)
{
    if(!q->mapping[offset]) return;
    offset=q->mapping[offset]-1;
    if(q->count==q->capacity){
        q->first=(q->first+1)%q->capacity;q->count--;q->overflow=1;
    }
    u32 slot=(q->first+q->count++)%q->capacity;
    Event e={offset,data,m->d.ms,++q->sequence,0};
    memcpy(M(q->events+sizeof e*slot,sizeof e),&e,sizeof e);
}
static void change(Machine *m,u32 kind,u32 offset,u32 data)
{
    for(u64 obj=GET(m->d.scratch+120,8);obj;obj=buffer(m,obj)->next){
        if(GET(obj+12,4)!=kind || !GET(obj+20,4)) continue;
        Buffer *q=buffer(m,obj);
        if(!q->capacity) continue;
        if(kind==PAD){
            u32 v[16];
            if(!pad_state(v)) continue;
            for(u32 j=0;j<16;j++) if(v[j]!=q->pad[j]){
                push(m,q,pad_offset(j),j<5 && q->relative?v[j]-q->pad[j]:v[j]);
                q->pad[j]=v[j];
            }
        }else{
            u32 value=data;
            if(kind==MOUSE && offset<8 && !q->relative)
                value=(u32)(offset?m->d.mouse_y:m->d.mouse_x);
            push(m,q,offset,value);
        }
    }
}
static u64 property(Machine *m,u64 obj,u64 id,u64 p,int set)
{
    if(!p || GET(p,4)!=20 || GET(p+4,4)!=16 || GET(p+8,8)) return INVALID_ARG;
    if(id!=1 && id!=2) return 0x80004001;
    Buffer *q=buffer(m,obj);
    if(!set){PUT(p+16,4,id==1?q->capacity:q->relative);return 0;}
    if(GET(obj+20,4)) return 0x800700aa;
    u32 n=(u32)GET(p+16,4);
    if(id==2){
        if(n>1) return INVALID_ARG;
        q->relative=n;return 0;
    }
    if(n>65536) return INVALID_ARG;
    u64 events=n?w_alloc(m,n*sizeof(Event)):0;
    if(n && !events) return 0x8007000e;
    w_free(m,q->events);q->events=events;q->capacity=n;
    q->first=q->count=q->overflow=0;return 0;
}
static u64 read_events(Machine *m,u64 obj,u32 stride,u64 out,u64 count)
{
    if(!GET(obj+20,4)) return 0x8007000c;
    if(!count || (stride!=16 && stride!=24) || U(4)>1) return INVALID_ARG;
    Buffer *q=buffer(m,obj);
    if(!q->capacity) return 0x80040207;
    w_pump_input(m);
    u32 n=(u32)GET(count,4),status=q->overflow;
    if(n>q->count) n=q->count;
    for(u32 i=0;out && i<n;i++){
        u32 slot=(q->first+i)%q->capacity;
        memcpy(M(out+(u64)i*stride,stride),R(q->events+slot*sizeof(Event),stride),stride);
    }
    if(!U(4)){
        q->first=(q->first+n)%q->capacity;q->count-=n;q->overflow=0;
    }
    PUT(count,4,n);return status;
}
typedef struct Control { u32 offset,type,index,guid; } Control;
static u32 controls(u32 kind){return kind==KEYBOARD?256:kind==MOUSE?5:16;}
static Control control(u32 kind,u32 i)
{
    u32 keys=kind==KEYBOARD,mouse=kind==MOUSE;
    u32 button=keys || i>=(mouse?2u:6u),pov=kind==PAD && i==5;
    Control c;
    c.type=button?4:pov?16:mouse?1:2;
    c.index=keys?i:button?i-(mouse?2:6):pov?0:i;
    c.offset=keys?i:mouse?(button?12+c.index:4*i):pad_offset(i);
    c.guid=keys?0x55728220:button?0xa36d02f0:pov?0xa36d02f2:0xa36d02e0+i+(i>=3?17:0);
    return c;
}
static u64 configure(Machine *m,u64 obj,u32 kind,u64 p)
{
    if(GET(obj+20,4)) return 0x800700aa;
    if(!p || GET(p,4)!=32) return INVALID_ARG;
    u32 flags=(u32)GET(p+8,4),size=(u32)GET(p+12,4),n=(u32)GET(p+16,4);
    u64 rows=GET(p+24,8);
    if(flags>2 || !size || size>4096 || n>512 ||
       (n?(GET(p+4,4)!=24 || !rows):!layout(kind,size))) return INVALID_ARG;
    u16 mapping[256]={0};
    if(!n) for(u32 i=0;i<256;i++) mapping[i]=(u16)(i+1);
    for(u32 j=0;j<n;j++){
        u64 row=rows+24*j,ptr=GET(row,8);
        u32 guid=ptr?(u32)GET(ptr,4):0,offset=(u32)GET(row+8,4),type=(u32)GET(row+12,4);
        u32 index=(type>>8)&65535,found=0;
        for(u32 i=0;i<controls(kind);i++){
            Control c=control(kind,i);
            if(mapping[c.offset] || !(type&c.type) || (guid && guid!=c.guid) ||
               (index!=65535 && index!=c.index)) continue;
            u32 width=c.type==4?1:4;
            if(offset>=size || width>size-offset) return INVALID_ARG;
            mapping[c.offset]=(u16)(offset+1);found=1;break;
        }
        if(!found && !(type&0x80000000u)) return INVALID_ARG;
    }
    Buffer *q=buffer(m,obj);
    if(flags) q->relative=flags==2;
    memcpy(q->mapping,mapping,sizeof mapping);
    PUT(obj+24,4,size);return 0;
}
static u64 objects(Machine *m,u32 kind,u32 wide)
{
    u64 fn=A(1),context=A(2);
    if(!fn) return INVALID_ARG;
    u32 size=wide?576:316,filter=U(3);
    u32 count=controls(kind);
    u64 p=w_alloc(m,size);
    if(!p) return 0x8007000e;
    for(u32 i=0;i<count;i++){
        Control c=control(kind,i);
        if(filter && !(filter&c.type)) continue;
        memset(M(p,size),0,size);PUT(p,4,size);PUT(p+4,4,c.guid);
        PUT(p+8,4,kind==KEYBOARD?0x11cfd33c:0x11cfc9f3);PUT(p+12,8,0x000054534544c7bfull);
        PUT(p+20,4,c.offset);PUT(p+24,4,c.type|(c.index<<8));
        const char *text=kind==KEYBOARD?"Key":c.type==4?"Button":c.type==16?"POV":"Axis";
        for(u32 j=0;text[j];j++) PUT(p+32+j*(wide?2:1),1,text[j]);
        if(!(u32)w_call(m,fn,p,context,0,0)) break;
    }
    w_free(m,p);return 0;
}
static u64 read_state(Machine *m,u64 obj,u32 kind,u32 size,u64 p)
{
    if(!GET(obj+20,4)) return 0x8007000c;
    if(!p || size!=GET(obj+24,4)) return INVALID_ARG;
    w_pump_input(m);
    Device *d=&m->d;
    Buffer *q=buffer(m,obj);
    memset(M(p,size),0,size);
    u32 v[16]={0};
    if(kind==MOUSE){
        v[0]=(u32)d->mouse_x-(q->relative?(u32)GET(obj+32,4):0);
        v[1]=(u32)d->mouse_y-(q->relative?(u32)GET(obj+36,4):0);
        PUT(obj+32,4,d->mouse_x);PUT(obj+36,4,d->mouse_y);
        for(u32 i=0;i<3;i++) v[2+i]=d->buttons&(1u<<i)?128:0;
    }else if(kind==PAD){
        if(!pad_state(v)) return 0x8007001e;
        if(layout(kind,size)) memset(M(p+32,16),255,16);
        for(u32 i=0;i<5;i++){
            u32 now=v[i];
            if(q->relative) v[i]-=q->origin[i];
            q->origin[i]=now;
        }
    }
    for(u32 i=0;i<controls(kind);i++){
        Control c=control(kind,i);
        u32 pos=q->mapping[c.offset];
        if(pos) PUT(p+pos-1,c.type==4?1:4,kind==KEYBOARD?d->scans[i]:v[i]);
    }
    return 0;
}
u64 w_direct(Machine *m,int dispatch)
{
    u64 obj=A(0),b=A(1),c=A(2);
    if(!dispatch){
        u64 out=A(3);
        if(!out || U(1)!=0x800 || !c) return INVALID_ARG;
        PUT(out,8,0);
        u32 iid=(u32)GET(c,4);
        if(iid!=0xbf798030 && iid!=0xbf798031) return NO_INTERFACE;
        m->input_service=w_input;m->input_change=change;
        return object(m,ROOT,iid&1,out);
    }
    u32 k=(u32)((m->cpu.rip-INPUTPROC)/8),kind=(u32)GET(obj+12,4),wide=(u32)GET(obj+16,4);
    u32 refs=(u32)GET(obj+8,4);
    if(k==0){
        if(!b || !c) return INVALID_ARG;
        PUT(c,8,0);
        u64 id=GET(b,4);
        if(id && id!=(kind?0x54d41080u:0xbf798030u)+wide) return NO_INTERFACE;
        PUT(c,8,obj);PUT(obj+8,4,refs+1);return 0;
    }
    if(k==1 || k==2){
        refs=k==1?refs+1:refs-1;
        if(refs) PUT(obj+8,4,refs);
        else{
            if(kind){
                u64 *link=(u64 *)M(m->d.scratch+120,8);
                while(*link && *link!=obj) link=&buffer(m,*link)->next;
                if(*link) *link=buffer(m,obj)->next;
                w_free(m,buffer(m,obj)->events);
            }
            w_free(m,obj);
        }
        return refs;
    }
    if(!kind) return root(m,k,wide);
    if(k==3 && b && GET(b,4)==44){
        memset(M(b+4,40),0,40);PUT(b+4,4,1);PUT(b+8,4,types[kind]);
        PUT(b+12,4,kind==PAD?5:kind==MOUSE?2:0);
        PUT(b+16,4,kind==PAD?10:kind==MOUSE?3:256);PUT(b+20,4,kind==PAD);return 0;
    }
    Buffer *q=buffer(m,obj);
    if(k==4) return objects(m,kind,wide);
    if(k==5 || k==6) return property(m,obj,b,c,k==6);
    if(k==7){
        if(!GET(obj+24,4)) return 0x80070015;
        if(GET(obj+20,4)) return 1;
        q->first=q->count=q->overflow=0;
        if(kind==PAD){
            if(!pad_state(q->pad)) return 0x8007001e;
            memcpy(q->origin,q->pad,sizeof q->origin);
        }
        PUT(obj+20,4,1);PUT(obj+32,4,m->d.mouse_x);PUT(obj+36,4,m->d.mouse_y);return 0;
    }
    if(k==8){u32 was=(u32)GET(obj+20,4);PUT(obj+20,4,0);return !was;}
    if(k==10) return read_events(m,obj,U(1),c,A(3));
    if(k==9) return read_state(m,obj,kind,U(1),c);
    if(k==11) return configure(m,obj,kind,b);
    if(k==13){
        u32 f=U(2);
        if((f&~31u) || !(f&3) || (f&3)==3 || !(f&12) || (f&12)==12) return INVALID_ARG;
        q->cooperative=f;return 0;
    }
    if(k==15 && b && GET(b,4)==(wide?1100u:580u)){
        describe(m,b,kind,wide,(u32)GET(b,4));return 0;
    }
    if(k==25){
        if(!GET(obj+20,4)) return 0x8007000c;
        w_pump_input(m);return 0;
    }
    return 0x80004001;
}
