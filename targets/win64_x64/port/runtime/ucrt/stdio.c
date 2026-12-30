/* Stream addresses are offsets in Device.streams. Only a validated core
   backing file can reach an I/O primitive. No guest OS descriptor is native. */
#include "ucrt.h"
#include <windows.h>
#include <fcntl.h>
#include <io.h>

static u32 index_of(Machine *m,u64 h){return (u32)((h-m->d.streams)/32);}
static u64 handle(Machine *m,u64 fd){return fd<64?m->d.streams+32*fd:0;}
static u64 bad_file(Machine *m){return uc_fail(m,EBADF,BAD64);}

static int close_slot(Machine *m,UCrt *s,u64 h)
{
    if(!w_file(m,h) || index_of(m,h)<3) return -1;
    u32 j=index_of(m,h);
    u64 saved=A(0);m->cpu.rcx=h;
    int status=(int)w_files(m,"fclose");m->cpu.rcx=saved;
    if(!status){
        s->alias[j]=s->push[j]=s->mode[j]=s->status[j]=0;
        for(u32 k=0;k<64;k++) if(s->ranges[k].owner==j) s->ranges[k].owner=0;
        memset(s->file_lock[j],0,sizeof s->file_lock[j]);
        if(!m->files[j]) m->d.open[j]=0;
    }
    return status;
}

static void move_slot(Machine *m,UCrt *s,u32 to,u32 from)
{
    if(to==from) return;
    Device *d=&m->d;
    m->files[to]=m->files[from];m->files[from]=NULL;
    d->writable[to]=d->writable[from];d->closed[to]=0;
    d->open[to]=d->open[from];d->open[from]=0;
    d->port[to]=d->overlapped[to]=0;
    memcpy(d->paths[to],d->paths[from],sizeof d->paths[to]);
    s->mode[to]=s->mode[from];s->mode[from]=0;
    s->status[to]=s->status[from];s->status[from]=0;
    s->push[to]=s->push[from];s->push[from]=0;
    s->alias[to]=s->alias[from];s->alias[from]=0;
}

static u64 open_stream(Machine *m,UCrt *s,const char *name)
{
    int safe=IS("fopen_s") || IS("_wfopen_s") || IS("freopen_s");
    if((IS("_fsopen") || IS("_wfsopen")) && U(2)!=0x10 && U(2)!=0x20 &&
       U(2)!=0x30 && U(2)!=0x40 && U(2)!=0x80) return uc_fail(m,EINVAL,0);
    int wide=name[0]=='_' && !IS("_fsopen"),again=strstr(name,"freopen")!=NULL;
    u64 path=A(safe),mode=A(safe+1),old=again?A(safe+2):0;
    if(safe){
        if(!uc_range(m,A(0),8,1)) return uc_error(m,EINVAL);
        PUT(A(0),8,0);
    }
    if(!path || !mode || (again && (!w_file(m,old) || index_of(m,old)<3 || m->d.pins[index_of(m,old)])))
        return uc_fail(m,EINVAL,safe?EINVAL:0);
    if(!again && s->max_streams){
        u32 i=3;
        while(i<s->max_streams && m->files[i]) i++;
        if(i==s->max_streams) return uc_fail(m,EMFILE,safe?EMFILE:0);
    }
    wchar_t text[16];
    if(wide){
        if(uc_length(m,mode,16,2)>=16) return uc_fail(m,EINVAL,safe?EINVAL:0);
        wcscpy(text,w_wide(m,mode));
    }else if(!MultiByteToWideChar(CP_UTF8,0,STR(mode),-1,text,16))
        return uc_fail(m,EINVAL,safe?EINVAL:0);
    if(!*text || !wcschr(L"rwa",*text) || wcsspn(text+1,L"bt+x")!=wcslen(text+1) ||
       (wcschr(text,'x') && *text!='w')) return uc_fail(m,EINVAL,safe?EINVAL:0);
    if((wcschr(text,'b') && wcschr(text,'t')) || wcschr(text+1,'r') || wcschr(text+1,'w'))
        return uc_fail(m,EINVAL,safe?EINVAL:0);
    int binary=wcschr(text,'b')!=NULL || (!wcschr(text,'t') && GET(m->d.scratch+40,4)==_O_BINARY);
    int plus=wcschr(text,'+')!=NULL;
    wchar_t normalized[5]={text[0],binary?'b':'t',0};
    if(plus) wcscat(normalized,L"+");
    if(wcschr(text,'x')) wcscat(normalized,L"x");
    u64 key=wide?path:uc_widen(m,path);
    if(again) close_slot(m,s,old);
    u64 h=key?w_open(m,key,normalized):0;
    if(!wide) w_free(m,key);
    if(!h) return uc_fail(m,ENOENT,safe?ENOENT:0);
    u32 j=index_of(m,h);
    s->mode[j]=(binary?_O_BINARY:_O_TEXT)|(*text=='a'?_O_APPEND:0);
    s->status[j]=s->push[j]=s->alias[j]=0;
    if(again){move_slot(m,s,index_of(m,old),j);h=old;}
    if(safe){PUT(A(0),8,h);return 0;}
    return h;
}

static u64 open_descriptor(Machine *m,UCrt *s,const char *name)
{
    int safe=IS("_wsopen_s"),wide=safe || IS("_wopen");
    if(safe){
        if(!A(0)) return uc_error(m,EINVAL);
        PUT(A(0),4,-1);
    }
    u32 flags=IS("_creat")?_O_CREAT|_O_WRONLY|_O_TRUNC:U(safe+1);
    u64 path=wide?A(safe):uc_widen(m,A(0));
    int append=!!(flags&_O_APPEND),write=!!(flags&(_O_RDWR|_O_WRONLY));
    u64 h=0;
    if(path){
        if((flags&(_O_CREAT|_O_EXCL))==(_O_CREAT|_O_EXCL)) h=w_open(m,path,L"wb+x");
        else if(flags&_O_TRUNC) h=w_open(m,path,L"wb+");
        else{
            h=w_open(m,path,write?L"rb+":L"rb");
            if(!h && (flags&_O_CREAT)) h=w_open(m,path,L"wb+");
        }
        if(!wide) w_free(m,path);
    }
    if(!h) return uc_fail(m,ENOENT,safe?ENOENT:BAD64);
    u32 j=index_of(m,h);
    s->mode[j]=(flags&_O_TEXT?_O_TEXT:_O_BINARY)|(flags&_O_APPEND);
    s->status[j]=s->push[j]=s->alias[j]=0;
    if(flags&_O_TEXT) _setmode(_fileno(m->files[j]),_O_TEXT);
    if(append) _fseeki64(m->files[j],0,SEEK_END);
    if(safe){PUT(A(0),4,j);return 0;}
    return j;
}

static u64 duplicate(Machine *m,UCrt *s,u32 from,u64 to)
{
    if(to==from) return 0;
    if(to==BAD64){to=3;while(to<64 && m->files[to]) to++;}
    if(from<3 || to<3 || to>=64 || m->d.pins[to]) return bad_file(m);
    FILE *f=m->files[from];
    if(fflush(f)) return bad_file(m);
    int fd=_dup(_fileno(f));
    if(fd<0) return bad_file(m);
    FILE *copy=_fdopen(fd,m->d.writable[from]?"rb+":"rb");
    if(!copy){_close(fd);return bad_file(m);}
    if(m->files[to]) close_slot(m,s,handle(m,to));
    m->files[to]=copy;
    m->d.open[to]=m->d.open[from];m->d.writable[to]=m->d.writable[from];
    m->d.closed[to]=m->d.overlapped[to]=0;m->d.port[to]=0;
    memcpy(m->d.paths[to],m->d.paths[from],sizeof m->d.paths[to]);
    s->mode[to]=s->mode[from];s->status[to]=s->push[to]=0;
    if(!s->alias[from]) s->alias[from]=++s->alias_serial;
    s->alias[to]=s->alias[from];
    return to;
}

/* _locking affects guest descriptors only. A competing range fails
   deterministically without blocking the scheduler on a native lock. */
static u64 range_lock(Machine *m,UCrt *s,u32 fd,u32 mode,s32 count)
{
    s64 pos=_ftelli64(m->files[fd]);
    if(pos<0 || mode>4 || count<=0) return uc_fail(m,EINVAL,BAD64);
    u64 first=(u64)pos,end=first+(u32)count;
    u32 free_slot=64;
    for(u32 j=0;j<64;j++){
        u32 owner=s->ranges[j].owner;
        if(!owner){free_slot=j;continue;}
        if(!mode){
            if(owner==fd && first==s->ranges[j].first && end==s->ranges[j].end){
                s->ranges[j].owner=0;return 0;
            }
        }else if(first<s->ranges[j].end && s->ranges[j].first<end &&
                 m->d.open[owner]==m->d.open[fd] && !_wcsicmp(m->d.paths[owner],m->d.paths[fd]))
            return uc_fail(m,EACCES,BAD64);
    }
    if(!mode || free_slot==64) return uc_fail(m,EACCES,BAD64);
    s->ranges[free_slot].owner=fd;
    s->ranges[free_slot].first=first;
    s->ranges[free_slot].end=end;
    return 0;
}

static u64 descriptor(Machine *m,UCrt *s,const char *name)
{
    u64 a=A(0),b=A(1),h=handle(m,a);
    if(IS("_open_osfhandle")) return w_file(m,a)?index_of(m,a):bad_file(m);
    FILE *f=w_file(m,h);
    if(!f) return uc_fail(m,EBADF,IS("_isatty")?0:IS("_chsize_s")?EBADF:BAD64);
    if(IS("_isatty")) return a<3;
    if(IS("_close")) return close_slot(m,s,h)?bad_file(m):0;
    if(IS("_dup")) return duplicate(m,s,(u32)a,BAD64);
    if(IS("_dup2")){
        if(b>=64) return bad_file(m);
        return duplicate(m,s,(u32)a,b)==BAD64?BAD64:0;
    }
    if(IS("_commit")) return a>=3 && !fflush(f) && !_commit(_fileno(f))?0:bad_file(m);
    if(IS("_setmode")){
        if(b!=_O_BINARY && b!=_O_TEXT) return uc_fail(m,EINVAL,BAD64);
        u32 old=s->mode[a]&~(u32)_O_APPEND;
        if(a>=3 && _setmode(_fileno(f),(int)b)<0) return bad_file(m);
        s->mode[a]=(s->mode[a]&_O_APPEND)|U(1);
        return old?old:_O_TEXT;
    }
    if(a<3) return bad_file(m);
    if(IS("_tell")) return (u32)ftell(f);
    if(IS("_lseek")){
        if(U(2)>2 || fseek(f,(long)b,(int)A(2))) return uc_fail(m,EINVAL,BAD64);
        s->status[a]=s->push[a]=0;return (u32)ftell(f);
    }
    if(IS("_chsize_s")){
        if(!m->d.writable[a] || (s64)b<0) return uc_error(m,EINVAL);
        int e=fflush(f)?EIO:_chsize_s(_fileno(f),(s64)b);
        return e?uc_error(m,e):0;
    }
    if(IS("_locking")) return range_lock(m,s,(u32)a,U(1),(s32)A(2));
    return bad_file(m);
}

static u64 transfer(Machine *m,UCrt *s,const char *name)
{
    int fd=name[0]=='_',read=IS("fread") || IS("_read");
    u64 h=fd?handle(m,A(0)):A(3),p=fd?A(1):A(0),size=fd?1:A(1),n=fd?U(2):A(2);
    FILE *f=w_file(m,h);
    if(!size || !n) return 0;
    if(!f || (read && index_of(m,h)<3) || (!read && index_of(m,h)>=3 && !m->d.writable[index_of(m,h)]))
        return uc_fail(m,EBADF,fd?BAD64:0);
    if(size>m->capacity/n || !uc_range(m,p,size*n,read)) return uc_fail(m,EINVAL,fd?BAD64:0);
    u32 j=index_of(m,h);
    if(!read && (s->mode[j]&_O_APPEND)) _fseeki64(f,0,SEEK_END);
    size_t done=read?fread(M(p,size*n),size,n,f):fwrite(R(p,size*n),size,n,f);
    if(read && done) s->push[j]=0;
    if(feof(f)) s->status[j]|=1;
    if(ferror(f)){s->status[j]|=2;return uc_fail(m,EIO,fd && !done?BAD64:done);}
    return done;
}

static u64 console(Machine *m,UCrt *s,const char *name)
{
    if(IS("_kbhit")) return !!s->console;
    if(IS("_ungetch") || IS("_ungetwch")){
        if(s->console || U(0)>=65535) return BAD64;
        s->console=U(0)+1;return U(0);
    }
    if(IS("_getch") || IS("_getche") || IS("_getwch") || IS("_getwche")){
        u32 ch=s->console;s->console=0;
        if(!ch) return strstr(name,"wch")?65535:BAD64;
        if(strstr(name,"che")) fputc((int)ch-1,m->files[1]);
        return ch-1;
    }
    if(IS("_cputs")) return fputs(STR(A(0)),m->files[1])<0?BAD64:0;
    if(IS("_putwch")) return fputwc((wchar_t)A(0),m->files[1]);
    return (u32)fputc((int)A(0),m->files[1]);
}

/* Reapply text mode after core reopens the same file layer and position. */
int uc_reopen(Machine *m)
{
    u64 table=GET(m->d.scratch+W_EXTRAS,8);
    if(!table || !GET(table+8*X_UCRT,8)) return 1;
    UCrt *s=uc_state(m);
    if(!s) return 0;
    for(u32 j=3;j<64;j++){
        FILE *f=m->files[j];
        if(!f) continue;
        if(s->alias[j]) for(u32 k=3;k<j;k++) if(s->alias[k]==s->alias[j] && m->files[k]){
            int fd=_dup(_fileno(m->files[k]));
            if(fd<0) return 0;
            FILE *alias=_fdopen(fd,m->d.writable[j]?"rb+":"rb");
            if(!alias){_close(fd);return 0;}
            fclose(f);m->files[j]=f=alias;break;
        }
        if((s->mode[j]&_O_TEXT) && _setmode(_fileno(f),_O_TEXT)<0) return 0;
        if(s->push[j]){
            if(fgetc(f)==EOF || ungetc((int)s->push[j]-1,f)==EOF) return 0;
        }
    }
    return 1;
}

static u64 input(Machine *m,UCrt *s,const char *name)
{
    int line=IS("fgets"),put=IS("ungetc");
    u64 h=A(line?2:put?1:0);
    FILE *f=w_file(m,h);
    if(!f || index_of(m,h)<3) return uc_fail(m,EBADF,line?0:BAD64);
    u32 j=index_of(m,h);
    if(put){
        if(s->push[j] || (s32)A(0)==EOF || ungetc((int)A(0),f)==EOF) return BAD64;
        s->status[j]&=2;s->push[j]=(u8)A(0)+1u;return (u8)A(0);
    }
    u64 result;
    if(line){
        if((s32)A(1)<=0 || !uc_range(m,A(0),U(1),1)) return uc_fail(m,EINVAL,0);
        result=fgets((char *)M(A(0),U(1)),(int)A(1),f)?A(0):0;
    }else{
        int ch=fgetc(f);
        result=ch==EOF?BAD64:(u32)ch;
    }
    if(!line || U(1)>1) s->push[j]=0;
    if(feof(f)) s->status[j]|=1;
    if(ferror(f)) s->status[j]|=2;
    return result;
}

u64 uc_files(Machine *m,const char *name)
{
    UCrt *s=uc_state(m);
    if(!s) return uc_fail(m,ENOMEM,BAD64);
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("_getmaxstdio")) return s->max_streams?s->max_streams:64;
    if(IS("_setmaxstdio")){
        if(U(0)<3 || U(0)>64) return uc_fail(m,EINVAL,BAD64);
        for(u32 j=U(0);j<64;j++) if(m->files[j]) return uc_fail(m,EBUSY,BAD64);
        return s->max_streams=U(0);
    }
    if(IS("perror")){
        int code=(int)GET(uc_errno(m),4);
        const char *label=a?STR(a):"";
        char text[128];
        if(strerror_s(text,sizeof text,code)) strcpy(text,"Unknown error");
        if(m->files[2]) fprintf(m->files[2],"%s%s%s\n",label,*label?": ":"",text);
        return 0;
    }
    if(IS("fgetwc")){
        FILE *f=w_file(m,a);
        if(!f || index_of(m,a)<3) return uc_fail(m,EBADF,65535);
        u32 j=index_of(m,a),ch=fgetwc(f);
        s->push[j]=0;
        if(feof(f)) s->status[j]|=1;
        if(ferror(f)) s->status[j]|=2;
        return ch;
    }
    if(IS("fgetc") || IS("getc") || IS("ungetc") || IS("fgets")) return input(m,s,name);
    if(IS("fflush")){
        if(a) return w_file(m,a)?(u32)fflush(w_file(m,a)):bad_file(m);
        for(u32 i=1;i<64;i++) if(m->files[i] && (i<3 || m->d.writable[i]) && fflush(m->files[i]))
            return uc_fail(m,EIO,BAD64);
        return 0;
    }
    if(IS("_umask")){u32 old=s->mask;s->mask=U(0)&0600;return old;}
    if(IS("_mkdir") || IS("_unlink") || IS("rename") || IS("_fullpath") || strstr(name,"stat"))
        return uc_path(m,name);
    if(strstr(name,"fopen") || strstr(name,"freopen") || IS("_wfsopen") || IS("_fsopen")) return open_stream(m,s,name);
    if(IS("_creat") || IS("_wsopen_s") || IS("_open") || IS("_wopen")) return open_descriptor(m,s,name);
    if(IS("fread") || IS("fwrite") || IS("_read") || IS("_write")) return transfer(m,s,name);
    if(IS("_cputs") || IS("_kbhit") || strstr(name,"getch") || strstr(name,"getwch") ||
       IS("_putch") || IS("_putwch")) return console(m,s,name);
    if(IS("fputwc")){
        FILE *out=w_file(m,b);
        if(!out || out==m->files[0]) return uc_fail(m,EBADF,65535);
        return fputwc((wchar_t)a,out);
    }
    if(IS("fgetws")){
        FILE *in=w_file(m,c);
        if(!in || index_of(m,c)<3 || (s32)b<=0 || !uc_range(m,a,2ull*U(1),1)) return 0;
        return fgetws((wchar_t *)M(a,2ull*U(1)),(int)b,in)?a:0;
    }
    if(IS("_lock_file") || IS("_unlock_file") || IS("_get_stream_buffer_pointers") || IS("fclose") ||
       IS("fseek") || IS("_fseeki64") || IS("rewind") || IS("feof") || IS("ferror") || IS("clearerr")){
        FILE *f=w_file(m,a);
        if(!f) return bad_file(m);
        u32 j=index_of(m,a);
        if(IS("fclose")) return close_slot(m,s,a)?bad_file(m):0;
        if(IS("_lock_file") || IS("_unlock_file")) return uc_lock(m,uc_address(m,s->file_lock[j]),IS("_lock_file"));
        if(IS("_get_stream_buffer_pointers")){
            if(b) PUT(b,8,a);
            if(c) PUT(c,8,a+8);
            if(A(3)) PUT(A(3),8,a+24);
            return 0;
        }
        if(IS("feof")) return (s->status[j]&1) || feof(f);
        if(IS("ferror")) return (s->status[j]&2) || ferror(f);
        if(IS("clearerr")){clearerr(f);s->status[j]=0;return 0;}
        if(j<3) return bad_file(m);
        if(IS("rewind")){rewind(f);s->status[j]=s->push[j]=0;return 0;}
        if(U(2)>2 || _fseeki64(f,IS("fseek")?(s32)b:(s64)b,(int)c)) return uc_fail(m,EINVAL,BAD64);
        s->status[j]&=2;s->push[j]=0;return 0;
    }
    return descriptor(m,s,name);
}
