/* Cold creation for each occurrence. ScrubPick shares the normal VS
 * and lazily compiles a separate ps_5_0 variant on first pick. */
static void both_passes(u32 obj,u32 bytes,u32 out)
{
    CHECK(!METHOD(obj,4,0,out) && rd32(out)==bytes);
    WObject *o=n_obj(obj);
    CHECK(!g_scrub_pick_active);
    FFProgram *normal=n_program(o);
    CHECK(normal && (o->type==N_VS ? normal->vs!=NULL : normal->ps && !normal->pick));
    g_scrub_pick_active=1;
    FFProgram *pick=n_program(o);
    g_scrub_pick_active=0;
    CHECK(pick==normal && (o->type==N_VS ? pick->vs!=NULL : pick->pick!=NULL));
}

/* Optional local BIGB inventory. Compile only length-delimited streams.
 * No shipping shader data is embedded, linked or drawn by the fixture. */
static void private_shaders(u32 d)
{
    char *path=NULL;
    size_t len=0;
    CHECK(!_dupenv_s(&path,&len,"W32_FABLE_SHADERS"));
    if (!path) return;
    FILE *file=NULL;
    CHECK(!fopen_s(&file,path,"rb"));
    free(path);
    u32 *words=malloc(453341);
    CHECK(words && fread(words,1,453341,file)==453341 && fgetc(file)==EOF);
    fclose(file);
    u32 out=w_alloc(8),buf=w_alloc(65536),count[3]={0},failed=0;
    for (u32 i=1;i+2<453341/4;++i) {
        u32 v=words[i],size=words[i-1];
        if (v!=0xfffe0101 && v!=0xffff0101 && v!=0xffff0104) continue;
        if (size<12 || size>65536 || size%4 || i+size/4>453341/4 || words[i+size/4-1]!=65535) continue;
        u32 j=v==0xfffe0101 ? 0 : v==0xffff0101 ? 1 : 2;
        memcpy(w_ptr(buf,size,1),words+i,size);
        n_forget();
        if (METHOD(d,j ? 106 : 91,buf,out)) {
            fprintf(stderr,"refused shader %x at %x\n",v,4*i);
            ++failed; continue;
        }
        u32 obj=rd32(out);
        both_passes(obj,size,out+4); CHECK(!ZERO(obj,2));
        ++count[j];
    }
    free(words);
    fprintf(stderr,"private shaders %u/%u/%u refused=%u\n",count[0],count[1],count[2],failed);
    CHECK(!failed);
}

#ifdef W32_TEST_D3DX9
/* Private test data is never drawn. Verify every byte count, including
 * comments, and create the compiled effects through the guest ABI. */
static void inventory(u32 d)
{
    char *path=NULL;
    size_t len=0;
    CHECK(!_dupenv_s(&path,&len,"W32_DX9_INVENTORY"));
    if (!path) return;
    FILE *file=NULL;
    CHECK(!fopen_s(&file,path,"rb"));
    free(path);
    u32 out=w_alloc(32),buf=w_alloc(131072),header[2],count[2]={0},failed=0,index=0;
    u32 techniques=0,passes=0;
    size_t got;
    while ((got=fread(header,1,sizeof header,file))!=0) {
        CHECK(got==sizeof header);
        u32 fx=header[0],size=header[1];
        CHECK(fx<=1 && size>=8 && size<=131072);
        CHECK(fread(w_ptr(buf,size,1),1,size,file)==size);
        if (!fx) n_forget();
        u32 hr=fx ? CALL(D3DXCreateEffect,d,buf,size,0,0,0,0,out,out+4)
                  : METHOD(d,rd16(buf+2)==0xfffe ? 91 : 106,buf,out);
        if (hr) {
            fprintf(stderr,"inventory refusal %u hr=%08x header=%08x\n",index,hr,rd32(buf));
            ++failed;
        } else {
            u32 obj=rd32(out);
            if (fx) {
                CHECK(!METHOD(obj,3,out+4));
                u32 n=rd32(out+12);
                techniques+=n;
                for (u32 i=0;i<n;++i) {
                    u32 tech=METHOD(obj,12,i);
                    CHECK(tech && !METHOD(obj,5,tech,out+4));
                    u32 m=rd32(out+8);
                    passes+=m;
                    CHECK(!METHOD(obj,58,tech) && !METHOD(obj,63,out+24,0) && rd32(out+24)==m);
                    for (u32 j=0;j<m;++j) {
                        u32 pass=METHOD(obj,14,tech,j);
                        CHECK(pass && !METHOD(obj,6,pass,out+4));
                        u32 hrPass=METHOD(obj,64,j);
                        if (hrPass) fprintf(stderr,"FX %u tech %u pass %u begin hr=%08x\n",count[1],i,j,hrPass);
                        CHECK(!hrPass && !ZERO(obj,65) && !ZERO(obj,66));
                    }
                    CHECK(!ZERO(obj,67));
                }
            } else both_passes(obj,size,out+4);
            CHECK(!ZERO(obj,2));
            ++count[fx];
        }
        ++index;
    }
    CHECK(feof(file));
    fclose(file);
    fprintf(stderr,"inventory techniques=%u passes=%u\n",techniques,passes);
    fprintf(stderr,"inventory shaders=%u effects=%u refused=%u\n",count[0],count[1],failed);
    CHECK(!failed);
}
#endif
