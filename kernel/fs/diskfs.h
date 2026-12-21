#ifndef DISKFS_H
#define DISKFS_H

/* DiskFS v3, little-endian, 512-byte sectors, END_LBA exclusive. BASE_LBA
 * holds magic, version, max_files and data_max (4 x u32) followed by zeros.
 * BASE_LBA+id (1..MAX_FILES, parent 0 = implicit root) holds DISKFS_ENTRY,
 * then 128 absolute u16 data LBAs in file order. All unused bytes are zero.
 * Data sectors follow the indices. The allocation bitmap is memory-only.
 * Name, path and text buffer limits include the in-memory trailing NUL. */
#define DISKFS_BASE_LBA 4096
#define DISKFS_END_LBA 16384
#define DISKFS_MAGIC 0x44534631
#define DISKFS_VERSION 3
#define DISKFS_MAX_FILES 128
#define DISKFS_NAME_MAX 24
#define DISKFS_PATH_MAX 128
#define DISKFS_DATA_MAX 65537

#define DISKFS_FLAG_BINARY 1
#define DISKFS_FLAG_MANAGED 2

#define DISKFS_ERROR_NONE 0
#define DISKFS_ERROR_NOT_MOUNTED 1
#define DISKFS_ERROR_BAD_NAME 2
#define DISKFS_ERROR_NO_SPACE 3
#define DISKFS_ERROR_DATA_WRITE 4
#define DISKFS_ERROR_SUPER_WRITE 5
#define DISKFS_ERROR_DATA_READ 6
#define DISKFS_ERROR_INVALID_SUPER 7
#define DISKFS_ERROR_NOT_FOUND 8
#define DISKFS_ERROR_TOO_LARGE 9
#define DISKFS_ERROR_EXISTS 10
#define DISKFS_ERROR_NOT_DIR 11
#define DISKFS_ERROR_IS_DIR 12
#define DISKFS_ERROR_NOT_EMPTY 13
#define DISKFS_ERROR_BUSY 14
#define DISKFS_ERROR_BINARY 15

typedef struct
{
    char name[DISKFS_NAME_MAX];
    unsigned int size;
    unsigned char used;
    unsigned char directory;
    unsigned char parent;
    unsigned char flags;
} DISKFS_ENTRY;

void diskfs_init(void);
int diskfs_format(void);
int diskfs_mount(void);
int diskfs_mkdir(char* path);
int diskfs_chdir(char* path);
char* diskfs_cwd(void);
/* Write a canonical absolute path to out[DISKFS_PATH_MAX]. The leaf may be new. */
int diskfs_resolve_path(char* path,char* out);
int diskfs_write(char* path,char* data);
int diskfs_append(char* path,char* data);
/* Text operations reject binary files, except for a capacity=1 existence probe. */
int diskfs_read(char* path,char* out,unsigned int capacity);
/* Raw I/O does not use terminators. Read returns the entire length or -1;
 * write accepts up to DATA_MAX-1 bytes and returns 1 on success, 0 on error.
 * ELF magic or an embedded NUL marks a byte write as binary. */
int diskfs_read_bytes(char* path,void* out,unsigned int capacity);
int diskfs_write_bytes(char* path,const void* data,unsigned int size);
unsigned int diskfs_free_bytes(void);
int diskfs_delete(char* path);
DISKFS_ENTRY* diskfs_get(unsigned int index);
unsigned int diskfs_count(void);
unsigned int diskfs_mounted(void);
unsigned int diskfs_last_error(void);

#endif
