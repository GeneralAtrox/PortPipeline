/* An unlisted leaf can be an empty callback. Decode the original
 * image, after ruling out real dispatch/overlay entries. */
#pragma once
static inline int dc_is_rts_nop(const u8 *image, u32 size, u32 off)
{
    return image && !(off & 1u) && size >= 4u && off <= size - 4u &&
           image[off] == 11 && !image[off+1] && image[off+2] == 9 && !image[off+3];
}
static inline int dc_empty_call(u32 target)
{
#ifdef PORT_DC_SH4_IDIOMS
    u32 size;
    const u8 *image = port_boot_image(&size);
    return dc_is_rts_nop(image, size, guest_fold(target) - PORT_IMAGE_BASE);
#else
    (void)target;
    return 0;
#endif
}
