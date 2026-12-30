/* Included by sat_bup.c to keep Dev private. Local devices are parked
 * while visiting another host. A malformed block cannot replace them. */
static Dev parked[2];
static int visiting, parked_cart;

static void discard(Dev *v)
{
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < v[i].n; j++) free(v[i].file[j].data);
}

void sat_net_backup_reset(void)
{
    if (!visiting) return;
    discard(g_dev);
    memcpy(g_dev, parked, sizeof parked);
    visiting = 0, g_cart = parked_cart;
}

void sat_net_backup_save(SaveStateOut *o)
{
    save_state_begin(o, "NETBUP", 1);
    save_state_put(o, &g_cart, 4);
    for (int i = 0; i < 2; i++) {
        Dev *d = &g_dev[i];
        if (!i || g_cart || port_option("memory-cartridge") > 0) load_all(d);
        save_state_put(o, &d->n, 4);
        for (int j = 0; j < d->n; j++) {
            File *f = &d->file[j];
            save_state_put(o, f->dir, DIR_SIZE);
            save_state_put(o, &f->size, 4);
            save_state_put(o, f->data, f->size);
        }
    }
    save_state_end(o);
}

int sat_net_backup_load(const SaveStateIn *in)
{
    u32 len;
    const u8 *p = save_state_find(in, "NETBUP", 1, &len);
    Dev v[2] = {0};
    if (!p || len < 12 || len > 600000) return 0;
    dev_defaults();
    u32 cart;
    memcpy(&cart, p, 4);
    if (cart > 1) return 0;
    p += 4, len -= 4;
    for (int i = 0; i < 2; i++) {
        Dev *d = v+i;
        u32 count;
        d->total = g_dev[i].total, d->block = g_dev[i].block, d->loaded = 1;
        memcpy(d->path, g_dev[i].path, sizeof d->path);
        if (len < 4) goto bad;
        memcpy(&count, p, 4);
        p += 4, len -= 4;
        if (count > MAX_FILES) goto bad;
        for (u32 j = 0; j < count; j++) {
            File *f = &d->file[d->n++];
            if (len < DIR_SIZE + 4) goto bad;
            memcpy(f->dir, p, DIR_SIZE);
            memcpy(&f->size, p+DIR_SIZE, 4);
            p += DIR_SIZE + 4, len -= DIR_SIZE + 4;
            if (f->size > len || f->size > d->total * d->block) goto bad;
            f->data = malloc(f->size ? f->size : 1);
            if (!f->data) goto bad;
            memcpy(f->data, p, f->size);
            p += f->size, len -= f->size;
        }
    }
    if (len) goto bad;
    if (!visiting) memcpy(parked, g_dev, sizeof parked), parked_cart = g_cart, visiting = 1;
    else discard(g_dev);
    memcpy(g_dev, v, sizeof v);
    g_cart = (int)cart;
    return 1;
bad:
    discard(v);
    return 0;
}
