#include "solar_os_reticulum_tcp.h"

#include <memory>

#include "esp_timer.h"
#include "solar_os_native_client.h"

extern "C" {
#include "solar_os_memory.h"
}

namespace solar_os {

namespace {

constexpr uint32_t kRetryMinMs = 2000U;
constexpr uint32_t kRetryMaxMs = 60000U;
constexpr uint32_t kConnectTimeoutMs = 10000U;
constexpr int kSendWaitMs = 250;
constexpr uint32_t kBitrateGuess = 10U * 1000U * 1000U;

uint32_t now_ms()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

struct MemoryFree {
    void operator()(uint8_t *ptr) const { solar_os_memory_free(ptr); }
};

}  // namespace

ReticulumTcpInterface::ReticulumTcpInterface(const char *host, uint16_t port)
    : RNS::InterfaceImpl("TCPInterface"), host_(host), port_(port)
{
    _IN = true;
    _OUT = true;
    _bitrate = kBitrateGuess;
    _HW_MTU = RNS::Type::Reticulum::MTU;
    solar_os_reticulum_hdlc_decoder_init(
        &decoder_, decode_buffer_, sizeof(decode_buffer_));
}

ReticulumTcpInterface::~ReticulumTcpInterface()
{
    stop();
}

bool ReticulumTcpInterface::start()
{
    if (context_) return true;
    const auto *host = solar_os_native_library_host_v1();
    net_ = solar_os_native_net_get(host->get_service,
        SOLAR_OS_NATIVE_THROUGH(solar_os_native_net_api_v1_t, tcp_poll));
    if (!net_ || !(net_->capabilities & SOLAR_OS_NATIVE_NET_CHANNELS) ||
        !net_->tcp_begin || !net_->tcp_poll ||
        net_->create("reticulum", &context_) != SOLAR_OS_NATIVE_OK) {
        return false;
    }
    running_ = true;
    retry_delay_ms_ = kRetryMinMs;
    next_attempt_ms_ = now_ms();
    return true;
}

void ReticulumTcpInterface::stop()
{
    running_ = false;
    close_channel();
    if (context_) {
        (void)net_->close(context_);
        context_ = 0;
    }
}

void ReticulumTcpInterface::close_channel()
{
    if (channel_) {
        (void)net_->channel_close(context_, channel_);
        channel_ = 0;
    }
    state_ = State::Idle;
    _online = false;
    solar_os_reticulum_hdlc_decoder_init(
        &decoder_, decode_buffer_, sizeof(decode_buffer_));
}

void ReticulumTcpInterface::begin_connect()
{
    constexpr uint32_t flags = SOLAR_OS_NATIVE_NET_TCP_NO_DELAY | SOLAR_OS_NATIVE_NET_TCP_KEEPALIVE;
    if (net_->tcp_begin(context_, host_.c_str(), port_, flags, &channel_) != SOLAR_OS_NATIVE_OK) return;
    state_ = State::Connecting;
    connect_started_ms_ = now_ms();
}

void ReticulumTcpInterface::finish_connect()
{
    bool connected;
    const int result = net_->tcp_poll(context_, channel_, &connected);
    if (result != SOLAR_OS_NATIVE_OK || (!connected && now_ms() - connect_started_ms_ > kConnectTimeoutMs)) {
        close_channel();
    } else if (connected) {
        state_ = State::Connected;
        _online = true;
        connects_++;
        retry_delay_ms_ = kRetryMinMs;
    }
}

void ReticulumTcpInterface::on_frame(const uint8_t *frame,
                                     size_t length,
                                     void *context)
{
    auto *self = static_cast<ReticulumTcpInterface *>(context);
    /* Called from the C decoder, which an exception cannot unwind through:
     * a frame microReticulum refuses (too long, too short) is dropped here. */
    try {
        self->handle_incoming(RNS::Bytes(frame, length));
    } catch (const std::exception &) {
    }
}

void ReticulumTcpInterface::read_available()
{
    uint8_t chunk[256];
    for (int budget = 0; budget < 8 && state_ == State::Connected; budget++) {
        solar_os_native_net_receive_v1_t received;
        const int result = net_->receive(context_, channel_, SOLAR_OS_NATIVE_NET_TCP,
            chunk, sizeof(chunk), 0, &received);
        if (result != SOLAR_OS_NATIVE_OK || (received.flags & SOLAR_OS_NATIVE_NET_CLOSED)) {
            close_channel();
            return;
        }
        if (received.bytes) {
            solar_os_reticulum_hdlc_decoder_feed(
                &decoder_, chunk, received.bytes,
                &ReticulumTcpInterface::on_frame, this);
            continue;
        }
        return;
    }
}

/* Waits before the next connect, twice as long each time up to the
 * maximum; a connect that succeeds starts again from the minimum. */
void ReticulumTcpInterface::schedule_retry()
{
    next_attempt_ms_ = now_ms() + retry_delay_ms_;
    retry_delay_ms_ = retry_delay_ms_ * 2U > kRetryMaxMs
        ? kRetryMaxMs : retry_delay_ms_ * 2U;
}

void ReticulumTcpInterface::loop()
{
    if (!running_) {
        return;
    }
    switch (state_) {
    case State::Idle: {
        if (static_cast<int32_t>(now_ms() - next_attempt_ms_) < 0) {
            return;
        }
        begin_connect();
        if (state_ == State::Idle) {
            schedule_retry();
        }
        return;
    }
    case State::Connecting:
        finish_connect();
        if (state_ == State::Idle) {
            schedule_retry();
        }
        return;
    case State::Connected:
        read_available();
        if (state_ == State::Idle) {
            next_attempt_ms_ = now_ms() + kRetryMinMs;
        }
        return;
    }
}

bool ReticulumTcpInterface::send_outgoing(const RNS::Bytes &data)
{
    if (state_ != State::Connected || data.size() == 0U) {
        return false;
    }
    const size_t capacity = SOLAR_OS_RETICULUM_HDLC_ENCODED_MAX(data.size());
    std::unique_ptr<uint8_t, MemoryFree> wire(static_cast<uint8_t *>(
        solar_os_memory_alloc(capacity, SOLAR_OS_MEMORY_TRANSIENT,
                              "reticulum.tcp_tx")));
    if (!wire) {
        return false;
    }
    const size_t length = solar_os_reticulum_hdlc_encode(
        data.data(), data.size(), wire.get(), capacity);
    if (net_->send(context_, channel_, SOLAR_OS_NATIVE_NET_TCP,
        nullptr, 0, wire.get(), length, false, kSendWaitMs) != SOLAR_OS_NATIVE_OK) {
        close_channel();
        return false;
    }
    InterfaceImpl::handle_outgoing(data);
    return true;
}

}  // namespace solar_os
