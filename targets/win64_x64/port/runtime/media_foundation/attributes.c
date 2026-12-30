/* IMFAttributes holds copies of variable-length values. */
#include "mf.h"
enum { DOUBLE64=5,UNKNOWN=13,UINT_32=19,UINT_64=21,STRING=31,GUID=72,BLOB=0x1011 };
static const u32 kinds[]={UINT_32,UINT_64,DOUBLE64,GUID,STRING,BLOB,UNKNOWN};
static const u8 major[]={0x8e,0xa1,0xeb,0x48,0xc9,0xf8,0x87,0x46,0xbf,0x11,10,0x74,0xc9,0xf9,0x6a,0x8f};
static Item *items(Machine *m,Object *o)
{
    return o->items?(Item *)M(o->items,64*sizeof(Item)):NULL;
}
static Item *lookup(Machine *m,Object *o,const u8 *id)
{
    Item *list=items(m,o);
    for(u32 j=0;j<o->count;j++) if(!memcmp(list[j].id,id,16)) return list+j;
    return NULL;
}
u64 mf_reader_callback(Machine *m,Object *attributes)
{
    static const u8 key[]={0xac,0xbe,0x3d,0x1e,0x43,0xbb,0x35,0x4c,0xb5,7,0xcd,0x64,0x44,0x64,0xc9,0x65};
    Item *i=lookup(m,attributes,key);
    return i && i->type==UNKNOWN?i->value:0;
}
static void drop(Machine *m,Item *i)
{
    if(i->type==UNKNOWN) mf_ref(m,i->value,0);
    if(i->size) w_free(m,i->value);
    memset(i,0,sizeof *i);
}
void mf_clear(Machine *m,Object *o)
{
    while(o->count) drop(m,items(m,o)+ --o->count);
}
static u32 store(Machine *m,Object *o,const u8 *id,u32 type,u64 value,u32 size)
{
    Item *i=lookup(m,o,id);
    if(!i && o->count==64) return NOMEM;
    if(!o->items){
        o->items=w_alloc(m,64*sizeof(Item));
        if(!o->items) return NOMEM;
    }
    if(type==UINT_32) value=(u32)value;
    if(type==BLOB && !size) value=0;
    if(type==STRING){
        size=0;
        do{
            if(size>=131072 || !READ(value+size,2)) return INVALID;
            size+=2;
        }while(GET(value+size-2,2));
    }
    if(type==GUID) size=16;
    if(size){
        if(!READ(value,size)) return PTRERR;
        value=w_copy(m,R(value,size),size);
        if(!value) return NOMEM;
    }
    if(type==UNKNOWN){
        if(!READ(value,8)) return INVALID;
        mf_ref(m,value,1);
    }
    if(!i) i=items(m,o)+o->count++;else drop(m,i);
    memcpy(i->id,id,16);i->type=type;i->value=value;i->size=size;
    return 0;
}
static u32 variant(Machine *m,Item *i,u64 out)
{
    if(!WRITE(out,24)) return PTRERR;
    u64 v=i->value;
    if(i->size){
        v=w_copy(m,R(v,i->size),i->size);
        if(!v) return NOMEM;
    }
    if(i->type==UNKNOWN) mf_ref(m,v,1);
    PUT(out,8,i->type);PUT(out+8,8,i->type==BLOB?i->size:v);PUT(out+16,8,i->type==BLOB?v:0);
    return 0;
}
static u32 get_value(Machine *m,Item *i,u32 k,u64 out)
{
    if(k==3) return out?variant(m,i,out):0;
    if(k==4) return output(m,out,4,i->type);
    if(k<7 || k>17) return UNSUPPORTED;
    u32 type=k<=10?kinds[k-7]:k<=13?STRING:k<=16?BLOB:UNKNOWN;
    if(type!=i->type) return WRONGTYPE;
    if(k<=9) return output(m,out,k==7?4:8,i->value);
    if(k==17) return mf_return(m,A(3),i->value);
    u32 length=type==STRING?i->size/2-1:i->size;
    if(k==11 || k==14) return output(m,out,4,length);
    if(k==12 || k==15){
        if(A(4) && output(m,A(4),4,length)) return PTRERR;
        if(U(3)<length+(type==STRING)) return SMALLBUF;
    }
    if(k==13 || k==16){
        if(!WRITE(out,8) || !WRITE(A(3),4)) return PTRERR;
        u64 v=i->size?w_copy(m,R(i->value,i->size),i->size):0;
        if(!v && i->size) return NOMEM;
        PUT(out,8,v);PUT(A(3),4,length);return 0;
    }
    if(i->size){
        if(!WRITE(out,i->size)) return PTRERR;
        memcpy(M(out,i->size),R(i->value,i->size),i->size);
    }
    return 0;
}
u32 mf_attributes(Machine *m,Object *o,u32 k)
{
    u64 b=A(1),c=A(2);
    if(o->kind==TYPE && k==33){
        Item *i=lookup(m,o,major);
        return i?get_value(m,i,10,b):MISSING;
    }
    if(k>32) return UNSUPPORTED;
    if(k==20){mf_clear(m,o);return 0;}
    if(k==28){o->locked++;return 0;}
    if(k==29){if(!o->locked) return BADSTATE;o->locked--;return 0;}
    if(k==30) return output(m,b,4,o->count);
    if(k==31){
        if(U(1)>=o->count) return 0xc00d36bf;
        Item *i=items(m,o)+U(1);
        if(!WRITE(c,16)) return PTRERR;
        memcpy(M(c,16),i->id,16);
        return A(3)?variant(m,i,A(3)):0;
    }
    if(k==32){
        Object *dest=mf_find(m,b,0);
        if(!dest || (dest->kind>SAMPLE && dest->kind!=EVENT)) return INVALID;
        if(o==dest) return 0;
        for(u32 j=0;j<o->count;j++){
            Item *i=items(m,o)+j;
            u32 hr=store(m,dest,i->id,i->type,i->value,i->size);
            if(hr) return hr;
        }
        return 0;
    }
    if(k==5 || k==6) return UNSUPPORTED;
    const u8 *id=READ(b,16);
    if(!id) return PTRERR;
    if(k==18){
        if(!READ(c,24)) return PTRERR;
        u32 type=(u32)GET(c,2);
        for(int j=0;j<7;j++) if(kinds[j]==type)
            return store(m,o,id,type,GET(c+(type==BLOB?16:8),8),type==BLOB?(u32)GET(c+8,4):0);
        return WRONGTYPE;
    }
    if(k>=21 && k<=27)
        return store(m,o,id,kinds[k-21],k==23?m->cpu.ymm[2].q[0]:k==21?U(2):c,k==26?U(3):0);
    Item *i=lookup(m,o,id);
    if(k==19){
        if(i){drop(m,i);*i=items(m,o)[--o->count];}
        return 0;
    }
    return i?get_value(m,i,k,c):MISSING;
}

/* Only uncompressed PCM and IEEE float with explicit layout. */
u32 mf_wave(Machine *m,Object *o)
{
    static const u8 keys[][16]={
        {0x9a,0x4c,0xe3,0xf7,0xe8,0x42,0x14,0x47,0xb7,0x4b,0xcb,0x29,0xd7,0x2c,0x35,0xe5},
        {0xf5,0x8b,0xe4,0x37,0x5e,0x64,0x5b,0x4c,0x89,0xde,0xad,0xa9,0xe2,0x9b,0x69,0x6a},
        {0xe7,0xea,0xae,0x5f,0x90,2,0x31,0x4c,0x9e,0x8a,0xc5,0x34,0xf6,0x8d,0x9d,0xba},
        {0x7f,0xb5,0xde,0xf2,0xfa,0x40,0x64,0x47,0xaa,0x33,0xed,0x4f,0x2d,0x1f,0xf6,0x69}
    };
    if(!o) return INVALID;
    u64 b=A(1),c=A(2);
    if(!WRITE(b,8) || !WRITE(c,4)) return PTRERR;
    PUT(b,8,0);PUT(c,4,0);
    u64 v[4];
    for(int j=0;j<4;j++){
        Item *i=lookup(m,o,keys[j]);
        if(!i || i->type!=(u32)(j?UINT_32:GUID)) return MISSING;
        v[j]=j?i->value:GET(i->value,4);
    }
    u64 align=v[1]*(v[3]/8);
    if((v[0]!=1 && v[0]!=3) || v[3]>64 || !align || align>65535 || !v[2] || v[2]*align>UINT32_MAX ||
       v[3]%8 || (v[0]==3 && v[3]!=32)) return WRONGTYPE;
    u64 a=w_alloc(m,18);
    if(!a) return NOMEM;
    PUT(a,2,v[0]);PUT(a+2,2,v[1]);PUT(a+4,4,v[2]);PUT(a+8,4,v[2]*align);
    PUT(a+12,2,align);PUT(a+14,2,v[3]);PUT(b,8,a);PUT(c,4,18);return 0;
}
