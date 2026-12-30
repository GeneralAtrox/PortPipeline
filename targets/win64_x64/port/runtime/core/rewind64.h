/* Win64 F6 v5. The reusable, contiguous stage is private to the game thread.
   Tokens retain immutable 64 KiB blocks. An absent block means all zeroes.
   Each token owns its index, so arbitrary history eviction needs no rebasing. */
#pragma once
#include "w64.h"

int w_checkpoint_changes(Machine *,u8 *,int,u8 *);

enum { W_BLOCK=65536 };
typedef struct WBlock { u32 refs; u8 data[W_BLOCK]; } WBlock;
typedef struct WPoint {
    u64 length,count;
    WBlock **blocks;
} WPoint;
typedef struct WHistory {
    WPoint *last;
    u8 *stage,*changes;
    u64 capacity,bytes,points;
} WHistory;

static void w_point_release(WHistory *history,WPoint *p)
{
    if(!p) return;
    if(history->last==p) history->last=NULL;
    for(u64 i=0;i<p->count;i++){
        WBlock *b=p->blocks[i];
        if(b && !--b->refs){history->bytes-=sizeof *b;free(b);}
    }
    history->bytes-=sizeof *p+sizeof(WBlock *)*p->count;
    history->points--;
    free(p);
}
static void w_history_clear(WHistory *h)
{
    free(h->stage);free(h->changes);
    h->stage=h->changes=NULL;h->capacity=0;h->last=NULL;
}
static int w_stage(WHistory *h,u64 length)
{
    if(length<=h->capacity) return 1;
    w_history_clear(h);
    h->stage=malloc(length);
    h->changes=malloc((length+W_BLOCK-1)>>16);
    if(!h->stage || !h->changes){w_history_clear(h);return 0;}
    h->capacity=length;
    return 1;
}
static WPoint *w_point_capture(Machine *m,WHistory *h)
{
    static const u8 zero[W_BLOCK]={0};
    u64 length=w_size64(m);
    if(!length || !w_stage(h,length)) return NULL;
    u64 count=(length+W_BLOCK-1)>>16;
    u64 size=sizeof(WPoint)+count*sizeof(WBlock *);
    WPoint *p=calloc(1,size);
    if(!p) return NULL;
    p->blocks=(WBlock **)(p+1);
    WPoint *prev=h->last;
    int reuse=prev && prev->length==length;
    memset(h->changes,!reuse,count);
    h->last=NULL;
    if(!w_checkpoint_changes(m,h->stage,reuse,h->changes)){free(p);return NULL;}
    p->length=length;p->count=count;
    h->points++;h->bytes+=size;
    for(u64 i=0;i<count;i++){
        u64 off=i<<16,n=length-off;
        if(n>W_BLOCK) n=W_BLOCK;
        WBlock *b=reuse?prev->blocks[i]:NULL;
        if(h->changes[i] && memcmp(h->stage+off,b?b->data:zero,n)){
            if(b && !memcmp(h->stage+off,zero,n)) b=NULL;
            else{
                b=malloc(sizeof *b);
                if(!b){w_point_release(h,p);return NULL;}
                h->bytes+=sizeof *b;
                b->refs=0;
                memcpy(b->data,h->stage+off,n);
            }
        }
        if(b) b->refs++;
        p->blocks[i]=b;
    }
    h->last=p;
    return p;
}

static int w_point_restore(Machine *m,WHistory *h,const WPoint *p)
{
    if(!p || !w_stage(h,p->length)) return 0;
    h->last=NULL;
    for(u64 i=0;i<p->count;i++){
        u64 off=i<<16,n=p->length-off;
        if(n>W_BLOCK) n=W_BLOCK;
        if(p->blocks[i]) memcpy(h->stage+off,p->blocks[i]->data,n);
        else memset(h->stage+off,0,n);
    }
    return w_restore(m,h->stage,p->length);
}
