static int listener_import(const XbImp *imp, const TcArgs *a, u64 *r3)
{
    const u32 listener = 0x7f001f40u, datagram = listener + 1;
    static u16 port;
    if (imp->ord == 26) {  /* inet_addr, network byte order on big-endian PowerPC */
        u32 p = (u32)a->r[0], ip = 0;
        *r3 = XB_STATUS(0xffffffffu);
        for (unsigned i = 0; i < 4; ++i) {
            unsigned n = 0, digits = 0;
            while (rd8(p) >= '0' && rd8(p) <= '9') {
                n = n * 10 + rd8(p++) - '0';
                if (++digits > 3 || n > 255) return 1;
            }
            if (!digits || rd8(p++) != (i == 3 ? 0 : '.')) return 1;
            ip = (ip << 8) | n;
        }
        *r3 = ip;
        return 1;
    }
    /* RakPeer probes a local UDP port, then creates the single offline peer.
     * No traffic is sent or received outside this process. */
    if (imp->ord == 3 && a->r[1] == 2 && a->r[2] == 2 &&
        ((xb_caller(2) == 0x8216dca8u && !a->r[3]) || (xb_caller(2) == 0x8216de88u && a->r[3] == 0xfe))) {
        *r3 = datagram;
        return 1;
    }
    if ((u32)a->r[1] == datagram) {
        switch (imp->ord) {
        case 11:
            port = rd16((u32)a->r[2] + 2);
            *r3 = 0;
            return 1;
        case 9: {
            u32 addr = (u32)a->r[2];
            wr32(addr, 0x20000u | port);
            wr32(addr + 4, 0x7f000001u);
            wr64(addr + 8, 0);
            wr32((u32)a->r[3], 16);
            *r3 = 0;
            return 1;
        }
        case 4: case 5: case 6: case 7:
            *r3 = 0;
            return 1;
        case 20:
            /* A host sleep would keep the serial turn while the guest retries. */
            xb_wait_enter();
            guest_wait(NULL, 0, NULL, FALSE, 1);
            xb_wait_leave();
            s_nonet_error = 10035;
            *r3 = XB_STATUS(0xffffffffu);
            return 1;
        case 24:
            *r3 = (u32)a->r[3];
            return 1;
        }
    }
    /* Renegade Ops constructs its command registry only after a nonblocking
     * listener is created. It never has a peer. No host socket is opened. */
    if (imp->ord == 3 && xb_caller(2) == XB_COMMAND_LISTENER &&
        a->r[1] == 2 && a->r[2] == 1 && a->r[3] == 6) {
        *r3 = listener;
        return 1;
    }
    if ((u32)a->r[1] == listener) {
        switch (imp->ord) {
        case 4: case 5: case 6: case 7: case 11: case 13:
            *r3 = 0;
            return 1;
        case 14:   /* accept */
            s_nonet_error = 10035;   /* WSAEWOULDBLOCK */
            *r3 = XB_STATUS(0xffffffffu);
            return 1;
        }
    }
    if (imp->ord == 15 && a->r[2] && !a->r[3] && !a->r[4]) {
        u32 set = (u32)a->r[2];
        if (xb_mem_readable(set, 8) && rd32(set) == 1 && rd32(set + 4) == listener) {
            wr32(set, 0);
            *r3 = 0;
            return 1;
        }
    }
    if (imp->ord == 34 && (u32)a->r[0] == listener) {
        u32 set = (u32)a->r[1];
        *r3 = rd32(set) == 1 && rd32(set + 4) == listener;
        return 1;
    }
    return 0;
}
