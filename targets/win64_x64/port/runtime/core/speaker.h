/* The guest's mixed sound on its way to the evidence log and the speaker. */
static void output(Machine *m,const s16 *v,u32 n)
{
    static u32 stream_rate,lead;
    static int playing;
    if(trace){
        if(!pcm_log) pcm_log=fopen("pcm.raw","wb");
        if(!pcm_log || fwrite(v,4,n,pcm_log)!=n) port_exit("PCM trace",3);
    }
    pcm_length+=4ull*n;
    for(u32 i=0;i<2*n;i++){nonzero+=v[i]!=0;heard=(heard^(u16)v[i])*1099511628211ull;}
    if(host_headless()) return;
    /* A reactivated client or a restored checkpoint can change the source
       rate. SDL converts from the rate supplied when opening the stream. */
    if(audio && stream_rate!=m->d.rate){audio_out_close(audio);audio=NULL;}
    if(!audio){
        stream_rate=m->d.rate;playing=0;
        audio=audio_out_open(stream_rate);
        if(!audio) return;
        /* Sound arrives once a frame, in the guest's own packets. Hold two
           frames of it beyond the device's own period, so neither a late frame
           nor a large packet leaves the device with nothing to play. */
        lead=(u32)((u64)stream_rate*(audio_out_device_us(audio)+50000)/1000000);
    }
    u32 queued=audio_out_queued(audio)/4;
    if(playing && !queued){audio_out_pause(audio);audio_out_rest(audio);playing=0;}
    if(playing) audio_out_steer(audio,queued,lead);
    audio_out_put(audio,v,4*n);
    if(!playing && queued+n>=lead){audio_out_start(audio);playing=1;}
}
