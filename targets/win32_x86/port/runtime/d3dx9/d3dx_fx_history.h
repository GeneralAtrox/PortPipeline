/* Compiled with d3dx_effect.c. As with the GPU views, a live snapshot owns the
 * parked SDK objects until preview ends. On load w_objects already belongs to
 * the incoming timeline. Drop only native references from the discarded one.
 *
 * A periodic checkpoint leaves the objects with the running game and records
 * their values. Creating or destroying one advances w_fiber_epoch, as a thread
 * does, so a checkpoint only ever resumes with the same set of objects. */
int x_detaching;

/* One numeric parameter, or each member of a structure or object array. */
static void value(Snapshot *s,Native *self,Word h)
{
    static u8 bytes[65536];
    struct { const char *name,*semantic; u32 cls,type,rows,cols,elements,notes,members,flags,size; } d={0};
    if (!h || HR(4,h,&d,0)) return;
    if (d.cls>=4 && d.elements) {
        for (u32 i=0;i<d.elements;++i) value(s,self,RUN(11,h,i,0));
    } else if (d.cls==5) {
        for (u32 i=0;i<d.members;++i) value(s,self,RUN(8,h,i,0));
    } else if (d.cls==4) {
        if (d.type<5 || d.type>9) return; /* strings and shaders never change */
        void *tex=NULL;
        u32 va=0;
        if (!s->load && !HR(53,h,&tex,0)) va=x_texture_release(tex);
        SAVE(va);
        if (!s->load) return;
        /* The restored object count already includes the effect's reference. */
        tex=x_texture(va);
        if (tex) --n_obj(va)->refs;
        if (HR(52,h,tex,0)) w_fail("checkpoint effect texture",va);
        x_texture_release(tex);
    } else {
        if (d.size>sizeof bytes) w_fail("checkpoint effect value",d.size);
        if (!s->load && HR(21,h,bytes,d.size)) memset(bytes,0,d.size);
        w_bytes(s,bytes,d.size);
        if (s->load && HR(20,h,bytes,d.size)) w_fail("checkpoint effect value",d.size);
    }
}

/* Some games leave an effect between Begin and End for a whole level. The SDK
 * object cannot be put back there, so no checkpoint is taken. Rewind replays
 * from boot, and play is spared copies nothing could resume. */
int x_open(void)
{
    for (u32 i=0;i<w_object_count;++i) if (contexts[i].self && contexts[i].begun) return 1;
    return 0;
}

static void values(Snapshot *s)
{
    x_detaching=s->load;
    for (u32 i=0;i<w_object_count;++i) {
        Context *c=contexts+i;
        Native *self=c->self;
        if (!self) continue;
        SAVE(c->count); /* the handle table only grows */
        if (w_objects[i].type!=X_EFFECT) continue;
        struct { const char *creator; u32 parameters,techniques,functions; } d={0};
        if (HR(3,&d,0,0)) w_fail("checkpoint effect",i);
        Word technique=RUN(59,0,0,0);
        SAVE(technique);
        if (s->load) HR(58,technique,0,0);
        for (u32 k=0;k<d.parameters;++k) value(s,self,RUN(8,0,k,0));
    }
    x_detaching=0;
}

void x_state(Snapshot *s)
{
    if (s->pages) { values(s); return; }
    if (s->load) {
        x_detaching=1;
        for (u32 i=0;i<W_OBJECTS;++i) {
            Context *c=contexts+i;
            Native *self=c->self;
            if (self) RUN(2,0,0,0);
            free(c->handles); free(c->saved);
        }
        x_detaching=0;
    }
    SAVE(contexts);
    if (!s->load) memset(contexts,0,sizeof contexts);
}
