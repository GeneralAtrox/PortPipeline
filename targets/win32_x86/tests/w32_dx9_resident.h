/* Independent headless mode. Every declaration must paint the entire
 * offscreen texture green. A stale upload, wrong base, or missing mip
 * changes the presented image. Only explicit CPU reads may update RAM. */
static void hdr_formats(u32 d,u32 out)
{
    static const u32 formats[]={111,112,113,114};
    static const u32 sizes[]={2,4,8,4};
    for (u32 i=0;i<4;++i) {
        u32 f=formats[i];
        CHECK(!METHOD(d,28,4,4,f,0,0,0,out,0));
        u32 rt=rd32(out);
        CHECK(!METHOD(d,36,4,4,f,2,out,0));
        u32 ram=rd32(out);
        CHECK(!METHOD(d,35,rt,0,0xffff00ff) && !METHOD(d,32,rt,ram));
        CHECK(!METHOD(ram,13,out,0,16) && rd32(out)==4*sizes[i]);
        u32 last=rd32(out+4)+15*sizes[i];
        if (f==114) CHECK(rd32(last)==ONE);
        else {
            CHECK(rd16(last)==0x3c00);
            if (i) CHECK(!rd16(last+2));
            if (i==2) CHECK(rd32(last+4)==0x3c003c00);
        }
        CHECK(!ZERO(ram,14) && !ZERO(ram,2) && !ZERO(rt,2));
    }
    CHECK(METHOD(d,29,4,4,0x5a544e49,0,0,0,out,0)); /* INTZ */
}

static void packed_fan(u32 d,u32 out,u32 type,u32 green,u32 negative)
{
    /* Nonzero stream offsets and no trailing padding in the last record. */
    const float pos[5][4]={{0},{-2,-2,.5f},{-2,2,.5f},{2,2,.5f},{2,-2,.5f}};
    u32 colors[11]={0};
    for (u32 i=1;i<=4;++i) colors[1+2*i]=green;
    u32 width=type==10 || type==16 ? 8 : 4;
    u32 vb=buffer(d,26,pos,sizeof pos),cb=buffer(d,26,colors,4+4*8+width);
    u16 ix[]={99,0,1,2,3};
    if (negative) for (u32 i=1;i<=4;++i) ix[i]+=2;
    u32 ib=buffer(d,27,ix,sizeof ix);
    CHECK(!METHOD(d,86,DATA(0,2,1,0x000a0000|type,255,17),out));
    u32 decl=rd32(out);
    CHECK(!METHOD(d,87,decl) && !METHOD(d,100,0,vb,0,16) && !METHOD(d,100,1,cb,4,8));
    CHECK(!METHOD(d,104,ib));
    u32 base=negative ? UINT32_MAX : 1,min=negative ? 2 : 0;
    CHECK(METHOD(d,82,6,UINT32_MAX-2,min,4,1,2)); /* effective index below zero */
    CHECK(!METHOD(d,82,6,base,min,4,1,2));
    CHECK(!METHOD(d,100,0,0,0,0) && !METHOD(d,100,1,0,0,0) && !METHOD(d,104,0));
    CHECK(!METHOD(d,87,0));
    CHECK(!ZERO(vb,2) && !ZERO(cb,2) && !ZERO(ib,2) && !ZERO(decl,2));
}

static void sampler_programs(u32 d,u32 out)
{
    /* texreg2rgb supports all three dimensions. Matrix lookups consume
     * three coordinates for both volume and cube maps. */
    CHECK(!METHOD(d,24,2,2,2,1,0,21,1,out,0)); u32 volume=rd32(out);
    CHECK(!METHOD(d,25,2,1,0,21,1,out,0)); u32 cube=rd32(out);
    u32 textures[]={texture(d,0xff00ff00),cube,volume};
    u32 ps[]={shader(d,106,DATA(0xffff0102,66,0xb00f0000,82,0xb00f0001,0xb0e40000,
            1,0x800f0000,0xb0e40001,65535)),
        shader(d,106,DATA(0xffff0101,66,0xb00f0000,73,0xb00f0001,0xb4e40000,
            73,0xb00f0002,0xb4e40000,74,0xb00f0003,0xb4e40000,1,0x800f0000,0xb0e40003,65535)),
        shader(d,106,DATA(0xffff0101,66,0xb00f0000,73,0xb00f0001,0xb4e40000,
            73,0xb00f0002,0xb4e40000,76,0xb00f0003,0xb4e40000,0xa0e40000,1,0x800f0000,0xb0e40003,65535)),
        shader(d,106,DATA(0xffff0101,66,0xb00f0000,73,0xb00f0001,0xb4e40000,
            73,0xb00f0002,0xb4e40000,77,0xb00f0003,0xb4e40000,1,0x800f0000,0xb0e40003,65535))};
    for (u32 k=0;k<4;++k) {
        u32 slot=k ? 3 : 1;
        for (u32 i=k ? 1 : 0;i<3;++i) {
            CHECK(!METHOD(d,65,slot,textures[i]));
            both_passes(ps[k],n_obj(ps[k])->bytes,out);
        }
        CHECK(!METHOD(d,65,slot,0) && !ZERO(ps[k],2));
    }
    for (u32 i=0;i<3;++i) CHECK(!ZERO(textures[i],2));
}

void dx9_resident(u32 d,u32 back)
{
    static const u32 types[]={5,8,9,10,15,16,14};
    static const u32 green[]={256,0xff00,0x7fff0000,0x7fff0000,0x3c000000,0x3c000000,511<<10};
    u32 out=w_alloc(32);
    CHECK(!METHOD(d,36,32,32,21,2,out,0));
    u32 pointer=rd32(out);
    CHECK(METHOD(d,10,32,0,pointer) && !METHOD(d,10,1,2,pointer) && !ZERO(pointer,2));
    CHECK(!METHOD(d,12,1) && METHOD(d,12,1)==1 && METHOD(d,12,0)==1 && !METHOD(d,12,0));
    sampler_programs(d,out);
    u32 vs=shader(d,91,DATA(0xfffe0101,1,0xc00f0000,0x90e40000,1,0xd00f0000,0x90e40001,65535));
    u32 color=shader(d,106,DATA(0xffff0101,1,0x800f0000,0x90e40000,65535));
    u32 sample=shader(d,106,DATA(0xffff0101,66,0xb00f0000,1,0x800f0000,0xb0e40000,65535));
    CHECK(!METHOD(d,40,out)); u32 old=rd32(out);
    CHECK(!METHOD(d,29,32,32,80,0,0,0,out,0)); u32 depth=rd32(out);
    CHECK(!METHOD(d,23,32,32,0,0x401,21,0,out,0)); u32 tex=rd32(out);
    CHECK(ZERO(tex,13)==1 && !METHOD(tex,14,2) && ZERO(tex,15)==2 && METHOD(tex,18,1,out));
    CHECK(!METHOD(tex,18,0,out)); u32 rt=rd32(out);
    CHECK(!METHOD(d,36,32,32,21,2,out,0)); u32 ram=rd32(out);
    const float quad[][6]={{8,8,0,1,0,0},{632,8,0,1,128,0},{632,472,0,1,128,128},{8,472,0,1,0,128}};
    const u16 index[]={0,1,2,3};
    u32 vertices=data(quad,sizeof quad),indices=data(index,sizeof index);
    RS(7,0); RS(22,1);
    CHECK(!METHOD(d,69,0,7,1));
    for (u32 i=0;i<7;++i) {
        start(d);
        CHECK(!METHOD(d,37,0,rt) && !METHOD(d,39,depth));
        CHECK(!METHOD(d,43,0,0,3,0xffff0000,ONE,0));
        CHECK(!METHOD(d,92,vs) && !METHOD(d,107,color));
        packed_fan(d,out,types[i],green[i],i&1);
        CHECK(!METHOD(d,37,0,back) && !METHOD(d,39,old));
        if (i&1) CHECK(!ZERO(tex,16));
        CHECK(!METHOD(d,92,0) && !METHOD(d,107,sample) && !METHOD(d,89,0x104));
        if (i==5) {
            CHECK(!METHOD(d,69,0,1,4) && !METHOD(d,69,0,4,0xff00ff00));
            CHECK(!METHOD(d,69,0,6,3) && !METHOD(d,69,0,10,4));
        } else if (i==6) {
            CHECK(!METHOD(d,69,0,1,1) && !METHOD(d,69,0,6,1) && !METHOD(d,69,0,9,2));
        }
        CHECK(!METHOD(d,65,0,tex));
        CHECK(!METHOD(d,83,1,1,vertices,24) && !METHOD(d,83,3,3,vertices,24));
        CHECK(!METHOD(d,84,6,0,4,2,indices,101,vertices,24));
        CHECK(!METHOD(d,65,0,0));
        CHECK(!METHOD(d,101,0,out,out+4,out+8) && !rd32(out) && !METHOD(d,105,out) && !rd32(out));
        CHECK(n_gpu_dirty(n_obj(tex)) && n_obj(tex)->d3d9.generation==1 && !rd32(n_obj(tex)->data+16*132));
        present(d);
        if (!w_replaying) {
            CHECK(!w_display.pixels[0]);
            probe(320,0xff00,4);
            scrub_pick_close();
        }
    }
    CHECK(!METHOD(d,32,rt,ram) && !METHOD(ram,13,out,0,16));
    CHECK((rd32(rd32(out+4)+16*132)&0xffffff)==0xff00 && !ZERO(ram,14));
    CHECK(!n_gpu_dirty(n_obj(tex)) && n_obj(tex)->d3d9.generation==2);
    hdr_formats(d,out);
    fprintf(stderr,"resident declarations=7 readbacks=0 before GetRenderTargetData\n");
}
