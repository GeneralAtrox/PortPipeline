/* Private build-time identities only. All payload bytes come from local media. */
#ifndef W32_SETUP_H
#define W32_SETUP_H
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include "w32_loader.h"
#include "console.h"
#include "region_guard.h"

typedef struct {
    const char *path;
    uint64_t length;
    const char *sha;
} PcFile;
typedef struct {
    unsigned file,base,size;
    const char *mapped;
} PcPlan;
typedef struct {
    const char *game,*edition,*revision,*key,*tail,*label;
    PcFile iso,optical; /* path is the reviewed directory prefix */
    const char *manifest,*directory,*image;
    unsigned version,length,modules,count;
    const PcPlan *plan;
    const PcFile *files;
} PcProfile;
extern const PcProfile pc_profile;
extern const char pc_version[];
typedef struct { char image[MAX_PATH],media[MAX_PATH],disc[MAX_PATH],save[MAX_PATH]; const char *label; } PcPlay;
int pc_play(PcPlay *play);
int pc_install(const char *source,const char *work,const char *assets);
int pc_verify(const char *root);
int pc_path(char *dst,const char *path);
int pc_join(char *dst,const char *dir,const char *path);
int pc_separate(const char *a,const char *b);
int pc_plain(const char *path);
int pc_hash(const char *path,const PcFile *file);
int pc_inventory(const char *root);
int pc_copy(const char *path,const char *dst,const PcFile *file,uint64_t offset,int iso);
int pc_extract(const char *path,const PcFile *iso,const char *dst,int disc);
int pc_stage(const char *path,const char *dst,int disc);
void pc_remove(const char *root);
int pc_bundle(const char *root);
#endif
