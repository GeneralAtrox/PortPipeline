/* Snapshot directory enumerations as guest WIN32_FIND_DATAW records. */
static u64 find_files(Machine *m,u64 pattern,u64 out,u32 info,u32 search,u32 flags)
{
    wchar_t dir[260],path[260];
    const wchar_t *text=w_wide(m,pattern);
    if(wcslen(text)>230) return BAD64;
    wcscpy(dir,text);
    wchar_t *leaf=dir+wcslen(dir);
    while(leaf>dir && leaf[-1]!='/' && leaf[-1]!='\\') --leaf;
    text+=leaf-dir;
    if(!*text || wcspbrk(text,L":\"<>|") || wcsstr(text,L"..")) return BAD64;
    *leaf=0;
    u64 first=0,last=0,overlay_tail=0;
    for(int pass=0;pass<2;pass++){
        if(!resolve_path(m,dir,0,path,pass,pass+1)) continue;
        if(wcslen(path)+wcslen(text)+2>260) continue;
        wcscat(path,L"\\");wcscat(path,text);
        WIN32_FIND_DATAW row={0};
        HANDLE h=FindFirstFileExW(path,(FINDEX_INFO_LEVELS)info,&row,FindExSearchNameMatch,NULL,flags);
        if(h==INVALID_HANDLE_VALUE) continue;
        do{
            if(row.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) continue;
            if(search && !(row.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) continue;
            w_times(m,&row.ftCreationTime,3);
            /* Saves shadow assets by leaf name, not by entire directory. */
            int duplicate=0;
            if(overlay_tail) for(u64 p=first;p;p=GET(p,8)){
                const WIN32_FIND_DATAW *prior=(const WIN32_FIND_DATAW *)R(p+8,sizeof row);
                if(!_wcsicmp(prior->cFileName,row.cFileName)){duplicate=1;break;}
                if(p==overlay_tail) break;
            }
            if(duplicate) continue;
            u64 next=w_alloc(m,8+sizeof row);
            if(!next) break;
            memcpy(M(next+8,sizeof row),&row,sizeof row);
            if(last) PUT(last,8,next);else first=next;
            last=next;
        }while(FindNextFileW(h,&row));
        FindClose(h);
        if(!pass) overlay_tail=last;
    }
    if(!first) return BAD64;
    memcpy(M(out,sizeof(WIN32_FIND_DATAW)),R(first+8,sizeof(WIN32_FIND_DATAW)),sizeof(WIN32_FIND_DATAW));
    return first;
}
