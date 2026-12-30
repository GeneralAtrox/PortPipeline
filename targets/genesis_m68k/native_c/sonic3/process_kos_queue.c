/* Process_Kos_Queue: takes the first waiting file apart. The interrupt breaks off a long one and marks the place in the
 * original's own code, so such a call is always the original's (the kit undoes the piece). */
#include "s3_piece.h"

#define FILES_LEFT 0xFFFFFF0Eu
#define SAVED_REGISTERS 0xFFFFFF10u
#define SAVED_STATUS 0xFFFFFF38u
#define BOOKMARK 0xFFFFFF3Au
#define DESCRIPTOR 0xFFFFFF3Eu
#define QUEUE 0xFFFFFF40u
#define QUEUED_TARGET 0xFFFFFF44u

enum { STATUS_BITS = 0xA71F, LONG_SIGN = 31, IS_INTERRUPTED = 0x8000 };
enum { DESCRIPTOR_BITS = 16, ENTRY_SIZE = 8, QUEUE_SIZE = 32, SAVED_DATA_REGISTERS = 7, SAVED_ADDRESS_REGISTERS = 3 };
enum { LENGTH_MASK = 7, END_OF_FILE = 0, NEXT_SECTION = 1 };

static u32 next_byte(void)
{
    u32 value = gen_load(m68k.a[0], 1);
    m68k.a[0] += 1u;
    return value;
}

static void put_byte(u32 value)
{
    gen_store(m68k.a[1], 1, value);
    m68k.a[1] += 1u;
}

static void read_descriptor(void)
{
    u32 low = next_byte();
    set_word(m68k.d[5], next_byte() << 8 | low);
    gen_store(DESCRIPTOR, 2, m68k.d[5]);
    m68k.d[4] = DESCRIPTOR_BITS - 1u;
    gen_native_charge(40u);
}

static void count_descriptor_bit(void)
{
    if (m68k.d[4]) {
        m68k.d[4] -= 1u;
        gen_native_charge(18u);
    } else {
        read_descriptor();
        gen_native_charge(22u);
    }
}

static u32 shift_descriptor(void)
{
    u32 bits = m68k.d[5] & 0xFFFFu;
    set_word(m68k.d[5], bits >> 1);
    return bits & 1u;
}

static u32 next_length_bit(void)
{
    u32 bit = shift_descriptor();
    count_descriptor_bit();
    gen_native_charge(8u);
    return bit;
}

static u32 next_flag(void)
{
    u32 flag = shift_descriptor();
    u32 codes = (flag ? X | C : 0u) | (m68k.d[5] & 0xFFFFu ? 0u : Z);
    set_word(m68k.d[6], (m68k.sr & ~CODES) | codes);
    count_descriptor_bit();
    gen_native_charge(18u);
    return flag;
}

static void copy(u32 distance, u32 length)
{
    gen_native_charge(14u + 32u * length);
    for (; length; --length) put_byte(gen_load(m68k.a[1] + distance, 1));
}

static void copy_near(void)
{
    u32 length = next_length_bit() << 1;
    length |= next_length_bit();
    gen_native_charge(26u);
    copy(0xFFFFFF00u | next_byte(), length + 2u);
}

static u32 copies_far(void)
{
    u32 low = next_byte();
    u32 high = next_byte();
    u32 length = high & LENGTH_MASK;
    u32 distance = 0xFFFF0000u | (0xE000u | (high << 5 & 0x1F00u)) | low;
    gen_native_charge(52u);
    if (!branches(0u, length == 0u, 8u)) {
        gen_native_charge(8u);
        copy(distance, length + 2u);
        return 1u;
    }
    length = next_byte();
    gen_native_charge(8u);
    if (branches(0u, length == END_OF_FILE, 8u)) {
        set_byte(m68k.d[0], low);
        set_word(m68k.d[1], 0u);
        m68k.d[2] = distance;
        m68k.d[3] = 0u;
        return 0u;
    }
    gen_native_charge(8u);
    if (!branches(0u, length == NEXT_SECTION, 12u)) {
        gen_native_charge(14u);
        copy(distance, length + 1u);
    }
    return 1u;
}

static void decompress(void)
{
    u32 has_more = 1u;
    read_descriptor();
    while (has_more) {
        if (!branches(0u, !next_flag(), 8u)) {
            put_byte(next_byte());
            gen_native_charge(22u);
            continue;
        }
        gen_native_charge(4u);
        if (branches(0u, next_flag(), 8u)) has_more = copies_far();
        else copy_near();
    }
}

static u32 remove_first_file(void)
{
    u32 place;
    for (place = QUEUE; place != QUEUE + QUEUE_SIZE - ENTRY_SIZE; place += 4u)
        gen_store(place, 4, gen_load(place + ENTRY_SIZE, 4));
    m68k.a[0] = place;
    m68k.a[1] = place + ENTRY_SIZE;
    gen_native_charge(134u);
    return gen_load(place - 4u, 4);
}

static void resume_interrupted_file(void)
{
    u32 number;
    for (number = 0u; number < SAVED_DATA_REGISTERS; ++number)
        m68k.d[number] = gen_load(SAVED_REGISTERS + 4u * number, 4);
    for (number = 0u; number < SAVED_ADDRESS_REGISTERS; ++number)
        m68k.a[number] = gen_load(SAVED_REGISTERS + 4u * (SAVED_DATA_REGISTERS + number), 4);
    push_long(gen_load(BOOKMARK, 4));
    m68k.a[7] -= 2u;
    gen_store(m68k.a[7], 2, gen_load(SAVED_STATUS, 2));
    m68k.a[7] += 6u;
    m68k.pc = gen_load(BOOKMARK, 4);
    m68k.sr = (u16)(gen_load(SAVED_STATUS, 2) & STATUS_BITS);
    gen_native_charge(190u);
}

void Process_Kos_Queue(void)
{
    u32 files = gen_load(FILES_LEFT, 2);
    u32 codes = Z;
    if (files == 0u) {
        m68k.sr = (u16)((m68k.sr & ~CODES_BUT_X) | Z);
        gen_native_charge(38u);
        return;
    }
    if (files & IS_INTERRUPTED) {
        resume_interrupted_file();
        return;
    }
    m68k.a[0] = gen_load(QUEUE, 4);
    m68k.a[1] = gen_load(QUEUED_TARGET, 4);
    m68k.a[2] = DESCRIPTOR;
    gen_native_charge(190u);
    decompress();
    gen_store(QUEUE, 4, m68k.a[0]);
    gen_store(QUEUED_TARGET, 4, m68k.a[1]);
    /* Read again: a file may have been unpacked over the count itself. */
    files = gen_load(FILES_LEFT, 2) & ~IS_INTERRUPTED;
    gen_store(FILES_LEFT, 2, files - 1u);
    if (files != 1u) {
        u32 last = remove_first_file();
        codes = last >> LONG_SIGN ? N : 0u;
        if (last == 0u) codes = Z;
        if (files == 0u) codes |= X;
    }
    m68k.sr = (u16)((m68k.sr & ~CODES) | codes);
}
