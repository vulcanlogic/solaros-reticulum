/* SolarOS DNS shim for the RRCP content path.
 *
 * The vendored RRCP Content class resolves share and fetch hosts through
 * POSIX getaddrinfo, which ESP-IDF's lwIP headers macro-map to
 * lwip_getaddrinfo. Module imports close against the SolarOS host ABI, so
 * lwIP symbols cannot resolve inside a module. These definitions carry the
 * macro-expanded names, so the vendored object binds our implementation and
 * the library carries no lwIP imports; the lookup routes through the
 * SolarOS net service's resolver instead.
 *
 * Only what Content.cpp exercises is implemented: one family (AF_INET), a
 * single address per lookup, canonical formatting for inet_ntop, and an
 * owning freeaddrinfo. The shim fails closed: without the net service or
 * an unresolved host the lookup returns EAI_FAIL, which the vendored
 * caller converts to its own error.
 */
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <mutex>

#include "solar_os_native_client.h"

namespace {

std::mutex dns_lock;
const solar_os_native_net_api_v1_t *dns_net;

bool dns_ready()
{
    static bool initialized;
    std::lock_guard<std::mutex> guard(dns_lock);
    if (!initialized) {
        initialized = true;
        const auto *host = solar_os_native_library_host_v1();
        if (host != NULL) {
            dns_net = solar_os_native_net_get(host->get_service,
                SOLAR_OS_NATIVE_THROUGH(solar_os_native_net_api_v1_t, resolve));
        }
        if (dns_net == NULL || dns_net->resolve == NULL) dns_net = NULL;
    }
    return dns_net != NULL;
}

} /* namespace */

extern "C" {

int lwip_getaddrinfo(const char *node, const char *service,
                     const struct addrinfo *hints, struct addrinfo **result)
{
    if (node == NULL || result == NULL) return EAI_FAIL;
    *result = NULL;
    if (hints != NULL && hints->ai_family != AF_UNSPEC &&
        hints->ai_family != AF_INET) {
        return EAI_FAMILY;
    }
    if (!dns_ready()) return EAI_FAIL;

    char address[46] = {0};
    if (dns_net->resolve(node, address, sizeof(address)) != SOLAR_OS_NATIVE_OK) {
        return EAI_FAIL;
    }

    struct sockaddr_in *socket_address =
        (struct sockaddr_in *)calloc(1, sizeof(*socket_address));
    struct addrinfo *entry = (struct addrinfo *)calloc(1, sizeof(*entry));
    if (socket_address == NULL || entry == NULL) {
        free(socket_address);
        free(entry);
        return EAI_MEMORY;
    }
    socket_address->sin_family = AF_INET;
    socket_address->sin_port = service != NULL && service[0] != '\0'
        ? (in_port_t)(strtoul(service, NULL, 10) & 0xffffU)
        : 0U;
    /* The resolver returns a dotted-decimal IPv4 address. Parsed by hand:
     * the firmware exports no scanf family for modules. */
    in_addr_t packed = 0;
    {
        const char *cursor = address;
        unsigned octet[4] = {0, 0, 0, 0};
        int fields = 0;
        while (fields < 4) {
            unsigned value = 0;
            int digits = 0;
            while (*cursor >= '0' && *cursor <= '9') {
                value = value * 10U + (unsigned)(*cursor - '0');
                if (value > 255U) {
                    value = 256U;  /* out of range, reject the field */
                }
                ++digits;
                ++cursor;
            }
            if (digits == 0) {
                break;
            }
            octet[fields] = value & 0xffU;
            ++fields;
            if (fields < 4) {
                if (*cursor != '.') {
                    break;
                }
                ++cursor;
            }
        }
        if (fields == 4 && *cursor == '\0') {
            packed = (in_addr_t)(octet[0] |
                                 ((octet[1] & 0xffU) << 8U) |
                                 ((octet[2] & 0xffU) << 16U) |
                                 ((octet[3] & 0xffU) << 24U));
        }
    }
    socket_address->sin_addr.s_addr = packed;

    entry->ai_family = AF_INET;
    entry->ai_socktype = SOCK_STREAM;
    entry->ai_protocol = IPPROTO_TCP;
    entry->ai_addrlen = sizeof(*socket_address);
    entry->ai_addr = (struct sockaddr *)socket_address;
    entry->ai_next = NULL;
    *result = entry;
    return 0;
}

void lwip_freeaddrinfo(struct addrinfo *info)
{
    while (info != NULL) {
        struct addrinfo *next = info->ai_next;
        free(info->ai_addr);
        free(info);
        info = next;
    }
}

const char *lwip_inet_ntop(int family, const void *source,
                           char *destination, socklen_t size)
{
    if (destination == NULL || size == 0) {
        errno = ENOSPC;
        return NULL;
    }
    if (family == AF_INET && source != NULL) {
        const in_addr_t value = *(const in_addr_t *)source;
        const unsigned length = (unsigned)snprintf(
            destination, size, "%u.%u.%u.%u",
            value & 0xffU, (value >> 8U) & 0xffU,
            (value >> 16U) & 0xffU, (value >> 24U) & 0xffU);
        if (length < (unsigned)size) return destination;
    }
    errno = EAFNOSUPPORT;
    return NULL;
}

} /* extern "C" */
