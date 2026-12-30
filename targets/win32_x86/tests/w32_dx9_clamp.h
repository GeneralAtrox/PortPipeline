/* Compiled with w32_dx9_render.c. Red comes from oD0, green from oD1,
 * blue from fog. Compare every pixel to pre-clamped vertex inputs. */
void dx9_clamp(u32 d)
{
    u32 vs1=shader(d,91,DATA(0xfffe0101,
        1,0xc00f0000,0x90e40000,1,0xd00f0000,0x90000001,
        1,0xd00f0001,0x90550001,1,0xc0010001,0x90aa0001,65535));
    u32 vs2=shader(d,91,DATA(0xfffe0200,
        0x0200001f,0x80000000,0x900f0000,0x0200001f,0x80000003,0x900f0001,
        0x02000001,0xc00f0000,0x90e40000,0x02000001,0xd00f0000,0x90000001,
        0x02000001,0xd00f0001,0x90550001,0x02000001,0xc0010001,0x90aa0001,65535));
    u32 ps=shader(d,106,DATA(0xffff0200,
        0x0200001f,0x8000000a,0x900f0000,0x0200001f,0x8001000a,0x900f0001,
        0x03000005,0x800f0000,0x90e40000,0xa0e40000,
        0x04000004,0x800f0800,0x90e40001,0xa0e40001,0x80e40000,65535));
    CHECK(!METHOD(d,109,0,DATA(ONE,0,0,ONE,0,ONE,0,0),2));
    CHECK(!METHOD(d,89,18) && !METHOD(d,107,ps));
    RS(28,1); RS(34,0xff0000ff); RS(35,0);
    /* All three gradients cross both limits. Post-interpolation saturation
     * would turn the quarter-height samples into flat endpoint colors. */
    for (u32 i=0;i<4;i++) {
        float lo=i&1 ? -1.f : 0.f,hi=i&1 ? 4.f : 1.f;
        float tri[]={-1,-1,.5f,lo,hi,lo, 0,1,.5f,hi,lo,hi, 1,-1,.5f,lo,hi,lo};
        CHECK(!METHOD(d,92,i<2 ? vs1 : vs2));
        start(d);
        CHECK(!METHOD(d,83,4,1,data(tri,sizeof tri),24));
        present(d);
        if (!w_replaying) {
            u32 rgb=w_display.pixels[640*360+320];
            fprintf(stderr,"clamp pass=%u rgb=%06x\n",i,rgb);
            CHECK((rgb>>16)>=15 && (rgb>>16)<=17);
            CHECK(((rgb>>8)&255)>=47 && ((rgb>>8)&255)<=49);
            CHECK((rgb&255)>=190 && (rgb&255)<=193);
            scrub_pick_close();
        }
    }
    start(d);
    present(d);
    if (!w_replaying) scrub_pick_close();
}
