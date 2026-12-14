/* File and volume metadata calls. Included by xb_file.c for its handle and path helpers. */
static int file_info(unsigned ord, const TcArgs *a, u64 *r3)
{
    switch (ord) {
    case 247: {   /* NtSetInformationFile(file, io status *, record *, room, class): class 14 sets the position. Full Auto sets EOF (20)
                   * and allocation size (19) after writing its profile (824989e8 under 821fb118). */
        XbFile *f = file_of((u32)a->r[0]);
        u32 cls = (u32)a->r[4];
        LARGE_INTEGER at;
        if (cls == 19u || cls == 20u) {
            FILE_INFO_BY_HANDLE_CLASS info = cls == 19u ? FileAllocationInfo : FileEndOfFileInfo;
            DWORD error = ERROR_SUCCESS;
            u32 status = 0;
            if ((u32)a->r[3] < 8u) status = 0xC0000004u;   /* STATUS_INFO_LENGTH_MISMATCH */
            else if (!f->h) status = 0xC000000Du;          /* STATUS_INVALID_PARAMETER */
            else {
                LARGE_INTEGER size;   /* Both host records consist of one signed 64-bit size. */
                size.QuadPart = (LONGLONG)rd64((u32)a->r[2]);
                AcquireSRWLockExclusive(&f->at);
                if (!SetFileInformationByHandle(f->h, info, &size, sizeof size)) error = GetLastError();
                ReleaseSRWLockExclusive(&f->at);
                if (error == ERROR_ACCESS_DENIED) status = 0xC0000022u;
                else if (error == ERROR_INVALID_PARAMETER || error == ERROR_NEGATIVE_SEEK) status = 0xC000000Du;
                else if (error == ERROR_DISK_FULL) status = 0xC000007Fu;
                else if (error != ERROR_SUCCESS) status = 0xC0000001u;
            }
            io_done((u32)a->r[1], status, 0);
            *r3 = XB_STATUS(status);
            return 1;
        }
        if (cls != 14u || !f->h) xb_stop("file_info", "a file information class not written", cls);
        at.QuadPart = (LONGLONG)rd64((u32)a->r[2]);
        AcquireSRWLockExclusive(&f->at);
        SetFilePointerEx(f->h, at, NULL, FILE_BEGIN);
        ReleaseSRWLockExclusive(&f->at);
        io_done((u32)a->r[1], 0, 0);
        *r3 = 0;
        return 1;
    }
    case 232: {   /* NtQueryInformationFile(file, io status *, record *, room, class): first stop 821b8c20 (GetFileInformationByHandle) under 82096fe0, room 0x38: class
                   * 34, four times, allocated, size, attributes. Class 14 is the position, for 821b87b0 going from where it is. Another class stops */
        XbFile *f = file_of((u32)a->r[0]);
        u32 rec = (u32)a->r[2];
        BY_HANDLE_FILE_INFORMATION d = {0};
        if ((u32)a->r[4] == 27u) {   /* FileXctdCompressionInformation: host-backed files have no XCTD filesystem compression metadata. */
            u32 status = (u32)a->r[3] < 4u ? 0xC0000004u : 0xC000000Du;
            io_done((u32)a->r[1], status, 0);
            *r3 = XB_STATUS(status);
            return 1;
        }
        if ((u32)a->r[4] == 14u && f->h) {
            LARGE_INTEGER zero, now;
            zero.QuadPart = 0;
            AcquireSRWLockExclusive(&f->at);
            SetFilePointerEx(f->h, zero, &now, FILE_CURRENT);
            ReleaseSRWLockExclusive(&f->at);
            wr64(rec, (u64)now.QuadPart);
            io_done((u32)a->r[1], 0, 8);
            *r3 = 0;
            return 1;
        }
        if ((u32)a->r[4] == 6u && (u32)a->r[3] >= 8u) {
            /* Class 6, FILE_INTERNAL_INFORMATION { u64 index }: Too Human, 8312e80c under 82a6f498 <- 82774cf0, the save files' check after 239 (MAGNUS
             * mn19a). The host's file index, which names one file on its volume as the console's does; a directory is opened for it */
            HANDLE h = f->h;
            if (!h) h = port_create_file(f->path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
            if (h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h, &d)) xb_stop("file_info", "the host file index could not be read", (u32)GetLastError());
            if (h != f->h) CloseHandle(h);
            wr32(rec, d.nFileIndexHigh);
            wr32(rec + 4, d.nFileIndexLow);
            io_done((u32)a->r[1], 0, 8);
            *r3 = 0;
            return 1;
        }
        if ((u32)a->r[4] != 34u || !f->h || !GetFileInformationByHandle(f->h, &d)) xb_stop("file_info", "a file information class not written", (u32)a->r[4]);
        wr_filetime(rec, d.ftCreationTime);
        wr_filetime(rec + 8, d.ftLastAccessTime);
        wr_filetime(rec + 16, d.ftLastWriteTime);
        wr_filetime(rec + 24, d.ftLastWriteTime);
        wr32(rec + 32, d.nFileSizeHigh);
        wr32(rec + 36, d.nFileSizeLow);
        wr32(rec + 40, d.nFileSizeHigh);
        wr32(rec + 44, d.nFileSizeLow);
        wr32(rec + 48, FILE_ATTRIBUTE_NORMAL);
        wr32(rec + 52, 0);
        io_done((u32)a->r[1], 0, 0x38u);
        *r3 = 0;
        return 1;
    }
    case 239: {   /* NtQueryVolumeInformationFile(file, io status *, record *, room, class): first stop in Too Human 8312e81c under 82a6f498 <- 82774cf0, room 0x18,
                   * just after it created saveProfile:\savegame.txt (MAGNUS mn16a, A at vertical blank 2150): the free space before a save. Class 3,
                   * FILE_FS_SIZE_INFORMATION { u64 total units, u64 free units, u32 sectors a unit, u32 bytes a sector }, is the host volume's that holds
                   * the file, as the console gives its device's. Class 1 (MAGNUS mn17a, the same call on the next file, room 0x18),
                   * FILE_FS_VOLUME_INFORMATION { u64 created, u32 serial, u32 label length, u32 supports objects, char label[] }: the host volume's
                   * serial, the package folder's creation time, no label (the kit names no volumes). Another class stops */
        XbFile *f = file_of((u32)a->r[0]);
        u32 rec = (u32)a->r[2], cls = (u32)a->r[4];
        char root[MAX_PATH];
        DWORD per_unit = 0, per_sector = 0, free_units, units;
        ULARGE_INTEGER avail = {0}, total = {0}, free_all;
        static int told;
        if (cls == 5u) {
            *r3 = XB_STATUS(file_fs_attributes(f, (u32)a->r[1], rec, (u32)a->r[3]));
            return 1;
        }
        if (cls == 1u && (u32)a->r[3] >= 20u) {
            DWORD serial = 0;
            char dir[MAX_PATH], *cut;
            WIN32_FILE_ATTRIBUTE_DATA d = {0};
            strcpy(dir, f->path);
            if (!(port_file_attributes(dir) & FILE_ATTRIBUTE_DIRECTORY) && (cut = strrchr(dir, '\\')) != NULL) *cut = 0;   /* a file: its folder */
            if (!GetVolumePathNameA(f->path, root, sizeof root) || !GetVolumeInformationA(root, NULL, 0, &serial, NULL, NULL, NULL, 0)
                || !port_file_attributes_ex(dir, GetFileExInfoStandard, &d))
                xb_stop("volume_info", "the host volume could not be read", (u32)GetLastError());
            wr_filetime(rec, d.ftCreationTime);
            wr32(rec + 8, serial);
            wr32(rec + 12, 0);
            wr32(rec + 16, 0);
            if (told++ < 8) port_log("import krnl#239 NtQueryVolumeInformationFile %s: class 1, serial %08lx, no label\n", f->path, serial);
            io_done((u32)a->r[1], 0, 20u);
            *r3 = 0;
            return 1;
        }
        if (cls != 3u || (u32)a->r[3] < 0x18u) xb_stop("volume_info", "a volume information class not written", cls);
        if (!GetVolumePathNameA(f->path, root, sizeof root) || !GetDiskFreeSpaceA(root, &per_unit, &per_sector, &free_units, &units)
            || !GetDiskFreeSpaceExA(root, &avail, &total, &free_all))
            xb_stop("volume_info", "the host volume could not be read", (u32)GetLastError());
        wr64(rec, total.QuadPart / ((u64)per_unit * per_sector));       /* the Ex counts: the plain call stops at 2^32 units */
        wr64(rec + 8, avail.QuadPart / ((u64)per_unit * per_sector));   /* what this user may use, as the console answers */
        wr32(rec + 16, per_unit);
        wr32(rec + 20, per_sector);
        if (told++ < 8) port_log("import krnl#239 NtQueryVolumeInformationFile %s: class 3, %llu MB free of %llu MB (host volume %s)\n", f->path,
                                 avail.QuadPart >> 20, total.QuadPart >> 20, root);
        io_done((u32)a->r[1], 0, 0x18u);
        *r3 = 0;
        return 1;
    }
    case 231: {   /* NtQueryFullAttributesFile(attributes, record *): first stop in Too Human, 82a6efd8 under 82768f38. The record of class 34 above, by path */
        char path[MAX_PATH];
        WIN32_FILE_ATTRIBUTE_DATA d = {0};
        BOOL there;
        u32 rec = (u32)a->r[1];
        host_path((u32)a->r[0], path, sizeof path);
        there = port_file_attributes_ex(path, GetFileExInfoStandard, &d);
        open_log("attributes", (u32)a->r[0], there);
        if (!there) {
            *r3 = XB_STATUS(0xC0000034u);                   /* STATUS_OBJECT_NAME_NOT_FOUND */
            return 1;
        }
        wr_filetime(rec, d.ftCreationTime);
        wr_filetime(rec + 8, d.ftLastAccessTime);
        wr_filetime(rec + 16, d.ftLastWriteTime);
        wr_filetime(rec + 24, d.ftLastWriteTime);
        wr32(rec + 32, d.nFileSizeHigh);
        wr32(rec + 36, d.nFileSizeLow);
        wr32(rec + 40, d.nFileSizeHigh);
        wr32(rec + 44, d.nFileSizeLow);
        wr32(rec + 48, d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL);   /* as the console's file systems give
                                                                                                                             * them, not the host's other bits */
        wr32(rec + 52, 0);
        *r3 = 0;
        return 1;
    }
    }
    return 0;
}
