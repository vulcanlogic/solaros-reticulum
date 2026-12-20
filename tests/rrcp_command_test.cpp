/* The `reticulum rrcp` command surface: status rendering, control verbs,
 * usage, and the not-mounted degradation message. The command engine is
 * included directly with stubs for the Reticulum and LXMF state. */
#include "../engine/reticulum_command.cpp"

#include <assert.h>
#include <string>
#include <vector>

namespace {

std::vector<std::string> output;
std::string joined_output;
std::vector<std::string> ctl_calls;
std::string status_text = "link=reticulum state=down max_grade=z\n";
esp_err_t status_error = ESP_OK;
esp_err_t ctl_error = ESP_OK;

} // namespace

int console_write(const char *bytes, size_t size, void *user)
{
    (void)user;
    output.push_back(std::string(bytes, size));
    return SOLAR_OS_NATIVE_OK;
}

esp_err_t solar_os_reticulum_get_status(solar_os_reticulum_status_t *)
{
    return ESP_FAIL;
}

/* The remaining reticulum/lxmf entry points are unreachable from the rrcp
 * verb set under test; they exist only to link. */
extern "C" {
esp_err_t solar_os_reticulum_identity_hash(char *) { return ESP_FAIL; }
esp_err_t solar_os_reticulum_identity_generate(bool) { return ESP_FAIL; }
esp_err_t solar_os_reticulum_identity_import(const char *) { return ESP_FAIL; }
esp_err_t solar_os_reticulum_identity_export_private(char *) { return ESP_FAIL; }
esp_err_t solar_os_reticulum_announce(void) { return ESP_FAIL; }
size_t solar_os_reticulum_announce_snapshot(solar_os_reticulum_announce_t *, size_t) { return 0; }
void solar_os_reticulum_start_error(char *, size_t) {}
esp_err_t solar_os_lxmf_get_status(solar_os_messaging_provider_id_t, solar_os_lxmf_status_t *)
{
    return ESP_FAIL;
}
esp_err_t solar_os_lxmf_announce(solar_os_messaging_provider_id_t) { return ESP_FAIL; }
esp_err_t solar_os_lxmf_sync(solar_os_messaging_provider_id_t) { return ESP_FAIL; }
esp_err_t solar_os_lxmf_open(const char *, solar_os_conversation_id_t *)
{
    return ESP_FAIL;
}
esp_err_t solar_os_lxmf_identity_generate(solar_os_messaging_provider_id_t, bool)
{
    return ESP_FAIL;
}
bool solar_os_lxmf_normalize_hash(const char *, char *, size_t) { return false; }
void solar_os_lxmf_settings_get(solar_os_lxmf_settings_t *)
{
}
esp_err_t solar_os_lxmf_settings_set(const solar_os_lxmf_settings_t *) { return ESP_FAIL; }
}  // extern "C"

extern "C" const char *esp_err_to_name(esp_err_t)
{
    return "error";
}

extern "C" const char *solar_os_credentials_location(void) { return "/"; }
extern "C" void solar_os_credentials_wipe(void *, size_t) {}
extern "C" bool solar_os_messaging_provider_next(solar_os_messaging_provider_id_t *,
    solar_os_messaging_provider_status_t *)
{
    return false;
}
extern "C" void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t, const char *)
{
    return malloc(size);
}
extern "C" void solar_os_memory_free(void *ptr) { free(ptr); }

/* RRCP engine stubs under test. */
esp_err_t solar_os_rrcp_status(char *buffer, size_t capacity)
{
    if (status_error != ESP_OK) return status_error;
    snprintf(buffer, capacity, "%s", status_text.c_str());
    return ESP_OK;
}

esp_err_t solar_os_rrcp_ctl(const char *line)
{
    ctl_calls.push_back(line);
    return ctl_error;
}

int run(int count, const char **words)
{
    output.clear();
    reticulum_console_t io = {.write = console_write, .user = nullptr};
    solar_os_reticulum_command(&io, count, const_cast<char **>(words));
    joined_output.clear();
    for (const auto &chunk : output) joined_output += chunk;
    return 0;
}

int main()
{
    /* Unknown rrcp verb: usage. */
    (void)run(3, (const char *[]){"reticulum", "rrcp", "purge"});
    assert(joined_output.find("reticulum rrcp status") != std::string::npos);

    /* Not mounted: the honest degradation message, never a silent drop. */
    ctl_error = ESP_ERR_INVALID_STATE;
    (void)run(3, (const char *[]){"reticulum", "rrcp", "kick"});
    assert(joined_output.find("no share mounted") != std::string::npos);
    assert(ctl_calls.size() == 1 && ctl_calls.back() == "kick");

    /* Mounted: status renders the ndb snapshot; verbs reach the engine. */
    ctl_error = ESP_OK;
    (void)run(3, (const char *[]){"reticulum", "rrcp", "status"});
    assert(joined_output.find("link=reticulum state=down") != std::string::npos);
    output.clear();
    (void)run(4, (const char *[]){"reticulum", "rrcp", "sync", "notes"});
    assert(ctl_calls.back() == "sync notes");
    (void)run(5, (const char *[]){"reticulum", "rrcp", "grade", "019a4f12", "A"});
    assert(ctl_calls.back() == "grade 019a4f12 A");
    (void)run(4, (const char *[]){"reticulum", "rrcp", "cancel", "019a4f12"});
    assert(ctl_calls.back() == "cancel 019a4f12");

    /* Unknown verb: usage, not an error. */
    (void)run(3, (const char *[]){"reticulum", "rrcp", "statusx"});
    assert(joined_output.find("usage:") != std::string::npos);

    printf("rrcp_command_test passed\n");
    return 0;
}
