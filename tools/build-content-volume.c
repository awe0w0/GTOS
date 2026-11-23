#define _POSIX_C_SOURCE 200809L

#include "lfs.h"
#include <process/file_abi.h>
#include <storage/content_volume_layout.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    SectorSize = 512,
    BlockSize = 4096,
    VolumeOffset = GTOS_CONTENT_VOLUME_FIRST_SECTOR * SectorSize,
    MaximumAssets = 256
};

struct Asset {
    char path[GTOS_FILE_PATH_LIMIT];
    FILE* source;
};

static void require(int condition, const char* operation, const char* subject) {
    if (condition) return;
    fprintf(stderr, "content volume: %s: %s\n", operation, subject);
    exit(1);
}

static int block_seek(const struct lfs_config* cfg, lfs_block_t block,
                      lfs_off_t offset, lfs_size_t length) {
    if (block >= cfg->block_count || offset > cfg->block_size ||
        length > cfg->block_size - offset) return LFS_ERR_INVAL;
    const off_t address = VolumeOffset + (off_t)block * cfg->block_size + offset;
    return fseeko(cfg->context, address, SEEK_SET) ? LFS_ERR_IO : 0;
}

static int block_read(const struct lfs_config* cfg, lfs_block_t block,
                      lfs_off_t offset, void* buffer, lfs_size_t length) {
    const int result = block_seek(cfg, block, offset, length);
    if (result) return result;
    return fread(buffer, 1, length, cfg->context) == length ? 0 : LFS_ERR_IO;
}

static int block_write(const struct lfs_config* cfg, lfs_block_t block,
                       lfs_off_t offset, const void* buffer, lfs_size_t length) {
    const int result = block_seek(cfg, block, offset, length);
    if (result) return result;
    return fwrite(buffer, 1, length, cfg->context) == length ? 0 : LFS_ERR_IO;
}

static int block_erase(const struct lfs_config* cfg, lfs_block_t block) {
    unsigned char erased[GTOS_CONTENT_VOLUME_128K_BLOCK_BYTES];
    memset(erased, 0xff, cfg->block_size);
    return block_write(cfg, block, 0, erased, cfg->block_size);
}

static int block_sync(const struct lfs_config* cfg) {
    return fflush(cfg->context) ? LFS_ERR_IO : 0;
}

static int valid_asset_name(const char* name) {
    if (strchr(name, '\\')) return 0;
    for (const char* component = name; ; ) {
        const char* slash = strchr(component, '/');
        const size_t bytes = slash ? (size_t)(slash - component) : strlen(component);
        if (!bytes || bytes > LFS_NAME_MAX ||
            (bytes == 1 && component[0] == '.') ||
            (bytes == 2 && component[0] == '.' && component[1] == '.')) return 0;
        if (!slash) return 1;
        component = slash + 1;
    }
}

static struct lfs_config volume_config(FILE* image, off_t size, lfs_size_t block_size) {
    return (struct lfs_config){
        .context = image, .read = block_read, .prog = block_write,
        .erase = block_erase, .sync = block_sync, .read_size = SectorSize,
        .prog_size = SectorSize, .block_size = block_size,
        .block_count = (lfs_size_t)(size / block_size), .block_cycles = 500,
        .cache_size = block_size != BlockSize ? block_size : SectorSize, .lookahead_size = 128
    };
}

static void read_asset(const char* image_path, const char* name, lfs_size_t block_size) {
    char path[GTOS_FILE_PATH_LIMIT] = GTOS_CONTENT_ASSET_DIRECTORY "/";
    require(valid_asset_name(name), "invalid asset name", name);
    require(strlen(name) < sizeof(path) - strlen(path), "asset path too long", name);
    strcat(path, name);
    FILE* image = fopen(image_path, "rb");
    struct stat info;
    require(image && !fstat(fileno(image), &info) && S_ISREG(info.st_mode),
            "expected a readable regular volume", image_path);
    const off_t volume_size = info.st_size - VolumeOffset;
    require(volume_size >= 2 * (off_t)block_size && volume_size <= 1024LL * 1024 * 1024 &&
            volume_size % block_size == 0, "invalid volume size", image_path);
    const struct lfs_config config = volume_config(image, volume_size, block_size);
    lfs_t store;
    require(lfs_mount(&store, &config) == 0, "cannot mount", image_path);
    lfs_file_t file;
    require(lfs_file_open(&store, &file, path, LFS_O_RDONLY) == 0, "cannot read asset", path);
    unsigned char buffer[BlockSize];
    lfs_ssize_t count;
    while ((count = lfs_file_read(&store, &file, buffer, sizeof(buffer))) > 0)
        require(fwrite(buffer, 1, (size_t)count, stdout) == (size_t)count,
                "cannot write output", path);
    require(count == 0 && lfs_file_close(&store, &file) == 0 &&
            lfs_unmount(&store) == 0 && fclose(image) == 0 &&
            fflush(stdout) == 0, "cannot finish asset read", path);
}

static int below_asset(const char* path, const char* ancestor) {
    const size_t length = strlen(ancestor);
    return !strncmp(path, ancestor, length) && path[length] == '/';
}

static void create_asset_parents(lfs_t* store, const char* path) {
    char parent[GTOS_FILE_PATH_LIMIT];
    strcpy(parent, path);
    for (char* slash = strchr(parent + sizeof(GTOS_CONTENT_ASSET_DIRECTORY "/") - 1, '/');
         slash; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        const int status = lfs_mkdir(store, parent);
        require(status == 0 || status == LFS_ERR_EXIST, "cannot create asset directory", parent);
        *slash = '/';
    }
}

static void copy_asset(lfs_t* store, const struct Asset* asset) {
    const char* path = asset->path;
    create_asset_parents(store, path);
    lfs_file_t file;
    require(lfs_file_open(store, &file, path,
                          LFS_O_WRONLY | LFS_O_CREAT | LFS_O_EXCL) == 0,
            "cannot create asset", path);
    unsigned char buffer[BlockSize];
    size_t count;
    while ((count = fread(buffer, 1, sizeof(buffer), asset->source)) > 0) {
        require(lfs_file_write(store, &file, buffer, count) == (lfs_ssize_t)count,
                "cannot write asset", path);
    }
    require(!ferror(asset->source), "cannot read input", path);
    require(lfs_file_close(store, &file) == 0, "cannot close asset", path);
}

static void verify_asset(lfs_t* store, const struct Asset* asset) {
    const char* path = asset->path;
    lfs_file_t file;
    require(lfs_file_open(store, &file, path, LFS_O_RDONLY) == 0,
            "cannot reopen asset", path);
    require(fseeko(asset->source, 0, SEEK_SET) == 0, "cannot rewind input", path);
    unsigned char expected[BlockSize], actual[BlockSize];
    size_t count;
    do {
        count = fread(expected, 1, sizeof(expected), asset->source);
        const lfs_ssize_t size = lfs_file_read(store, &file, actual, sizeof(actual));
        require(size == (lfs_ssize_t)count && !memcmp(actual, expected, count),
                "asset readback differs", path);
    } while (count);
    require(!ferror(asset->source), "cannot re-read input", path);
    require(lfs_file_close(store, &file) == 0, "cannot close asset", path);
    require(fclose(asset->source) == 0, "cannot close input", path);
    printf("CONTENT ASSET VERIFIED %s\n", path);
}

int main(int argc, char** argv) {
    lfs_size_t block_size = BlockSize;
    if (argc > 1 && !strcmp(argv[1], "--large-blocks"))
        block_size = GTOS_CONTENT_VOLUME_LARGE_BLOCK_BYTES;
    if (argc > 1 && !strcmp(argv[1], "--block-kib=128"))
        block_size = GTOS_CONTENT_VOLUME_128K_BLOCK_BYTES;
    const int first = block_size != BlockSize ? 2 : 1;
    const int count = argc - first - 2;
    if (argc > first && !strcmp(argv[first], "--read")) {
        if (argc != first + 3) {
            fprintf(stderr, "usage: %s [--large-blocks|--block-kib=128] --read IMAGE RELATIVE_PATH\n",
                    argv[0]);
            return 2;
        }
        read_asset(argv[first + 1], argv[first + 2], block_size);
        return 0;
    }
    if (count < 1 || count > MaximumAssets) {
        fprintf(stderr, "usage: %s [--large-blocks|--block-kib=128] NEW_IMAGE VOLUME_MIB RELATIVE_PATH=INPUT ...\n", argv[0]);
        return 2;
    }
    const char* path = argv[first];
    const char* size_arg = argv[first + 1];
    errno = 0;
    char* end;
    const unsigned long mib = strtoul(size_arg, &end, 10);
    require(!errno && end != size_arg && !*end && mib && mib <= 1024,
            "invalid volume size in MiB", size_arg);
    struct Asset assets[MaximumAssets];
    const char prefix[] = GTOS_CONTENT_ASSET_DIRECTORY "/";
    const size_t prefix_bytes = sizeof(prefix) - 1;
    for (int i = 0; i < count; ++i) {
        const char* spec = argv[first + 2 + i];
        const char* equal = strchr(spec, '=');
        require(equal && equal != spec && equal[1],
                "expected NAME=INPUT", spec);
        const size_t name_bytes = (size_t)(equal - spec);
        require(name_bytes < GTOS_FILE_PATH_LIMIT - prefix_bytes, "asset path too long", spec);
        char* name = assets[i].path + prefix_bytes;
        memcpy(assets[i].path, prefix, prefix_bytes);
        memcpy(name, spec, name_bytes);
        name[name_bytes] = '\0';
        require(valid_asset_name(name), "invalid asset name", name);
        for (int j = 0; j < i; ++j) {
            require(strcmp(assets[i].path, assets[j].path), "duplicate asset name", name);
            require(!below_asset(assets[i].path, assets[j].path) &&
                    !below_asset(assets[j].path, assets[i].path), "asset file conflicts with directory", name);
        }
        assets[i].source = fopen(equal + 1, "rb");
        struct stat info;
        require(assets[i].source && !fstat(fileno(assets[i].source), &info) &&
                S_ISREG(info.st_mode) && info.st_size <= LFS_FILE_MAX,
                "expected a readable regular input", equal + 1);
    }
    const int descriptor = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
    require(descriptor >= 0, "cannot create fresh image", path);
    FILE* image = fdopen(descriptor, "r+b");
    const off_t volume_size = (off_t)mib * 1024 * 1024;
    require(image && ftruncate(descriptor, VolumeOffset + volume_size) == 0,
            "cannot size fresh image", path);
    const struct lfs_config config = volume_config(image, volume_size, block_size);
    lfs_t store;
    require(lfs_format(&store, &config) == 0, "cannot format", path);
    require(lfs_mount(&store, &config) == 0, "cannot mount", path);
    require(lfs_mkdir(&store, GTOS_CONTENT_ASSET_DIRECTORY) == 0,
            "cannot create " GTOS_CONTENT_ASSET_DIRECTORY, path);
    for (int i = 0; i < count; ++i) copy_asset(&store, &assets[i]);
    require(lfs_unmount(&store) == 0 && fflush(image) == 0 && fsync(descriptor) == 0,
            "cannot flush image", path);
    require(lfs_mount(&store, &config) == 0, "cannot remount", path);
    for (int i = 0; i < count; ++i) verify_asset(&store, &assets[i]);
    require(lfs_unmount(&store) == 0 && fclose(image) == 0,
            "cannot close image", path);
    printf("CONTENT VOLUME VERIFIED assets=%d first_sector=%u sectors=%ld block_bytes=%u\n",
           count, GTOS_CONTENT_VOLUME_FIRST_SECTOR, (long)(volume_size / SectorSize), block_size);
    return 0;
}
