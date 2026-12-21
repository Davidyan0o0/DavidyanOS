#include "kernel/fs/diskfs.h"

#include "drivers/storage/ata.h"
#include "kernel/lib/string.h"

#define DATA_LBA (DISKFS_BASE_LBA+1+DISKFS_MAX_FILES)
#define DATA_BLOCKS (DISKFS_END_LBA-DATA_LBA)
#define FILE_BLOCKS ((DISKFS_DATA_MAX-1)/ATA_SECTOR_SIZE)

typedef struct
{
    unsigned int magic;
    unsigned int version;
    unsigned int max_files;
    unsigned int data_max;
    unsigned char reserved[ATA_SECTOR_SIZE-16];
} DISKFS_SUPER;

typedef struct
{
    DISKFS_ENTRY entry;
    unsigned short blocks[FILE_BLOCKS];
    unsigned char reserved[ATA_SECTOR_SIZE-sizeof(DISKFS_ENTRY)-2*FILE_BLOCKS];
} DISKFS_INDEX;

_Static_assert(sizeof(DISKFS_SUPER)==ATA_SECTOR_SIZE,"DiskFS superblock size");
_Static_assert(sizeof(DISKFS_ENTRY)==32 && DISKFS_MAX_FILES<=255,"DiskFS entry layout");
_Static_assert(sizeof(DISKFS_INDEX)==ATA_SECTOR_SIZE,"DiskFS index size");
_Static_assert(DATA_BLOCKS>0 && DISKFS_END_LBA<=65536,"Invalid DiskFS extent");
_Static_assert((DISKFS_DATA_MAX-1)%ATA_SECTOR_SIZE==0,"Partial data sector");

/* Slot zero is the in-memory root, never part of the disk table. */
static DISKFS_ENTRY entries[DISKFS_MAX_FILES+1];
static unsigned short blocks[DISKFS_MAX_FILES+1][FILE_BLOCKS];
static unsigned char allocated[(DATA_BLOCKS+7)/8];
static unsigned int free_blocks;
static unsigned int mounted;
static unsigned int last_error;
static unsigned int cwd;
static char cwd_path[DISKFS_PATH_MAX];

static int fail(unsigned int error)
{
    last_error = error;
    return 0;
}

static unsigned int bounded_length(const char* text,unsigned int limit)
{
    unsigned int length = 0;
    while(length<limit && text[length]) length++;
    return length;
}

static int all_zero(unsigned char* bytes,unsigned int size)
{
    unsigned int i;
    for(i=0;i<size;i++)
    {
        if(bytes[i]) return 0;
    }
    return 1;
}

static int find_child(unsigned int parent,char* name)
{
    unsigned int id;
    for(id=1;id<=DISKFS_MAX_FILES;id++)
    {
        DISKFS_ENTRY* entry = &entries[id];
        if(entry->used && entry->parent==parent && !strcmp(entry->name,name)) return id;
    }
    return -1;
}

/* Walk backwards through validated names. Each ancestor consumes at least
 * two bytes, so the path limit also bounds the walk on a cyclic disk. */
static int absolute_path(unsigned int parent,char* name,char* out)
{
    char path[DISKFS_PATH_MAX];
    unsigned int pos = DISKFS_PATH_MAX-1;
    path[pos] = 0;
    for(;;)
    {
        unsigned int length = strlen(name);
        if(length)
        {
            if(length>=pos) return 0;
            pos -= length;
            memcpy(path+pos,name,length);
            path[--pos] = '/';
        }
        if(!parent) break;
        if(parent>DISKFS_MAX_FILES || !entries[parent].directory) return 0;
        name = entries[parent].name;
        parent = entries[parent].parent;
    }
    if(pos==DISKFS_PATH_MAX-1) path[--pos] = '/';
    if(out) memcpy(out,path+pos,DISKFS_PATH_MAX-pos);
    return 1;
}

static unsigned int block_count(unsigned int size)
{
    return (size+ATA_SECTOR_SIZE-1)/ATA_SECTOR_SIZE;
}

static int in_use(unsigned int lba)
{
    unsigned int bit = lba-DATA_LBA;
    return allocated[bit/8] & (1u<<(bit%8));
}

static void mark_block(unsigned int lba,int used)
{
    unsigned int bit = lba-DATA_LBA;
    if(used)
    {
        allocated[bit/8] |= 1u<<(bit%8);
        free_blocks--;
    }
    else
    {
        allocated[bit/8] &= ~(1u<<(bit%8));
        free_blocks++;
    }
}

unsigned int diskfs_free_bytes(void)
{
    return mounted ? free_blocks*ATA_SECTOR_SIZE : 0;
}

/* Rebuild the bitmap from the indices. A block may occur exactly once,
 * even within a single file. Never use an unchecked LBA as a bit index. */
static int load_index(unsigned int id,DISKFS_INDEX* index)
{
    DISKFS_ENTRY* entry = &index->entry;
    unsigned int i,count;
    if(!entry->used) return all_zero((unsigned char*)index,sizeof(*index));
    if(entry->used!=1 || entry->directory>1 || entry->size>=DISKFS_DATA_MAX ||
       (entry->directory && (entry->size || entry->flags)) ||
       (entry->flags && entry->flags!=DISKFS_FLAG_BINARY &&
        entry->flags!=(DISKFS_FLAG_BINARY|DISKFS_FLAG_MANAGED)) ||
       !all_zero(index->reserved,sizeof(index->reserved))) return 0;

    count = block_count(entry->size);
    for(i=0;i<count;i++)
    {
        unsigned int lba = index->blocks[i];
        if(lba<DATA_LBA || lba>=DISKFS_END_LBA || in_use(lba)) return 0;
        mark_block(lba,1);
    }
    for(;i<FILE_BLOCKS;i++) if(index->blocks[i]) return 0;
    entries[id] = *entry;
    memcpy(blocks[id],index->blocks,sizeof(index->blocks));
    return 1;
}

static int valid_paths(void)
{
    unsigned int id,i,length;
    for(id=1;id<=DISKFS_MAX_FILES;id++)
    {
        DISKFS_ENTRY* entry = &entries[id];
        if(!entry->used) continue;
        length = bounded_length(entry->name,DISKFS_NAME_MAX);
        if(!length || length==DISKFS_NAME_MAX || !strcmp(entry->name,".") ||
           !strcmp(entry->name,"..")) return 0;
        for(i=0;i<length;i++)
        {
            if(entry->name[i]=='/') return 0;
        }
        if(!all_zero((unsigned char*)entry->name+length,DISKFS_NAME_MAX-length)) return 0;
    }
    /* Only traverse links and compare siblings after checking every string. */
    for(id=1;id<=DISKFS_MAX_FILES;id++)
    {
        DISKFS_ENTRY* entry = &entries[id];
        if(!entry->used) continue;
        if(find_child(entry->parent,entry->name)!=(int)id ||
           !absolute_path(entry->parent,entry->name,0)) return 0;
        if(entry->flags & DISKFS_FLAG_MANAGED)
        {
            DISKFS_ENTRY* dir = &entries[entry->parent];
            length = strlen(entry->name);
            if(dir->parent || strcmp(dir->name,"bin") || length<=4 ||
               strcmp(entry->name+length-4,".elf")) return 0;
        }
    }
    return 1;
}

static void reset_mount(void)
{
    mounted = 0;
    last_error = DISKFS_ERROR_NONE;
    cwd = 0;
    cwd_path[0] = '/';
    cwd_path[1] = 0;
    memset(entries,0,sizeof(entries));
    entries[0].directory = 1;
    memset(allocated,0,sizeof(allocated));
    free_blocks = DATA_BLOCKS;
}

static int write_metadata(unsigned int lba,unsigned char* sector)
{
    if(ata_write_sector(lba,sector)) return 1;
    /* The cached entry may no longer agree with the disk. */
    mounted = 0;
    return fail(DISKFS_ERROR_SUPER_WRITE);
}

void diskfs_init(void)
{
    /* A read failure or unknown disk is never permission to format it. */
    diskfs_mount();
}

int diskfs_mount(void)
{
    DISKFS_SUPER super;
    DISKFS_INDEX index;
    unsigned int id;

    reset_mount();
    if(!ata_read_sector(DISKFS_BASE_LBA,(unsigned char*)&super))
        return fail(DISKFS_ERROR_DATA_READ);
    if(super.magic!=DISKFS_MAGIC || super.version!=DISKFS_VERSION ||
       super.max_files!=DISKFS_MAX_FILES || super.data_max!=DISKFS_DATA_MAX ||
       !all_zero(super.reserved,sizeof(super.reserved))) return fail(DISKFS_ERROR_INVALID_SUPER);
    for(id=1;id<=DISKFS_MAX_FILES;id++)
    {
        if(!ata_read_sector(DISKFS_BASE_LBA+id,(unsigned char*)&index))
            return fail(DISKFS_ERROR_DATA_READ);
        if(!load_index(id,&index)) return fail(DISKFS_ERROR_INVALID_SUPER);
    }
    if(!valid_paths()) return fail(DISKFS_ERROR_INVALID_SUPER);
    mounted = 1;
    return 1;
}

int diskfs_format(void)
{
    DISKFS_SUPER super;
    unsigned int id;

    reset_mount();
    /* Invalidate first. This is a quick format: only live entries expose data. */
    memset(&super,0,sizeof(super));
    super.magic = DISKFS_MAGIC;
    if(!write_metadata(DISKFS_BASE_LBA,(unsigned char*)&super)) return 0;
    super.magic = 0;
    for(id=1;id<=DISKFS_MAX_FILES;id++)
    {
        if(!write_metadata(DISKFS_BASE_LBA+id,(unsigned char*)&super)) return 0;
    }
    super.magic = DISKFS_MAGIC;
    super.version = DISKFS_VERSION;
    super.max_files = DISKFS_MAX_FILES;
    super.data_max = DISKFS_DATA_MAX;
    mounted = write_metadata(DISKFS_BASE_LBA,(unsigned char*)&super);
    return mounted;
}

typedef struct
{
    int id; /* -1 for a new leaf, 0 for root */
    unsigned int parent;
    char name[DISKFS_NAME_MAX];
    char absolute[DISKFS_PATH_MAX];
} DISKFS_PATH;

enum { MUST_EXIST, CREATE_FILE, CREATE_DIR };

static int lookup(char* path,DISKFS_PATH* result,int mode)
{
    unsigned int dir,length;
    int slash;

    if(!mounted) return fail(DISKFS_ERROR_NOT_MOUNTED);
    last_error = DISKFS_ERROR_NONE;
    if(!path || !path[0] || bounded_length(path,DISKFS_PATH_MAX)==DISKFS_PATH_MAX)
        return fail(DISKFS_ERROR_BAD_NAME);

    dir = path[0]=='/' ? 0 : cwd;
    while(*path=='/') path++;
    for(;;)
    {
        if(!*path)
        {
            /* Root, or a path ending in . or .., has no deletable leaf. */
            result->name[0] = 0;
            result->id = dir;
            break;
        }
        length = 0;
        while(*path && *path!='/')
        {
            if(length==DISKFS_NAME_MAX-1) return fail(DISKFS_ERROR_BAD_NAME);
            result->name[length++] = *path++;
        }
        result->name[length] = 0;
        slash = *path=='/';
        while(*path=='/') path++;
        if(!strcmp(result->name,".")) continue;
        if(!strcmp(result->name,".."))
        {
            dir = entries[dir].parent;
            continue;
        }

        result->id = find_child(dir,result->name);
        if(result->id<0)
        {
            if(*path || mode==MUST_EXIST || (slash && mode!=CREATE_DIR))
                return fail(DISKFS_ERROR_NOT_FOUND);
        }
        else if(slash && !entries[result->id].directory) return fail(DISKFS_ERROR_NOT_DIR);
        if(!*path) break;
        dir = result->id;
    }
    result->parent = dir;
    if(!absolute_path(dir,result->name,result->absolute)) return fail(DISKFS_ERROR_BAD_NAME);
    return 1;
}

int diskfs_resolve_path(char* path,char* out)
{
    DISKFS_PATH target;
    if(!lookup(path,&target,CREATE_FILE)) return 0;
    memcpy(out,target.absolute,strlen(target.absolute)+1);
    return 1;
}

int diskfs_chdir(char* path)
{
    DISKFS_PATH target;
    if(!lookup(path,&target,MUST_EXIST)) return 0;
    if(!entries[target.id].directory) return fail(DISKFS_ERROR_NOT_DIR);
    cwd = target.id;
    memcpy(cwd_path,target.absolute,strlen(target.absolute)+1);
    return 1;
}

char* diskfs_cwd(void)
{
    return cwd_path;
}

static int new_entry(DISKFS_PATH* target,DISKFS_ENTRY* entry)
{
    unsigned int id;
    for(id=1;id<=DISKFS_MAX_FILES;id++)
    {
        if(entries[id].used) continue;
        target->id = id;
        memset(entry,0,sizeof(*entry));
        entry->used = 1;
        entry->parent = target->parent;
        memcpy(entry->name,target->name,strlen(target->name)+1);
        return 1;
    }
    return fail(DISKFS_ERROR_NO_SPACE);
}

/* The only commit point for a single file is its index sector. Do not free
 * the old version or publish the new one in memory before the switch. */
static int commit_entry(unsigned int id,DISKFS_INDEX* index)
{
    unsigned int i;
    if(!write_metadata(DISKFS_BASE_LBA+id,(unsigned char*)index)) return 0;
    for(i=0;i<block_count(entries[id].size);i++) mark_block(blocks[id][i],0);
    for(i=0;i<block_count(index->entry.size);i++) mark_block(index->blocks[i],1);
    entries[id] = index->entry;
    memcpy(blocks[id],index->blocks,sizeof(index->blocks));
    return 1;
}

int diskfs_mkdir(char* path)
{
    DISKFS_PATH target;
    DISKFS_INDEX index = {0};
    if(!lookup(path,&target,CREATE_DIR)) return 0;
    if(target.id>=0) return fail(DISKFS_ERROR_EXISTS);
    if(!new_entry(&target,&index.entry)) return 0;
    index.entry.directory = 1;
    return commit_entry(target.id,&index);
}

static unsigned int sector_bytes(unsigned int remaining)
{
    return remaining<ATA_SECTOR_SIZE ? remaining : ATA_SECTOR_SIZE;
}

enum { WRITE_TEXT, APPEND_TEXT, WRITE_BYTES };

static int elf_magic(const unsigned char* data)
{
    return data[0]==0x7f && data[1]=='E' && data[2]=='L' && data[3]=='F';
}

static int save_file(char* path,const void* buffer,unsigned int size,int mode)
{
    DISKFS_PATH target;
    DISKFS_INDEX index = {0};
    DISKFS_ENTRY* entry = &index.entry;
    const unsigned char* data = buffer;
    unsigned char sector[ATA_SECTOR_SIZE];
    unsigned int prefix,offset,i,lba;

    if(!lookup(path,&target,CREATE_FILE)) return 0;
    if(target.id<0)
    {
        if(!new_entry(&target,entry)) return 0;
    }
    else
    {
        *entry = entries[target.id];
        if(entry->directory) return fail(DISKFS_ERROR_IS_DIR);
    }
    prefix = mode==APPEND_TEXT ? entry->size : 0;
    if(!data && (mode!=WRITE_BYTES || size)) return fail(DISKFS_ERROR_DATA_WRITE);
    if(mode!=WRITE_BYTES)
    {
        if((entry->flags & DISKFS_FLAG_BINARY) || elf_magic(data)) return fail(DISKFS_ERROR_BINARY);
        size = prefix+bounded_length(buffer,DISKFS_DATA_MAX-prefix);
    }
    if(size>=DISKFS_DATA_MAX) return fail(DISKFS_ERROR_TOO_LARGE);
    if(block_count(size)>free_blocks) return fail(DISKFS_ERROR_NO_SPACE);
    /* Byte writes from user programs may still be ordinary text. Replacing
     * a build-managed file explicitly also relinquishes build ownership. */
    if(mode==WRITE_BYTES)
        entry->flags = ((size>=4 && elf_magic(data)) || bounded_length(buffer,size)<size)
                       ? DISKFS_FLAG_BINARY : 0;

    /* Walk free blocks once, without reserving them in the live bitmap.
     * A failed read or write leaves only unreferenced data behind. */
    lba = DATA_LBA;
    for(i=0,offset=0;offset<size;i++,offset+=ATA_SECTOR_SIZE)
    {
        unsigned int keep = offset<prefix ? sector_bytes(prefix-offset) : 0;
        unsigned int bytes = sector_bytes(size-offset);
        while(lba<DISKFS_END_LBA && in_use(lba)) lba++;
        if(lba==DISKFS_END_LBA) return fail(DISKFS_ERROR_NO_SPACE);
        if(keep && !ata_read_sector(blocks[target.id][i],sector))
            return fail(DISKFS_ERROR_DATA_READ);
        memcpy(sector+keep,(void*)data,bytes-keep);
        data += bytes-keep;
        memset(sector+bytes,0,ATA_SECTOR_SIZE-bytes);
        if(!ata_write_sector(lba,sector)) return fail(DISKFS_ERROR_DATA_WRITE);
        index.blocks[i] = lba++;
    }
    entry->size = size;
    return commit_entry(target.id,&index);
}

int diskfs_write(char* path,char* data)
{
    return save_file(path,data,0,WRITE_TEXT);
}

int diskfs_append(char* path,char* data)
{
    return save_file(path,data,0,APPEND_TEXT);
}

int diskfs_write_bytes(char* path,const void* data,unsigned int size)
{
    return save_file(path,data,size,WRITE_BYTES);
}

/* With byte_count, return an exact raw read; without it, serve the existing
 * bounded, NUL-terminated text API, including its one-byte existence probe. */
static int read_file(char* path,void* buffer,unsigned int capacity,unsigned int* byte_count)
{
    DISKFS_PATH target;
    DISKFS_ENTRY* entry;
    unsigned char* out = buffer;
    unsigned char sector[ATA_SECTOR_SIZE];
    unsigned int size,offset;

    if(!lookup(path,&target,MUST_EXIST)) return 0;
    entry = &entries[target.id];
    if(entry->directory) return fail(DISKFS_ERROR_IS_DIR);
    size = entry->size;
    if(byte_count)
    {
        if(size>capacity || (size && !out)) return fail(DISKFS_ERROR_TOO_LARGE);
    }
    else
    {
        if(!capacity || !out) return fail(DISKFS_ERROR_TOO_LARGE);
        out[0] = 0;
        if(capacity==1) return 1;
        if(entry->flags & DISKFS_FLAG_BINARY) return fail(DISKFS_ERROR_BINARY);
        if(size>=capacity) size = capacity-1;
    }
    for(offset=0;offset<size;offset+=ATA_SECTOR_SIZE)
    {
        if(!ata_read_sector(blocks[target.id][offset/ATA_SECTOR_SIZE],sector))
        {
            if(!byte_count) out[0] = 0;
            return fail(DISKFS_ERROR_DATA_READ);
        }
        memcpy(out+offset,sector,sector_bytes(size-offset));
    }
    if(byte_count) *byte_count = size;
    else out[size] = 0;
    return 1;
}

int diskfs_read(char* path,char* out,unsigned int capacity)
{
    return read_file(path,out,capacity,0);
}

int diskfs_read_bytes(char* path,void* out,unsigned int capacity)
{
    unsigned int size;
    if(!read_file(path,out,capacity,&size)) return -1;
    return size;
}

int diskfs_delete(char* path)
{
    DISKFS_PATH target;
    DISKFS_INDEX empty = {0};
    unsigned int i;

    if(!lookup(path,&target,MUST_EXIST)) return 0;
    if(!target.name[0] || target.id==(int)cwd) return fail(DISKFS_ERROR_BUSY);
    for(i=1;i<=DISKFS_MAX_FILES;i++)
    {
        if(entries[i].used && entries[i].parent==target.id) return fail(DISKFS_ERROR_NOT_EMPTY);
    }
    return commit_entry(target.id,&empty);
}

DISKFS_ENTRY* diskfs_get(unsigned int index)
{
    unsigned int i;
    unsigned int seen = 0;

    if(!mounted) return 0;
    for(i=1;i<=DISKFS_MAX_FILES;i++)
    {
        if(entries[i].used && entries[i].parent==cwd)
        {
            if(seen==index) return &entries[i];
            seen++;
        }
    }
    return 0;
}

unsigned int diskfs_count(void)
{
    unsigned int i;
    unsigned int count = 0;

    if(!mounted) return 0;
    for(i=1;i<=DISKFS_MAX_FILES;i++)
    {
        if(entries[i].used && entries[i].parent==cwd) count++;
    }
    return count;
}

unsigned int diskfs_mounted(void)
{
    return mounted;
}

unsigned int diskfs_last_error(void)
{
    return last_error;
}
