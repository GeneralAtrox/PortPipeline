/* No SDK binaries. Translated entry points inspect Microsoft x64 arguments. */
#include "w64.h"
#include <assert.h>

#define BASE 0x140000000ull
#define HITS (BASE+0x1800)
#define PC(i) (BASE+0x1000+16*(i))
#define EOS(n,a,b,c,d) call(m,w_eos_offline,"EOS_" #n,a,b,c,d)
#define MOD(n,a,b,c,d) call(m,w_modio_offline,"modio" #n,a,b,c,d)
#define ST(n,a,b,c) call(m,w_stove_offline,#n,a,b,c,0)
#define METHOD(n,a,b) call(m,w_stove_offline,n,a,b,0,0)
#define CODE(a) METHOD("?GetResultCode@Result@PCSDK@Stove@@QEBAIXZ",a,0)
#define SUCCESSFUL(a) METHOD("?IsSuccessful@Result@PCSDK@Stove@@QEBA_NXZ",a,0)
#define ARG(i,v) PUT(m->cpu.rsp+8+8*(i),8,v)
static Machine machine;
static u8 image[0x4000];

static u64 call(Machine *m,Service fn,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return fn(m,name);
}

static X64_PART callback(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    u64 id=(cpu->rip-BASE-0x1000)/16,a=A(0),b=A(1),root=GET(HITS+8,8);
    if(id==10){
        u64 index=GET(HITS+16,8)+1;
        assert(GET(a+8,8)==index);
        assert(GET(a,4)==(index==78?13u:1u) || (index<78 && GET(a,4)==4));
        PUT(HITS+16,8,index);
    }else if(id==11){
        assert(a==GET(HITS+24,8)+1 && GET(b,4)==503);
        PUT(HITS+24,8,a);
    }else if(id<=3){
        assert(GET(a,4)==(id==2?4u:1u) && GET(a+8,8)==id*111 && !GET(a+16,8));
        if(id==1){
            u64 platform=GET(root+8,8),auth=GET(root+16,8);
            EOS(Auth_Login,auth,root,333,PC(3));
            EOS(Platform_Tick,platform,0,0,0); /* recursive pump defers work */
            assert(!GET(HITS,8));
        }
    }else if(id==4){
        assert(a==444 && GET(b,4)==503 && GET(b+24,4)==503);
        assert(!GET(A(2),8) && !strcmp(STR(GET(b+32,8)),"mod.io unavailable offline"));
    }else if(id==5){
        assert(GET(a,4)==503 && !b && !A(2));
    }else if(id==6){
        assert(a==503 && b==666);
    }else{
        if(id==9) assert(!b && !A(2));
        u64 out=root+128;
        assert(METHOD("?GetResult@CallbackResult@PCSDK@Stove@@QEBA?AUResult@23@XZ",a,out)==out);
        assert(!SUCCESSFUL(out) && CODE(out)==(id==9?16u:17u));
        if(id==7) assert(b==1);
        u64 message=METHOD("?GetErrorMessage@CallbackResult@PCSDK@Stove@@QEBAPEB_WXZ",a,0);
        assert(GET(message,2)=='S');
    }
    if(id<10) PUT(HITS,8,10*GET(HITS,8)+id);
    cpu->rax=0;cpu->rip=xpop(cpu,8);
}

#define TARGET(i) {PC(i),callback}
static const WEntry code[]={TARGET(1),TARGET(2),TARGET(3),TARGET(4),TARGET(5),
                            TARGET(6),TARGET(7),TARGET(8),TARGET(9),TARGET(10),TARGET(11)};
static const WSection sections[]={{0x1000,sizeof image,0xc0000040}};
static const u32 callbacks[]={0};
static const WModule modules[]={{.name="offline.exe",.length=sizeof image,.callbacks=callbacks}};
static const WImport imports[]={{0x1100,"EOS_Initialize",w_eos_offline}};
const WProgram program={
    .base=BASE,.length=sizeof image,.sections=sections,.nsec=1,.modules=modules,.nmod=1,
    .code=code,.ncode=11,.imports=imports,.count=1,.arena_mib=32
};

static void helpers(Machine *m,u64 p)
{
    u64 buf=p+256,len=p+160,src=p+192;
    assert(!strcmp(STR(EOS(EResult_ToString,1,0,0,0)),"EOS_NoConnection"));
    assert(!strcmp(STR(EOS(EResult_ToString,14,0,0,0)),"EOS_NotConfigured"));
    assert(!EOS(EResult_IsOperationComplete,19,0,0,0) && EOS(EResult_IsOperationComplete,4,0,0,0));
    assert(strstr(STR(EOS(GetVersion,0,0,0,0)),"offline"));
    PUT(buf,1,42);PUT(src,2,0xab00);PUT(len,4,4);
    assert(EOS(ByteArray_ToString,src,2,buf,len)==22 && GET(len,4)==5 && GET(buf,1)==42);
    assert(!EOS(ByteArray_ToString,src,2,buf,len) && !strcmp(STR(buf),"00AB"));
    assert(EOS(ByteArray_ToString,0,2,buf,len)==10);
    assert(!EOS(EpicAccountId_FromString,buf,0,0,0));
    memcpy(M(src,33),"0123456789abcdef0123456789abcdef",33);
    u64 epic=EOS(EpicAccountId_FromString,src,0,0,0),product=EOS(ProductUserId_FromString,src,0,0,0);
    assert(epic && product && epic!=product && epic==EOS(EpicAccountId_FromString,src,0,0,0));
    assert(EOS(EpicAccountId_IsValid,epic,0,0,0) && !EOS(ProductUserId_IsValid,epic,0,0,0));
    assert(!EOS(EpicAccountId_IsValid,epic+1,0,0,0) && !EOS(ProductUserId_IsValid,0,0,0,0));
    assert(EOS(EpicAccountId_ToString,epic,buf,len,0)==22 && GET(len,4)==33);
    assert(!EOS(ProductUserId_ToString,product,buf,len,0) && !strcmp(STR(buf),STR(src)));
    assert(EOS(ProductUserId_ToString,epic,buf,len,0)==3);
    PUT(p+56,8,product);
}

static void setup_eos(Machine *m,u64 p)
{
    PUT(p,4,99);
    assert(EOS(Shutdown,0,0,0,0)==14 && !EOS(Platform_Create,p,0,0,0));
    assert(EOS(Initialize,0,0,0,0)==10 && EOS(Initialize,p,0,0,0)==13);
    PUT(p,4,5);
    assert(!EOS(Initialize,p,0,0,0) && EOS(Initialize,p,0,0,0)==15);
    helpers(m,p);
    PUT(p,4,99);assert(!EOS(Platform_Create,p,0,0,0));
    PUT(p,4,15);
    u64 h=EOS(Platform_Create,p,0,0,0),h2=EOS(Platform_Create,p,0,0,0);
    assert(h && h2 && h!=h2);
    PUT(p,4,1);
    u64 auth=EOS(Platform_GetAuthInterface,h,0,0,0),auth2=EOS(Platform_GetAuthInterface,h2,0,0,0);
    u64 connect=EOS(Platform_GetConnectInterface,h,0,0,0);
    assert(auth && auth2 && connect && auth!=connect && auth!=auth2);
    assert(!EOS(Platform_GetAuthInterface,auth,0,0,0));
    assert(EOS(Platform_GetPlatformInterface,h,0,0,0)==h);
    assert(EOS(Platform_GetModsInterface,h,0,0,0) && EOS(Platform_GetKWSInterface,h,0,0,0));
    assert(EOS(Platform_GetProgressionSnapshotInterface,h,0,0,0));
    assert(EOS(Platform_GetCustomInvitesInterface,h,0,0,0));
    assert(!EOS(Platform_SetNetworkStatus,h,2,0,0) && EOS(Platform_GetNetworkStatus,h,0,0,0)==1);
    assert(!EOS(Platform_SetApplicationStatus,h,1,0,0) && EOS(Platform_GetApplicationStatus,h,0,0,0)==1);
    assert(!EOS(Auth_GetLoggedInAccountsCount,auth,0,0,0) && !EOS(Auth_GetLoginStatus,auth,0,0,0));
    PUT(p+64,8,77);
    assert(EOS(Auth_CopyUserAuthToken,auth,p,0,p+64)==4 && !GET(p+64,8));
    assert(!EOS(Auth_AddNotifyLoginStatusChanged,connect,p,0,PC(1)));
    assert(!EOS(Auth_AddNotifyLoginStatusChanged,auth,p,0,PC(1)+1));
    for(int i=0;i<128;i++){
        u64 n=EOS(Auth_AddNotifyLoginStatusChanged,auth,p,111,PC(1));
        assert(n==(u64)i+1);
    }
    assert(!EOS(Auth_AddNotifyLoginStatusChanged,auth,p,0,PC(1)));
    EOS(Auth_RemoveNotifyLoginStatusChanged,auth2,1,0,0);
    assert(!EOS(Auth_AddNotifyLoginStatusChanged,auth,p,0,PC(1)));
    EOS(Auth_RemoveNotifyLoginStatusChanged,auth,1,0,0);
    PUT(p+8,8,h);PUT(p+16,8,auth);
    EOS(Auth_Login,auth2,p,111,PC(1));
    EOS(Platform_Release,h2,0,0,0);
    EOS(Platform_Tick,h2,0,0,0);
    assert(!EOS(Platform_GetAuthInterface,h2,0,0,0));
    EOS(Auth_Login,auth2,p,111,PC(1));
    EOS(Auth_Login,auth,p,111,PC(1));
    EOS(Auth_Logout,auth,p,222,PC(2));
    EOS(Auth_Login,auth,p,222,PC(1)+1);
    u64 lobby=EOS(Platform_GetLobbyInterface,h,0,0,0);
    assert(!EOS(Lobby_CreateLobbySearch,lobby,p,p+72,0));
    u64 search=GET(p+72,8);
    assert(search && !EOS(LobbySearch_GetSearchResultCount,search,p,0,0));
    EOS(LobbySearch_Release,search,0,0,0);
    EOS(LobbySearch_Find,search,p,111,PC(1));
}

static void setup_modio(Machine *m,u64 p)
{
    MOD(Init,0,0,0,0);
    MOD(AuthenticateViaToken,p,0,0,0);
    assert(!MOD(IsLoggedIn,0,0,0,0) && !MOD(GetAllInstalledModsCount,0,0,0,0));
    assert(MOD(GetModState,44,0,0,0)==1 && !MOD(IsCurrentUserSubscribed,44,0,0,0));
    PUT(p+320,8,123);
    assert(MOD(GetCurrentUser,p+320,0,0,0)==p+320 && !GET(p+320,8));
    memcpy(M(p+320,4),"A\xc3\xa9",4);
    call(m,w_modio_offline,"windowsUTF8ToAnsi",p+320,p+400,0,0);
    assert(GET(p+400,2)==0xe941 && !GET(p+402,1));
    MOD(GetMod,444,9,PC(4),0);
    MOD(SetEventListener,PC(5),0,0,0);
    MOD(PollEvents,0,0,0,0);
    MOD(SetEventListener,0,0,0,0);
    MOD(SetEventListener,PC(5),0,0,0);
    MOD(PollEvents,0,0,0,0);
    MOD(SetDownloadListener,PC(6),0,0,0);
    MOD(DownloadMod,999,0,0,0);
    MOD(CancelModDownload,999,0,0,0);
    MOD(DownloadMod,666,0,0,0);
}

static void setup_stove(Machine *m,u64 p)
{
    u64 r=p+128,out=p+480;
    assert(CODE(0)==5 && !SUCCESSFUL(0));
    assert(ST(Base_GetVersion,r,out,2)==r && CODE(r)==5 && !GET(out,2));
    assert(ST(Ownership_GetVersion,r,out,64)==r && SUCCESSFUL(r) && GET(out,2)=='0');
    assert(ST(Ownership_Initialize,r,0,0)==r && CODE(r)==16);
    assert(ST(IAP_Initialize,r,0,0)==r && !SUCCESSFUL(r));
    assert(ST(Base_GetAccessToken,r,out,64)==r && CODE(r)==17 && !GET(out,2));
    assert(ST(Base_RestartAppIfNecessary,p,0,0));
    ST(Base_RestartAppIfNecessaryAsync,p,500,PC(7));
    ST(Base_Initialize,p,PC(8),0);
    ST(GameSupport_AllAchievement,PC(9),0,0);
    ST(Base_Initialize,p,PC(8)+1,0);
}

static void replay(Machine *m,u64 p)
{
    u64 h=GET(p+8,8),auth=GET(p+16,8);
    assert(!GET(HITS,8) && EOS(ProductUserId_IsValid,GET(p+56,8),0,0,0));
    assert(EOS(Auth_AddNotifyLoginStatusChanged,auth,p,0,PC(1))==129);
    EOS(Platform_Tick,h,0,0,0);assert(GET(HITS,8)==12);
    EOS(Platform_Tick,h,0,0,0);assert(GET(HITS,8)==123);
    MOD(Process,0,0,0,0);assert(GET(HITS,8)==123456);
    ST(Base_RunCallbackWithTimeout,1,0,0);assert(GET(HITS,8)==123456789);
    EOS(Auth_Login,auth,p,111,PC(1));
    EOS(Platform_Release,h,0,0,0);
    u64 next=EOS(Platform_Create,p,0,0,0);
    assert(next && next!=h && !EOS(Platform_GetAuthInterface,h,0,0,0));
    EOS(Platform_Tick,next,0,0,0);
    assert(!EOS(Shutdown,0,0,0,0) && EOS(Shutdown,0,0,0,0)==14);
    MOD(PollEvents,0,0,0,0);MOD(Shutdown,0,0,0,0);MOD(Process,0,0,0,0);
    ST(Base_Initialize,p,PC(8),0);
    ST(Base_UnInitialize,p+128,0,0);ST(Base_RunCallback,0,0,0);
    assert(GET(HITS,8)==123456789);
}

#include "w64_sdk_calls.h"

int main(void)
{
    Machine *m=&machine;
    assert(w_load(m,&program,image,BASE));
    m->steady=1;m->cpu.rsp-=512;
    u64 p=w_alloc(m,1024);
    PUT(HITS+8,8,p);
    setup_eos(m,p);setup_modio(m,p);setup_stove(m,p);
    u32 size=w_size(m);
    u8 *before=malloc(size),*after=malloc(size);
    assert(before && after && w_checkpoint(m,before,0));
    FILE *file=fopen("checkpoint.bin","wb");
    assert(file && fwrite(before,1,size,file)==size && !fclose(file));
    for(int i=0;i<2;i++){
        replay(m,p);
        assert(!EOS(Initialize,p,0,0,0));
        assert(EOS(ProductUserId_FromString,p+192,0,0,0)!=GET(p+56,8));
        assert(!EOS(ProductUserId_IsValid,GET(p+56,8),0,0,0));
        MOD(Init,0,0,0,0);
        all_requests(m,p);
        assert(w_restore(m,before,size) && w_size(m)==size && w_checkpoint(m,after,0));
        assert(!memcmp(before,after,size));
    }
    free(before);free(after);w_destroy(m);
    return 0;
}
