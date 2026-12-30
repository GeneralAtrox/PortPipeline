/* X24C01 uses D1 for SCL and sends a seven-bit address with R/W.
   Split-lane 24Cxx uses D8 for SCL and sends a device select first.
   The host samples on rising edges. Change the reply on falling edges. */
static int serial_save;
static struct {
    enum { EE_IDLE, EE_ADDRESS, EE_HIGH, EE_LOW, EE_WRITE, EE_READ } phase;
    unsigned pins, bits, data, offset, low, short_address;
} ee;

static unsigned serial_read(void)
{
    return ee.pins & ~ee.low;
}

static void serial_byte(void)
{
    if (ee.phase == EE_ADDRESS) {
        if (!split_serial) {
            ee.offset = ee.data >> 1;
            ee.phase = ee.data & 1 ? EE_READ : EE_WRITE;
        } else if ((ee.data & 0xf0) != 0xa0) {
            ee.phase = EE_IDLE;
        } else if (ee.data & 1) {
            ee.phase = EE_READ;
        } else {
            ee.offset = (ee.data >> 1) & 7;
            if (ee.offset) ee.short_address = 1;
            ee.phase = ee.short_address ? EE_LOW : EE_HIGH;
        }
    } else if (ee.phase == EE_HIGH || ee.phase == EE_LOW) {
        ee.offset = ((ee.offset << 8) | ee.data) & (count - 1);
        ee.phase = ee.phase == EE_HIGH ? EE_LOW : EE_WRITE;
    } else {
        if (ee.phase == EE_WRITE && save_ram[ee.offset] != ee.data) {
            SAVE_BYTE("genesis", "eeprom", ee.offset, save_ram[ee.offset], ee.data, m68k.pc);
            save_ram[ee.offset] = (u8)ee.data;
            dirty = 1;
        }
        ee.offset = (ee.offset + 1) & (ee.short_address ? 2047 : count - 1);
    }
}

static void serial_write(unsigned value)
{
    unsigned old = ee.pins, sda = value & 1;
    ee.pins = value & 255;
    if ((old & value & 2) && ((value ^ old) & 1)) {
        /* SDA falling/rising while SCL stays high: START (also repeated) / STOP. */
        /* A repeated START after just one pointer byte identifies
           the short-address part even when block select was zero. */
        if (!sda && ee.phase == EE_LOW) ee.short_address = 1;
        ee.phase = sda ? EE_IDLE : EE_ADDRESS;
        ee.bits = ee.data = ee.low = 0;
        return;
    }
    if (ee.phase == EE_IDLE || !((value ^ old) & 2)) return;
    if (value & 2) {
        if (ee.bits < 8) {
            ee.data = (ee.data << 1) | sda;
        } else if (ee.phase == EE_READ && sda) {
            ee.phase = EE_IDLE; /* Host NACK ends a sequential read. */
        }
        ee.bits++;
        return;
    }
    if (ee.bits == 9) {
        serial_byte();
        ee.bits = ee.data = 0;
    }
    if (ee.phase == EE_READ)
        ee.low = ee.bits < 8 && !(save_ram[ee.offset] & (128u >> ee.bits));
    else
        ee.low = ee.bits == 8 && (!split_serial || ee.phase != EE_ADDRESS ||
                                   (ee.data & 0xf0) == 0xa0); /* Device ACK. */
}
