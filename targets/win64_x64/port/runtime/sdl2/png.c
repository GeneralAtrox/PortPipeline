/* Guest screenshot writer. Encode RGB rows with stored DEFLATE blocks. */
#include "w64.h"

static void be32(u8 *dst,u32 v)
{
    dst[0]=(u8)(v>>24);dst[1]=(u8)(v>>16);dst[2]=(u8)(v>>8);dst[3]=(u8)v;
}

static void chunk(FILE *file,const char *type,const u8 *bytes,u32 len)
{
    u8 buf[4];u32 crc=~0u;
    be32(buf,len);
    fwrite(buf,1,4,file);fwrite(type,1,4,file);
    if(len) fwrite(bytes,1,len,file);
    for(u32 i=0;i<len+4;i++){
        crc^=i<4?(u8)type[i]:bytes[i-4];
        for(int k=0;k<8;k++) crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    be32(buf,~crc);fwrite(buf,1,4,file);
}

u64 w_png(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("png_create_write_struct")) return w_alloc(m,64);
    if(IS("png_create_info_struct")) return w_alloc(m,16);
    if(IS("png_destroy_write_struct")){
        if(a){w_free(m,GET(a,8));PUT(a,8,0);}
        if(b){w_free(m,GET(b,8));PUT(b,8,0);}
        return 0;
    }
    if(IS("png_init_io")){PUT(a,8,b);return 0;}
    if(IS("png_set_IHDR")){
        PUT(a+8,4,U(2));PUT(a+12,4,U(3));PUT(a+16,4,U(5));PUT(a+20,4,U(4));return 0;
    }
    if(IS("png_set_PLTE")){PUT(a+24,8,A(2));PUT(a+32,4,U(3));return 0;}
    FILE *file=w_file(m,GET(a,8));
    u32 w=(u32)GET(a+8,4),h=(u32)GET(a+12,4),color=(u32)GET(a+16,4);
    if(!file || w>4096 || h>4096 || GET(a+20,4)!=8 || (color!=2 && color!=3 && color!=6)) return 0;
    if(IS("png_write_info")){
        u8 ihdr[13]={0};
        be32(ihdr,w);be32(ihdr+4,h);ihdr[8]=8;ihdr[9]=(u8)color;
        fwrite("\211PNG\r\n\032\n",1,8,file);
        chunk(file,"IHDR",ihdr,13);
        if(color==3){
            u32 count=(u32)GET(a+32,4);
            if(count>256) return 0;
            chunk(file,"PLTE",R(GET(a+24,8),3*count),3*count);
        }
        chunk(file,"IDAT",(const u8 *)"\x78\x01",2);PUT(a+36,4,1);return 0;
    }
    if(IS("png_write_row")){
        u32 row=(u32)GET(a+44,4);
        if(row>=h) return 0;
        u32 len=w*(color==3?1:color==2?3:4)+1;
        u8 buf[16400]={0};
        buf[0]=(u8)(row+1==h);
        buf[1]=(u8)len;buf[2]=(u8)(len>>8);buf[3]=(u8)~buf[1];buf[4]=(u8)~buf[2];
        memcpy(buf+6,R(b,len-1),len-1);
        u32 x=(u32)GET(a+36,4),y=(u32)GET(a+40,4);
        for(u32 i=0;i<len;i++){x=(x+buf[5+i])%65521;y=(y+x)%65521;}
        PUT(a+36,4,x);PUT(a+40,4,y);PUT(a+44,4,row+1);
        chunk(file,"IDAT",buf,len+5);return 0;
    }
    if(IS("png_write_end")){
        u8 adler[4];be32(adler,(u32)((GET(a+40,4)<<16)|GET(a+36,4)));
        chunk(file,"IDAT",adler,4);chunk(file,"IEND",NULL,0);
    }
    return 0;
}
