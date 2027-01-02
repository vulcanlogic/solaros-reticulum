/* The RRCP filesystem seam over the fs service: write, read, append,
 * rename, remove, stat, listing pagination, and the Rrcp::Error contract.
 * The stub (tests/solar_fs_stub.h) is a POSIX-backed fs service, so the
 * assertions run against a real filesystem. */
#include "../engine/solar_os_rrcp_fs.cpp"
#include "solar_fs_stub.h"

#include <assert.h>
#include <stdio.h>
#include <string>
#include <vector>

Rrcp::FileSystem &files(void)
{
    return *solar_os_rrcp_filesystem();
}

int main()
{
    char directory[] = "/tmp/rrcp-fs-test.XXXXXX";
    assert(mkdtemp(directory));
    const std::string root = directory;
    const std::string path = root + "/spool/file.bin";

    try {
        files().mkdirs(root + "/spool");
        assert(files().isDir(root + "/spool"));
        files().mkdirs(root + "/spool");
        assert(!files().exists(path));

        const Rrcp::Bytes payload{'r', 'e', 't', 'i', 'c', 'u', 'l', 'u', 'm'};
        files().writeFile(path, payload);
        assert(files().isFile(path));
        assert(files().readFile(path) == payload);
        assert(files().fileSize(path) == payload.size());
        assert(files().mtime(path) >= 0);

        files().appendFile(path, Rrcp::Bytes{'!', '!'});
        const Rrcp::Bytes appended = files().readFile(path);
        assert(appended.size() == 11 && appended.back() == '!' && appended.front() == 'r');

        const std::string moved = root + "/spool/moved.bin";
        files().rename(path, moved);
        assert(!files().exists(path));
        assert(files().isFile(moved));
        files().remove(moved);
        assert(!files().exists(moved));

        const std::string listing = root + "/many";
        files().mkdirs(listing);
        for (int index = 0; index < 130; ++index) {
            files().writeFile(listing + "/job-" + std::to_string(1000 + index),
                Rrcp::Bytes{static_cast<uint8_t>(index)});
        }
        const std::vector<std::string> names = files().listDir(listing);
        assert(names.size() == 130);  // pagination crosses the service's 128-entry page
    } catch (const Rrcp::Error &error) {
        printf("unexpected failure: %s\n", error.what());
        assert(false);
    }

    /* The error contract: failures throw Rrcp::Error, nothing partial. */
    try {
        (void)files().readFile(root + "/missing");
        assert(false);
    } catch (const Rrcp::Error &) {
    }
    try {
        files().remove(root + "/missing");
        assert(false);
    } catch (const Rrcp::Error &) {
    }

    /* The provisioning root: the explicit config root wins; otherwise the
     * RRCP spool layout applies (<spool>/state). */
    solar_os_reticulum_rrcp_config_v1_t config{};
    config.spool = "/sys/spool/rrcp";
    assert(solar_os_rrcp_provisioning_root(config) == "/sys/spool/rrcp/state");
    const char pinned[] = "/flash/volvelle/host/rrcp";
    config.provisioning = pinned;
    assert(solar_os_rrcp_provisioning_root(config) == pinned);
    config.spool = NULL;
    assert(solar_os_rrcp_provisioning_root(config) == pinned);
    config.provisioning = NULL;
    assert(solar_os_rrcp_provisioning_root(config) == "state");

    (void)system(("rm -rf " + root).c_str());
    printf("rrcp_fs_test passed\n");
    return 0;
}
