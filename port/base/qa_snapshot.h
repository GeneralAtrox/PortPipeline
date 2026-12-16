/* QASNAP01. Little-endian directory, physical guest byte order for memory.
 * Nearest existing: save_state.h holds private, per-port replay and rewind data. */
#ifndef QA_SNAPSHOT_H
#define QA_SNAPSHOT_H
#include <stdint.h>
#include <stdio.h>

#define QA_SNAP_MAGIC "QASNAP01"
#define QA_SNAP_VERSION 1u
enum { QA_CON_DC = 1, QA_CON_GC, QA_CON_XBOX, QA_CON_X360, QA_CON_SAT };
enum { QA_SNAP_TIER_MACHINE = 1, QA_SNAP_TIER_GPUPACK = 2 };
enum { QA_SNAP_COMP_NONE, QA_SNAP_COMP_LZ4, QA_SNAP_COMP_XPRESS };
enum { QA_SNAP_BIG_ENDIAN_RAM = 1, QA_SNAP_PRISTINE_CODE = 2 };

#pragma pack(push, 1)
typedef struct QaSnapHeader {
    char magic[8];
    uint32_t version;
    uint16_t console_id, tier;
    uint32_t base_vblank, frame_span;
    uint64_t rtc_unix_sec;
    uint32_t chunk_count, flags;
    uint64_t total_bytes, reserved[2];
} QaSnapHeader;

typedef struct QaSnapChunk {
    char tag[8];
    uint32_t sub_version;
    uint16_t compression, region_id;
    uint64_t file_offset;
    uint32_t stored_bytes, raw_bytes;
} QaSnapChunk;
#pragma pack(pop)

#ifdef __cplusplus
extern "C" {
#endif
typedef struct QaSnapshot QaSnapshot;
/* Supply console_id, tier, base_vblank, frame_span, rtc_unix_sec, flags and
 * exact chunk_count. Payloads stream to a sibling temp file, uncompressed.
 * Begin returns a borrowed stream for an encoder (e.g. DCTA). The next
 * begin or finish closes that chunk. Finish and abort consume the writer. */
QaSnapshot *qa_snapshot_open(const char *path, QaSnapHeader header);
FILE *qa_snapshot_begin(QaSnapshot *writer, const char *tag, uint16_t region);
int qa_snapshot_add(QaSnapshot *writer, const char *tag, uint16_t region,
                    const void *bytes, uint32_t size);
int qa_snapshot_finish(QaSnapshot *writer);
void qa_snapshot_abort(QaSnapshot *writer);
#ifdef __cplusplus
}
#endif
#endif
