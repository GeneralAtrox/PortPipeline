#include "w64.h"

/* Offline music adapters. No fabricated streams, decoded samples or host callbacks. */
u64 w_codecs(Machine *m,const char *name)
{
    if(IS("ov_open_callbacks") || IS("ov_time_seek") || IS("ov_read")) return (u32)-132;
    if(IS("op_open_callbacks")){
        if(A(4)) PUT(A(4),4,-132);
        return 0;
    }
    if(IS("op_read") || IS("op_pcm_seek")) return (u32)-131;
    if(IS("FLAC__stream_decoder_init_stream")) return 1;
    if(IS("FLAC__stream_decoder_get_state")) return 9;
    if(IS("mpg123_new")){if(A(1)) PUT(A(1),4,1);return 0;}
    if(IS("mpg123_format_support") || IS("xmp_create_context")) return 0;
    if(!strncmp(name,"mpg123_",7) || !strncmp(name,"xmp_",4)) return BAD64;
    return 0;
}
