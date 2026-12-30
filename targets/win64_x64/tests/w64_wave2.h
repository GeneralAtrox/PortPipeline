/* Exercise the guest ABI before saving, then replay destruction twice. */
#include <oleauto.h>
typedef struct Wave2 {
    u64 b,token,source,etw,store,notification,dialog,image,pen,array,var;
} Wave2;

static X64_PART dialog_proc(X64Cpu *c)
{
    Machine *m=c->context;
    if(c->rdx==WM_INITDIALOG){
        u64 h=c->rcx,result=c->r9;
        assert(RUN(dialogs,SetDlgItemTextW,h,10,W("Ready"),0));
        if(result) assert(RUN(ui,EndDialog,h,result,0,0));
    }
    c->rax=1;c->rip=xpop(c,8);
}

static void arrays(Machine *m,Wave2 *s)
{
    u64 b=s->b,src=b+64,dst=b+96;
    call(m,w_winapi,"oleaut32#8",src,0,0,0);
    u64 text=RUN(automation,SysAllocStringLen,W("A\0Z"),3,0,0);
    assert(text && GET(text-4,4)==6 && GET(text+4,4)=='Z');
    assert(RUN(automation,SysStringLen,text,0,0,0)==3);
    PUT(src,2,VT_BSTR);PUT(src+8,8,text);
    assert(!RUN(automation,VariantCopy,dst,src,0,0));
    assert(GET(dst+8,8)!=text && GET(GET(dst+8,8)+4,2)=='Z');
    assert(!call(m,w_winapi,"oleaut32#9",src,0,0,0));
    assert(!call(m,w_winapi,"oleaut32#9",dst,0,0,0));
    PUT(src,2,VT_I4);PUT(src+8,4,125);
    assert(!RUN(automation,VariantChangeType,dst,src,0,VT_BSTR));
    assert(!wcscmp(w_wide(m,GET(dst+8,8)),L"125"));
    assert(!RUN(automation,VariantChangeType,dst,dst,0,VT_UI2));
    assert(GET(dst,2)==VT_UI2 && GET(dst+8,2)==125);
    PUT(b,4,3);PUT(b+4,4,1);PUT(b+8,4,2);PUT(b+12,4,7);
    u64 a=RUN(automation,SafeArrayCreate,VT_I4,2,b,0);
    assert(a && RUN(automation,SafeArrayGetDim,a,0,0,0)==2);
    assert(!RUN(automation,SafeArrayGetLBound,a,2,b,0) && GET(b,4)==7);
    assert(!RUN(automation,SafeArrayGetUBound,a,1,b,0) && GET(b,4)==3);
    assert(!RUN(automation,SafeArrayGetVartype,a,b,0,0) && GET(b,2)==VT_I4);
    PUT(b,4,2);PUT(b+4,4,8);
    assert(!RUN(automation,SafeArrayPutElement,a,b,src+8,0));
    assert(!RUN(automation,SafeArrayPtrOfIndex,a,b,b+24,0));
    assert(GET(b+24,8)==GET(a+16,8)+16 && GET(GET(b+24,8),4)==125);
    PUT(b,4,4);assert(RUN(automation,SafeArrayPtrOfIndex,a,b,b+24,0)==0x8002000b);
    assert(!RUN(automation,SafeArrayDestroy,a,0,0,0));
    assert(RUN(automation,SafeArrayDestroy,a,0,0,0)==0x80070057);
    a=RUN(automation,SafeArrayCreateVector,VT_BSTR,0xffffffff,2,0);
    assert(a);
    text=call(m,w_winapi,"oleaut32#2",W("wave"),0,0,0);
    PUT(b,4,0xffffffff);
    assert(!RUN(automation,SafeArrayPutElement,a,b,text,0));
    call(m,w_winapi,"oleaut32#6",text,0,0,0);
    PUT(src,2,VT_ARRAY|VT_BSTR);PUT(src+8,8,a);
    assert(!RUN(automation,VariantCopy,dst,src,0,0));
    assert(GET(dst+8,8)!=a);
    assert(!RUN(automation,SafeArrayAccessData,a,b,0,0));
    assert(!wcscmp(w_wide(m,GET(GET(b,8),8)),L"wave"));
    assert(RUN(automation,SafeArrayDestroy,a,0,0,0)==0x8002000d);
    assert(call(m,w_winapi,"oleaut32#9",src,0,0,0)==0x8002000d);
    assert(RUN(automation,GetErrorInfo,0,b,0,0)==1 && !GET(b,8));
    s->array=a;s->var=src;
}
static void security_test(Machine *m,Wave2 *s)
{
    u64 b=s->b+128,needed=b+8,out=b+16;
    assert(RUN(core,OpenProcessToken,BAD64,8,b,0));s->token=GET(b,8);
    ARG(4,needed);
    assert(!RUN(identity,GetTokenInformation,s->token,1,0,0) && E()==122 && GET(needed,4)==44);
    PUT(out,4,1234);
    assert(!RUN(identity,GetTokenInformation,s->token,1,out,43) && GET(out,4)==1234);
    assert(RUN(identity,GetTokenInformation,s->token,1,out,44));
    u64 sid=GET(out,8);
    assert(sid==out+16 && RUN(identity,GetLengthSid,sid,0,0,0)==28);
    assert(GET(RUN(identity,GetSidSubAuthority,sid,4,0,0),4)==1001);
    assert(RUN(identity,CopySid,28,b+80,sid,0) && !memcmp(R(b+80,28),R(sid,28),28));
    u64 row=b+128;PUT(row,4,0x24);PUT(row+4,4,1);
    RUN(identity,BuildTrusteeWithSidW,row+16,sid,0,0);
    assert(!RUN(identity,SetEntriesInAclW,1,row,0,b));
    u64 acl=GET(b,8);
    assert(!RUN(identity,GetEffectiveRightsFromAclW,acl,row+16,needed,0) && GET(needed,4)==0x24);
    RUN(core,LocalFree,acl,0,0,0);
    assert(RUN(identity,ConvertStringSecurityDescriptorToSecurityDescriptorW,
               W("D:(A;;GA;;;WD)"),1,b,needed));
    u64 sd=GET(b,8);
    assert(GET(sd+2,2)==0x8004 && GET(sd+GET(sd+16,4)+4,2)==1);
    RUN(core,LocalFree,sd,0,0,0);
    ARG(10,b);ARG(4,0);
    assert(RUN(identity,AllocateAndInitializeSid,sid+2,2,32,545));
    assert(RUN(identity,GetLengthSid,GET(b,8),0,0,0)==16);
    RUN(identity,FreeSid,GET(b,8),0,0,0);
    u64 duplicate;
    assert(RUN(identity,DuplicateToken,s->token,SecurityImpersonation,b,0));
    duplicate=GET(b,8);
    ARG(4,needed);
    assert(RUN(identity,GetTokenInformation,duplicate,TokenType,out,4));
    assert(GET(out,4)==TokenImpersonation && RUN(core,CloseHandle,duplicate,0,0,0));
    assert(RUN(identity,AllocateLocallyUniqueId,out,0,0,0));
    assert(RUN(identity,AllocateLocallyUniqueId,b,0,0,0) && GET(b,8)==GET(out,8)+1);
    u64 manager=RUN(identity,OpenSCManagerW,0,0,1,0);
    assert(manager && !RUN(identity,OpenServiceW,manager,W("absent"),1,0));
    assert(E()==ERROR_SERVICE_DOES_NOT_EXIST && RUN(identity,CloseServiceHandle,manager,0,0,0));
    assert(!RUN(identity,CloseServiceHandle,manager,0,0,0) && E()==6);
    ARG(4,0);
    assert(!RUN(identity,CreateProcessWithLogonW,0,0,0,0) && E()==5);
    assert(!RUN(identity,OpenSCManagerW,W("remote"),0,1,0) && E()==5);
    assert(RUN(providers,CryptAcquireContextW,b,0,0,1));
    assert(!RUN(providers,CryptGetUserKey,GET(b,8),1,out,0) && !GET(out,8));
    ARG(4,0);ARG(5,needed);
    assert(RUN(providers,CryptEnumProvidersW,0,0,0,b) && GET(needed,4)>2);
    assert(!RUN(providers,CryptEnumProvidersW,1,0,0,b) && E()==259);
    assert(RUN(providers,SystemFunction036,out,16,0,0));
    s->store=RUN(providers,CertOpenSystemStoreW,0,W("ROOT"),0,0);
    assert(s->store && !RUN(winapi,CertEnumCertificatesInStore,s->store,0,0,0));
}
static void process_test(Machine *m,Wave2 *s)
{
    u64 b=s->b+384;
    u64 src=W("%UserProfile%\\%X%\\%NotInGuest%");
    assert(RUN(winapi,SetEnvironmentVariableW,W("X"),W("guest"),0,0));
    u64 n=RUN(process_info,ExpandEnvironmentStringsW,src,0,0,0);
    PUT(b,2,77);
    assert(n==sizeof(L"G:\\User\\guest\\%NotInGuest%")/2);
    assert(RUN(process_info,ExpandEnvironmentStringsW,src,b,n-1,0)==n && GET(b,2)==77);
    assert(RUN(process_info,ExpandEnvironmentStringsW,src,b,n,0)==n);
    assert(!wcscmp(w_wide(m,b),L"G:\\User\\guest\\%NotInGuest%"));
    assert(!RUN(winapi,SetErrorMode,3,0,0,0));
    assert(RUN(process_info,GetErrorMode,0,0,0,0)==3);
    assert(RUN(winapi,SetConsoleMode,m->d.streams+32,6,0,0));
    assert(RUN(winapi,GetConsoleMode,m->d.streams+32,b,0,0) && GET(b,4)==6);
    assert(RUN(core,GetConsoleScreenBufferInfo,m->d.streams+32,b,0,0) && GET(b,2)==80);
    assert(!RUN(process_info,HeapLock,7,0,0,0) && E()==6);
    assert(RUN(process_info,HeapLock,1,0,0,0));
    PUT(b,8,0);
    assert(RUN(process_info,HeapWalk,1,b,0,0) && GET(b,8)>=HEAP64);
    assert(RUN(process_info,HeapUnlock,1,0,0,0));
    assert(!RUN(process_info,VirtualQueryEx,123,BASE,b,48) && E()==6);
    assert(RUN(process_info,VirtualQueryEx,BAD64,BASE,b,48)==48);
    u64 block=w_alloc(m,16);PUT(block,4,88);
    block=RUN(process_info,GlobalReAlloc,block,64,0x40,0);
    assert(block && GET(block,4)==88 && !GET(block+16,4));
    w_free(m,block);
    s->notification=RUN(process_info,CreateMemoryResourceNotification,1,0,0,0);
    assert(s->notification);
}
static void calendar_test(Machine *m,Wave2 *s)
{
    u64 b=s->b+640;
    assert(!RUN(calendar,GetDynamicTimeZoneInformation,b,0,0,0));
    assert(!wcscmp(w_wide(m,b+172),L"UTC"));
    assert(RUN(calendar,GetTimeZoneInformationForYear,2026,b,b+448,0));
    assert(!GET(b+448,4));
    assert(RUN(calendar,EnumDynamicTimeZoneInformation,1,b,0,0)==259);
    assert(RUN(calendar,LocaleNameToLCID,W("en-US"),0,0,0)==0x409);
    assert(RUN(calendar,LCIDToLocaleName,0x409,b,20,0)==6 && !wcscmp(w_wide(m,b),L"en-US"));
    ARG(4,b);ARG(5,64);
    assert(RUN(calendar,GetCurrencyFormatEx,0,0,W("1234.5"),0));
    assert(!wcscmp(w_wide(m,b),L"$1,234.50"));
    assert(RUN(calendar,GetNumberFormatEx,0,0,W("1234.5"),0));
    assert(!wcscmp(w_wide(m,b),L"1,234.50"));
    assert(RUN(calendar,GetDateFormatA,0x409,0,0,w_copy(m,"yyyy",5))==5);
    assert(!strcmp(STR(b),"2023"));
    PUT(b+200,4,1);
    assert(!RUN(calendar,GetUserPreferredUILanguages,8,b+208,b,b+200) && E()==122);
    assert(RUN(calendar,GetUserPreferredUILanguages,8,b+208,b,b+200));
    assert(GET(b+200,4)==7 && GET(b+12,2)==0);
}
static Wave2 wave_start(Machine *m)
{
    Wave2 s={0};s.b=w_alloc(m,2048);
    arrays(m,&s);security_test(m,&s);process_test(m,&s);calendar_test(m,&s);
    u64 b=s.b+1152;
    assert(!RUN(event_log,EventRegister,b,0,0,b+16));s.etw=GET(b+16,8);
    assert(!RUN(event_log,EventActivityIdControl,5,b,0,0));
    s.source=RUN(event_log,RegisterEventSourceW,0,W("Guest"),0,0);
    assert(s.etw && s.source);
    PUT(BASE+0x3010,4,5);ARG(4,73);
    assert(RUN(dialogs,DialogBoxParamW,BASE,1,0,BASE+0x1050)==73);
    ARG(4,0);s.dialog=RUN(dialogs,CreateDialogParamW,BASE,1,0,BASE+0x1050);
    assert(s.dialog && RUN(ui,IsWindow,s.dialog,0,0,0));
    assert(RUN(dialogs,CheckDlgButton,s.dialog,10,1,0));
    PUT(BASE+0x3010,4,6);PUT(BASE+0x3100,2,3);
    memcpy(M(BASE+0x3102,6),L"ABC",6);
    assert(RUN(dialogs,LoadStringW,BASE,0,b,4)==3 && !wcscmp(w_wide(m,b),L"ABC"));
    ARG(5,0);s.image=RUN(dialogs,LoadImageW,0,32512,IMAGE_ICON,0);
    assert(s.image && RUN(dialogs,DrawIconEx,1,0,0,s.image));
    u64 copy=RUN(dialogs,CopyImage,s.image,IMAGE_ICON,0,0);
    assert(copy && copy!=s.image && RUN(core,DestroyIcon,copy,0,0,0));
    u64 menu=RUN(dialogs,GetSystemMenu,s.dialog,0,0,0),row=b+128;
    PUT(row,4,80);PUT(row+4,4,MIIM_ID|MIIM_STRING);PUT(row+16,4,22);
    PUT(row+56,8,W("Exit"));
    assert(menu && RUN(dialogs,InsertMenuItemW,menu,0,1,row));
    PUT(row+56,8,b);PUT(row+64,4,16);
    assert(RUN(ui,GetMenuItemInfoW,menu,22,0,row) && !wcscmp(w_wide(m,b),L"Exit"));
    assert(!RUN(dialogs,UiaClientsAreListening,0,0,0,0));
    assert(!RUN(dialogs,SetWindowTheme,s.dialog,0,0,0));
    s.pen=RUN(drawing,CreatePen,0,1,0x123456,0);
    assert(s.pen && RUN(ui,SelectObject,1,s.pen,0,0)==1);
    assert(RUN(drawing,MoveToEx,1,3,4,0) && RUN(drawing,LineTo,1,6,4,0));
    ARG(4,4);ARG(5,4);
    u64 region=RUN(drawing,CreateRoundRectRgn,0,0,20,20);
    assert(region && RUN(drawing,PtInRegion,region,5,5,0));
    assert(!RUN(drawing,PtInRegion,region,0,0,0));
    assert(RUN(ui,DeleteObject,region,0,0,0));
    return s;
}
static void wave_mutate(Machine *m,const Wave2 *s)
{
    u64 b=s->b+1200;
    ARG(5,0);ARG(6,0);
    assert(RUN(event_log,ReportEventW,s->source,1,0,0));
    assert(!RUN(event_log,EventWrite,s->etw,b,0,0));
    assert(!RUN(event_log,EventActivityIdControl,1,b,0,0) && GET(b,4)==1);
    assert(!RUN(event_log,EventActivityIdControl,5,b,0,0));
    assert(!RUN(event_log,EventUnregister,s->etw,0,0,0));
    assert(RUN(event_log,EventWrite,s->etw,b,0,0)==6);
    assert(RUN(event_log,DeregisterEventSource,s->source,0,0,0));
    assert(!RUN(event_log,ReportEventW,s->source,1,0,0) && E()==6);
    assert(RUN(core,CloseHandle,s->token,0,0,0));
    assert(!RUN(core,CloseHandle,s->token,0,0,0));
    assert(RUN(winapi,CertCloseStore,s->store,0,0,0));
    assert(RUN(process_info,QueryMemoryResourceNotification,s->notification,b,0,0));
    assert(RUN(core,CloseHandle,s->notification,0,0,0));
    assert(RUN(winapi,SetErrorMode,0,0,0,0)==3);
    assert(!RUN(automation,SafeArrayUnaccessData,s->array,0,0,0));
    assert(!call(m,w_winapi,"oleaut32#9",s->var,0,0,0));
    assert(!call(m,w_winapi,"oleaut32#9",s->var+32,0,0,0));
    assert(RUN(dialogs,GetDlgItemTextW,s->dialog,10,b,16)==5);
    assert(!wcscmp(w_wide(m,b),L"Ready") && RUN(dialogs,IsDlgButtonChecked,s->dialog,10,0,0)==1);
    assert(RUN(ui,DestroyWindow,s->dialog,0,0,0));
    assert(RUN(core,DestroyIcon,s->image,0,0,0));
    assert(!RUN(dialogs,DrawIconEx,1,0,0,s->image));
    assert(RUN(drawing,GetPixel,1,4,4,0)==0x123456);
    assert(RUN(ui,SelectObject,1,1,0,0)==s->pen);
    assert(RUN(ui,DeleteObject,s->pen,0,0,0));
}
