/* POSIX-backed stub of the SolarOS fs service (solar_os_native_fs_api_v1_t),
 * shared by the tests that exercise seams over the service. Paths are taken
 * literally: the test uses absolute paths under a temp directory. */
#pragma once

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "solar_os_native_client.h"

namespace {

int solar_fs_error(void)
{
    return errno == ENOENT ? SOLAR_OS_NATIVE_ERROR_NOT_FOUND : SOLAR_OS_NATIVE_ERROR_FAILED;
}

} // namespace

extern "C" const solar_os_native_fs_api_v1_t *reticulum_fs(void)
{
    static const solar_os_native_fs_api_v1_t files = [] {
        solar_os_native_fs_api_v1_t api = {};
        api.stat = [](const char *path, solar_os_native_fs_metadata_v1_t *metadata) -> int {
            struct stat info;
            if (::stat(path, &info) != 0) return solar_fs_error();
            metadata->bytes = static_cast<uint64_t>(info.st_size);
            metadata->modified_seconds = static_cast<int64_t>(info.st_mtime);
            metadata->type = S_ISDIR(info.st_mode) ? SOLAR_OS_NATIVE_FS_DIRECTORY :
                S_ISREG(info.st_mode) ? SOLAR_OS_NATIVE_FS_FILE : SOLAR_OS_NATIVE_FS_OTHER;
            return SOLAR_OS_NATIVE_OK;
        };
        api.exists = [](const char *path, bool *exists) -> int {
            struct stat info;
            *exists = ::stat(path, &info) == 0;
            return SOLAR_OS_NATIVE_OK;
        };
        api.scandir = [](const char *path, uint64_t cursor, uint32_t limit,
            solar_os_native_fs_entry_v1_t *entries, uint32_t *count,
            uint64_t *next, bool *more) -> int {
            DIR *directory = opendir(path);
            if (!directory) return solar_fs_error();
            uint64_t skip = cursor;
            uint32_t taken = 0;
            struct dirent *item;
            while ((item = readdir(directory)) != nullptr) {
                if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0) continue;
                if (skip > 0) { --skip; continue; }
                if (taken >= limit) break;
                strncpy(entries[taken].name, item->d_name, sizeof(entries[taken].name) - 1);
                entries[taken].name[sizeof(entries[taken].name) - 1] = '\0';
                ++taken;
            }
            const bool at_end = item == nullptr;
            closedir(directory);
            *count = taken;
            *next = cursor + taken;
            *more = !at_end;
            return SOLAR_OS_NATIVE_OK;
        };
        api.mkdir = [](const char *path, bool parents, bool exist_ok) -> int {
            if (parents) {
                std::string built;
                for (const char *cursor = path; *cursor; ++cursor) {
                    built.push_back(*cursor);
                    if (*cursor == '/' && built.size() > 1) {
                        if (::mkdir(built.c_str(), 0755) != 0 && errno != EEXIST) return solar_fs_error();
                    }
                }
                if (::mkdir(path, 0755) != 0 && errno != EEXIST) return solar_fs_error();
            } else if (::mkdir(path, 0755) != 0) {
                return errno == EEXIST && exist_ok ? SOLAR_OS_NATIVE_OK : solar_fs_error();
            }
            return SOLAR_OS_NATIVE_OK;
        };
        api.remove = [](const char *path, bool directory) -> int {
            const int result = directory ? ::rmdir(path) : ::unlink(path);
            return result == 0 ? SOLAR_OS_NATIVE_OK : solar_fs_error();
        };
        api.rename = [](const char *from, const char *to) -> int {
            return ::rename(from, to) == 0 ? SOLAR_OS_NATIVE_OK : solar_fs_error();
        };
        api.read_at = [](const char *path, uint64_t offset, void *bytes, size_t capacity,
            size_t *read_bytes) -> int {
            FILE *file = fopen(path, "rb");
            if (!file) return solar_fs_error();
            (void)fseek(file, static_cast<long>(offset), SEEK_SET);
            *read_bytes = fread(bytes, 1, capacity, file);
            const bool at_end = *read_bytes < capacity;
            fclose(file);
            return *read_bytes > 0 || at_end ? SOLAR_OS_NATIVE_OK : solar_fs_error();
        };
        api.write = [](const char *path, const void *bytes, size_t size, bool append) -> int {
            FILE *file = fopen(path, append ? "ab" : "wb");
            if (!file) return solar_fs_error();
            if (size && fwrite(bytes, 1, size, file) != size) {
                fclose(file);
                return SOLAR_OS_NATIVE_ERROR_FAILED;
            }
            fclose(file);
            return SOLAR_OS_NATIVE_OK;
        };
        api.write_at = [](const char *path, uint64_t offset, const void *bytes, size_t size,
            bool create, size_t *written) -> int {
            FILE *file = fopen(path, create ? "wb" : "rb+");
            if (!file) return solar_fs_error();
            (void)fseek(file, static_cast<long>(offset), SEEK_SET);
            *written = fwrite(bytes, 1, size, file);
            fclose(file);
            return *written == size ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
        };
        api.read = [](const char *path, void *bytes, size_t capacity, size_t *read_bytes) -> int {
            FILE *file = fopen(path, "rb");
            if (!file) return solar_fs_error();
            *read_bytes = fread(bytes, 1, capacity, file);
            const bool at_end = *read_bytes < capacity;
            fclose(file);
            return *read_bytes > 0 || at_end ? SOLAR_OS_NATIVE_OK : solar_fs_error();
        };
        api.truncate = [](const char *path, uint64_t size) -> int {
            return ::truncate(path, static_cast<off_t>(size)) == 0 ?
                SOLAR_OS_NATIVE_OK : solar_fs_error();
        };
        api.sync = [](const char *) -> int { return SOLAR_OS_NATIVE_OK; };
        return api;
    }();
    return &files;
}
