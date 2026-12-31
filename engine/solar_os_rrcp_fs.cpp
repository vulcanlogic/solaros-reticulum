/* RRCP filesystem seam over the SolarOS fs service (Rrcp/Fs.h contract).
 *
 * Every method maps onto the versioned fs service; failures throw
 * Rrcp::Error, which the library boundary converts into result codes.
 * Paths are absolute (the service contract) and bounded by
 * SOLAR_OS_NATIVE_FS_PATH_MAX. Reads and writes chunk at the service's
 * IO bound; writes sync before returning (fs ABI contract), which
 * satisfies the seam's flush requirements.
 */

#include "solar_os_rrcp.h"

#include "reticulum_files.h"
#include "reticulum_host.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <Rrcp/Error.h>
#include <Rrcp/Fs.h>
#include <Rrcp/Transport.h>

namespace {

class SolarOSFs final : public Rrcp::FileSystem {
public:
    void mkdirs(const std::string &path) override
    {
        if (reticulum_fs()->mkdir(path.c_str(), true, true) != SOLAR_OS_NATIVE_OK) {
            throw Rrcp::Error("mkdir failed: " + path);
        }
    }

    bool exists(const std::string &path) override
    {
        bool exists = false;
        return reticulum_fs()->exists(path.c_str(), &exists) == SOLAR_OS_NATIVE_OK && exists;
    }

    bool isFile(const std::string &path) override
    {
        solar_os_native_fs_metadata_v1_t metadata;
        return stat(path, metadata) && metadata.type == SOLAR_OS_NATIVE_FS_FILE;
    }

    bool isDir(const std::string &path) override
    {
        solar_os_native_fs_metadata_v1_t metadata;
        return stat(path, metadata) && metadata.type == SOLAR_OS_NATIVE_FS_DIRECTORY;
    }

    void writeFile(const std::string &path, const Rrcp::Bytes &data) override
    {
        if (reticulum_fs()->write(path.c_str(), data.data(), data.size(), false) !=
            SOLAR_OS_NATIVE_OK) {
            throw Rrcp::Error("write failed: " + path);
        }
    }

    Rrcp::Bytes readFile(const std::string &path) override
    {
        solar_os_native_fs_metadata_v1_t metadata;
        if (!stat(path, metadata) || metadata.type != SOLAR_OS_NATIVE_FS_FILE) {
            throw Rrcp::Error("missing file: " + path);
        }
        Rrcp::Bytes data(static_cast<size_t>(metadata.bytes), 0);
        size_t offset = 0;
        while (offset < data.size()) {
            const size_t chunk = std::min<size_t>(
                data.size() - offset, SOLAR_OS_NATIVE_FS_IO_MAX);
            size_t actual = 0;
            if (reticulum_fs()->read_at(path.c_str(), offset, data.data() + offset,
                    chunk, &actual) != SOLAR_OS_NATIVE_OK) {
                throw Rrcp::Error("read failed: " + path);
            }
            if (actual == 0) break;
            offset += actual;
        }
        data.resize(offset);
        return data;
    }

    void appendFile(const std::string &path, const Rrcp::Bytes &data) override
    {
        if (reticulum_fs()->write(path.c_str(), data.data(), data.size(), true) !=
            SOLAR_OS_NATIVE_OK) {
            throw Rrcp::Error("append failed: " + path);
        }
    }

    void rename(const std::string &from, const std::string &to) override
    {
        /* FatFs rejects a rename whose destination exists, unlike POSIX.
         * Drop the destination first so the atomic-write pattern (write a
         * .tmp, rename over the live file) works across repeated saves. */
        bool exists = false;
        if (reticulum_fs()->exists(to.c_str(), &exists) == SOLAR_OS_NATIVE_OK && exists) {
            (void)reticulum_fs()->remove(to.c_str(), false);
        }
        if (reticulum_fs()->rename(from.c_str(), to.c_str()) != SOLAR_OS_NATIVE_OK) {
            throw Rrcp::Error("rename failed: " + from);
        }
    }

    void remove(const std::string &path) override
    {
        if (reticulum_fs()->remove(path.c_str(), false) != SOLAR_OS_NATIVE_OK) {
            throw Rrcp::Error("remove failed: " + path);
        }
    }

    time_t mtime(const std::string &path) override
    {
        solar_os_native_fs_metadata_v1_t metadata;
        if (!stat(path, metadata)) {
            throw Rrcp::Error("missing file: " + path);
        }
        return static_cast<time_t>(metadata.modified_seconds);
    }

    size_t fileSize(const std::string &path) override
    {
        solar_os_native_fs_metadata_v1_t metadata;
        if (!stat(path, metadata) || metadata.type != SOLAR_OS_NATIVE_FS_FILE) {
            throw Rrcp::Error("missing file: " + path);
        }
        return static_cast<size_t>(metadata.bytes);
    }

    std::vector<std::string> listDir(const std::string &path) override
    {
        std::vector<std::string> names;
        constexpr uint32_t page = SOLAR_OS_NATIVE_FS_SCAN_MAX;
        const auto entries = std::make_unique<solar_os_native_fs_entry_v1_t[]>(page);
        uint64_t cursor = 0;
        bool more = false;
        do {
            uint32_t count = 0;
            uint64_t next = 0;
            if (reticulum_fs()->scandir(path.c_str(), cursor, page, entries.get(),
                    &count, &next, &more) != SOLAR_OS_NATIVE_OK) {
                throw Rrcp::Error("list failed: " + path);
            }
            for (uint32_t index = 0; index < count; ++index) {
                names.emplace_back(entries[index].name);
            }
            if (next <= cursor) break;
            cursor = next;
        } while (more);
        return names;
    }

    void fsyncDir(const std::string &path) override
    {
        (void)reticulum_fs()->sync(path.c_str());
    }

private:
    static bool stat(const std::string &path, solar_os_native_fs_metadata_v1_t &metadata)
    {
        return reticulum_fs()->stat(path.c_str(), &metadata) == SOLAR_OS_NATIVE_OK;
    }
};

} // namespace

Rrcp::FileSystem *solar_os_rrcp_filesystem(void)
{
    static SolarOSFs filesystem;
    return &filesystem;
}

unsigned solar_os_rrcp_active_resources(void)
{
    return Rrcp::Transport::activeResources();
}


/* The path helper from Rrcp/Fs.h: defined in upstream PosixFs.cpp, which
 * the SolarOS build does not compile (the seam replaces it). Semantics per
 * Fs.h: empty components are skipped, and the result never double-slashes. */
namespace Rrcp {

std::string joinPath(const std::string &base, const std::string &leaf)
{
    if (base.empty()) return leaf;
    if (leaf.empty()) return base;
    if (base.back() == '/') return base + leaf;
    return base + "/" + leaf;
}

} // namespace Rrcp

std::string solar_os_rrcp_provisioning_root(
    const solar_os_reticulum_rrcp_config_v1_t &config)
{
    if (config.provisioning && config.provisioning[0]) return config.provisioning;
    return Rrcp::joinPath(config.spool ? config.spool : "", "state");
}
