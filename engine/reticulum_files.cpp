#include "reticulum_files.h"
#include "reticulum_host.h"

#include <algorithm>
#include <climits>
#include <cstdio>

namespace {

bool metadata(const char *path, solar_os_native_fs_metadata_v1_t &entry)
{
    return reticulum_fs()->stat(path, &entry) == SOLAR_OS_NATIVE_OK;
}

class NativeFile final : public microStore::FileImpl {
public:
    NativeFile(const char *path, microStore::File::Mode mode)
        : path_(path), mode_(mode) {}

    const char *name() const override { return path_.c_str(); }
    size_t size() const override
    {
        solar_os_native_fs_metadata_v1_t entry;
        return metadata(name(), entry) ? static_cast<size_t>(entry.bytes) : 0U;
    }
    void close() override { open_ = false; }
    bool isValid() const override { return open_; }
    size_t tell() override { return offset_; }
    int available() override
    {
        const size_t end = size();
        return offset_ < end ? static_cast<int>(std::min(end - offset_, static_cast<size_t>(INT_MAX))) : 0;
    }
    long seek(uint32_t displacement, microStore::SeekMode origin) override
    {
        uint64_t position = displacement;
        if (origin == microStore::SeekModeCur) position += offset_;
        if (origin == microStore::SeekModeEnd) position += size();
        if (!open_ || position > LONG_MAX) return -1;
        offset_ = position;
        return offset_;
    }
    void flush() override
    {
        if (open_ && mode_ != microStore::File::ModeRead) (void)reticulum_fs()->sync(name());
    }
    int read() override
    {
        uint8_t byte;
        return read(&byte, 1) == 1 ? byte : EOF;
    }
    int peek() override
    {
        const size_t offset = offset_;
        const int byte = read();
        offset_ = offset;
        return byte;
    }
    size_t write(uint8_t byte) override { return write(&byte, 1); }
    size_t read(uint8_t *buffer, size_t count) override
    {
        if (!open_ || mode_ == microStore::File::ModeWrite || mode_ == microStore::File::ModeAppend)
            return 0;
        size_t copied = 0;
        while (copied < count) {
            const size_t chunk = std::min(count - copied, static_cast<size_t>(SOLAR_OS_NATIVE_FS_IO_MAX));
            size_t actual = 0;
            if (reticulum_fs()->read_at(name(), offset_, buffer + copied, chunk, &actual) != SOLAR_OS_NATIVE_OK)
                break;
            copied += actual;
            offset_ += actual;
            if (actual < chunk) break;
        }
        return copied;
    }
    size_t write(const uint8_t *buffer, size_t count) override
    {
        if (!open_ || mode_ == microStore::File::ModeRead) return 0;
        const bool append = mode_ == microStore::File::ModeAppend || mode_ == microStore::File::ModeReadAppend;
        size_t copied = 0;
        while (copied < count) {
            const size_t chunk = std::min(count - copied, static_cast<size_t>(SOLAR_OS_NATIVE_FS_IO_MAX));
            size_t actual = chunk;
            const int error = append ? reticulum_fs()->write(name(), buffer + copied, chunk, true) :
                reticulum_fs()->write_at(name(), offset_, buffer + copied, chunk, false, &actual);
            if (error != SOLAR_OS_NATIVE_OK) break;
            offset_ = append ? size() : offset_ + actual;
            copied += actual;
            if (actual < chunk) break;
        }
        return copied;
    }

private:
    std::string path_;
    microStore::File::Mode mode_;
    size_t offset_ = 0;
    bool open_ = true;
};

class NativeFiles final : public microStore::FileSystemImpl {
public:
    explicit NativeFiles(const char *root) : root_(root) {}

    bool init(bool) override { return isDirectory(root_.c_str()); }
    microStore::File open(const char *name, microStore::File::Mode mode, bool) override
    {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        if (!resolve(name, path)) return {};
        int error;
        switch (mode) {
        case microStore::File::ModeRead: {
            solar_os_native_fs_metadata_v1_t entry;
            if (!metadata(path, entry) || entry.type != SOLAR_OS_NATIVE_FS_FILE) return {};
            break;
        }
        case microStore::File::ModeWrite:
        case microStore::File::ModeReadWrite:
            error = reticulum_fs()->write(path, nullptr, 0, false);
            if (error != SOLAR_OS_NATIVE_OK) return {};
            break;
        case microStore::File::ModeAppend:
        case microStore::File::ModeReadAppend:
            error = reticulum_fs()->write(path, nullptr, 0, true);
            if (error != SOLAR_OS_NATIVE_OK) return {};
            break;
        default:
            return {};
        }
        return microStore::File(new NativeFile(path, mode));
    }
    bool exists(const char *name) override
    {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        bool exists = false;
        return resolve(name, path) && reticulum_fs()->exists(path, &exists) == SOLAR_OS_NATIVE_OK && exists;
    }
    bool remove(const char *name) override { return remove_path(name, false); }
    bool rmdir(const char *name) override { return remove_path(name, true); }
    bool rename(const char *old_name, const char *new_name) override
    {
        char from[SOLAR_OS_NATIVE_FS_PATH_MAX], to[SOLAR_OS_NATIVE_FS_PATH_MAX];
        return resolve(old_name, from) && resolve(new_name, to) && reticulum_fs()->rename(from, to) == SOLAR_OS_NATIVE_OK;
    }
    bool mkdir(const char *name) override
    {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        return resolve(name, path) && reticulum_fs()->mkdir(path, false, true) == SOLAR_OS_NATIVE_OK;
    }
    size_t size(const char *name) override
    {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        solar_os_native_fs_metadata_v1_t entry;
        return resolve(name, path) && metadata(path, entry) ? static_cast<size_t>(entry.bytes) : 0U;
    }
    bool isDirectory(const char *name) override
    {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        solar_os_native_fs_metadata_v1_t entry;
        return resolve(name, path) && metadata(path, entry) && entry.type == SOLAR_OS_NATIVE_FS_DIRECTORY;
    }
    std::list<std::string> listDirectory(const char *name, Callbacks::DirectoryListing callback) override
    {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        std::list<std::string> files;
        if (!resolve(name, path)) return files;
        constexpr unsigned page_size = 8U;
        const auto entries = std::make_unique<solar_os_native_fs_entry_v1_t[]>(page_size);
        uint64_t cursor = 0;
        bool more;
        do {
            uint32_t count;
            uint64_t next;
            if (reticulum_fs()->scandir(path, cursor, page_size, entries.get(), &count, &next, &more) != SOLAR_OS_NATIVE_OK)
                break;
            for (uint32_t i = 0; i < count; ++i) {
                if (callback) callback(entries[i].name);
                else files.emplace_back(entries[i].name);
            }
            if (next <= cursor) break;
            cursor = next;
        } while (more);
        return files;
    }
    size_t storageSize() override { return 0U; }
    size_t storageAvailable() override { return 0U; }

private:
    bool resolve(const char *name, char (&path)[SOLAR_OS_NATIVE_FS_PATH_MAX]) const
    {
        return reticulum_fs()->resolve(root_.c_str(), name, path, sizeof(path)) == SOLAR_OS_NATIVE_OK;
    }
    bool remove_path(const char *name, bool directory)
    {
        char path[SOLAR_OS_NATIVE_FS_PATH_MAX];
        return resolve(name, path) && reticulum_fs()->remove(path, directory) == SOLAR_OS_NATIVE_OK;
    }

    std::string root_;
};

} // namespace

microStore::FileSystem reticulum_filesystem(const char *root)
{
    return microStore::FileSystem(new NativeFiles(root));
}
