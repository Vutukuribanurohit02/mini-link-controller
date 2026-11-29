/**
 * @file mlc.hpp
 * @brief C++17 wrapper for the Mini Link Controller C API (mlc_api.h). Header-only.
 *
 *   mlc::Link link(cfg, {tx, now_ms});           // opens; link.status() tells whether it worked
 *   link.send(bytes);                            // mlc::Status, never throws
 *   if (auto msg = link.recv()) use(*msg);       // std::optional<std::vector<uint8_t>>
 *   link.health().state == mlc::Health::State::Up
 *
 * - RAII: the destructor closes the endpoint. A Link is neither copyable nor movable, because the
 *   C library keeps a pointer to it for its callbacks.
 * - Errors are values (mlc::Status, an enum class mirroring mlc_status_t); no exceptions, no RTTI,
 *   and no heap use except where the caller asks for a std::vector.
 * - The platform hooks are std::function, so lambdas with captures work.
 */
#ifndef MLC_HPP
#define MLC_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

extern "C" {
#include "mlc/mlc_api.h"
}

namespace mlc
{

enum class Status : int
{
    Ok            = MLC_OK,
    Null          = MLC_E_NULL,
    Arg           = MLC_E_ARG,
    NoSpace       = MLC_E_NOSPACE,
    FrameAbort    = MLC_E_FRAME_ABORT,
    FrameTooLong  = MLC_E_FRAME_TOOLONG,
    Crc           = MLC_E_CRC,
    Timeout       = MLC_E_TIMEOUT,
    State         = MLC_E_STATE,
    Version       = MLC_E_VERSION
};

inline Status from_c(mlc_status_t s) { return static_cast<Status>(static_cast<int>(s)); }
inline const char *to_string(Status s) { return mlc_status_str(static_cast<mlc_status_t>(static_cast<int>(s))); }

enum class Arq : std::uint8_t { GoBackN = MLC_ARQ_GBN, SelectiveRepeat = MLC_ARQ_SR };

/** Configuration with the library defaults; change fields, then pass to Link. */
struct Config
{
    mlc_config_t c{};
    Config() { (void)mlc_config_default(&c); }
    Config &window(std::uint8_t w) { c.window = w; return *this; }
    Config &arq(Arq a) { c.arq = static_cast<std::uint8_t>(a); return *this; }
    Config &rto_ms(std::uint32_t v) { c.rto_ms = v; return *this; }
    Config &keepalive_ms(std::uint32_t v) { c.keepalive_ms = v; return *this; }
    Config &down_after_ms(std::uint32_t v) { c.down_after_ms = v; return *this; }
    Status check() const { return from_c(mlc_config_check(&c)); }
};

/** Platform hooks. tx and now_ms are required; lock/unlock are optional. */
struct Port
{
    std::function<void(const std::uint8_t *, std::size_t)> tx;
    std::function<std::uint32_t()>                         now_ms;
    std::function<void()>                                  lock;
    std::function<void()>                                  unlock;
};

struct Health
{
    enum class State : int { Down = MLC_HEALTH_DOWN, Degraded = MLC_HEALTH_DEGRADED, Up = MLC_HEALTH_UP };
    State         state;
    mlc_health_t  raw;
    double        frame_error_pct() const { return static_cast<double>(raw.frame_err_ppm) / 10000.0; }
    double        retransmit_pct() const { return static_cast<double>(raw.retx_ppm) / 10000.0; }
    const char   *name() const { return mlc_health_str(static_cast<mlc_health_state_t>(static_cast<int>(state))); }
};

class Link
{
public:
    Link(const Config &cfg, Port port) : port_(std::move(port))
    {
        const mlc_port_t p = { &Link::c_tx, &Link::c_now, port_.lock ? &Link::c_lock : nullptr,
                               port_.unlock ? &Link::c_unlock : nullptr, this };
        h_ = mlc_handle_t{};
        status_ = (port_.tx && port_.now_ms) ? from_c(mlc_open(&h_, &cfg.c, &p)) : Status::Null;
    }
    ~Link() { (void)mlc_close(&h_); }

    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;
    Link(Link &&) = delete;
    Link &operator=(Link &&) = delete;

    /** Result of opening: Ok, or why the link is not usable. */
    Status status() const { return status_; }
    explicit operator bool() const { return status_ == Status::Ok; }

    Status send(const std::uint8_t *data, std::size_t len) { return from_c(mlc_send(&h_, data, len)); }
    template <typename Bytes>
    Status send(const Bytes &b)
    {
        return b.empty() ? Status::Arg : send(reinterpret_cast<const std::uint8_t *>(b.data()), b.size());
    }

    /** Oldest received message, or nothing when the queue is empty (or the link is not open). */
    std::optional<std::vector<std::uint8_t>> recv()
    {
        std::vector<std::uint8_t> m(MLC_MAX_MESSAGE);
        std::size_t n = 0U;
        if (mlc_recv(&h_, m.data(), m.size(), &n) != MLC_OK)
        {
            return std::nullopt;
        }
        m.resize(n);
        return m;
    }

    std::uint32_t send_space() { return mlc_send_space(&h_); }
    void rx_bytes(const std::uint8_t *data, std::size_t len) { mlc_rx_bytes(&h_, data, len); }
    template <typename Bytes>
    void rx_bytes(const Bytes &b) { rx_bytes(reinterpret_cast<const std::uint8_t *>(b.data()), b.size()); }
    void poll() { mlc_poll(&h_); }

    std::optional<mlc_stats_t> stats() const
    {
        mlc_stats_t s{};
        return (mlc_get_stats(&h_, &s) == MLC_OK) ? std::optional<mlc_stats_t>(s) : std::nullopt;
    }
    std::optional<Health> health() const
    {
        mlc_health_t r{};
        if (mlc_get_health(&h_, &r) != MLC_OK)
        {
            return std::nullopt;
        }
        return Health{ static_cast<Health::State>(static_cast<int>(r.state)), r };
    }
    std::optional<Config> config() const
    {
        Config c;
        return (mlc_get_config(&h_, &c.c) == MLC_OK) ? std::optional<Config>(c) : std::nullopt;
    }
    Status set_config(const Config &c) { return from_c(mlc_set_config(&h_, &c.c)); }
    Status reset_stats() { return from_c(mlc_reset_stats(&h_)); }

    /** The C handle, for calls the wrapper does not cover. */
    mlc_handle_t *c_handle() { return &h_; }

private:
    static void c_tx(void *ctx, const std::uint8_t *w, std::size_t n) { static_cast<Link *>(ctx)->port_.tx(w, n); }
    static std::uint32_t c_now(void *ctx) { return static_cast<Link *>(ctx)->port_.now_ms(); }
    static void c_lock(void *ctx) { static_cast<Link *>(ctx)->port_.lock(); }
    static void c_unlock(void *ctx) { static_cast<Link *>(ctx)->port_.unlock(); }

    Port         port_;
    mlc_handle_t h_{};
    Status       status_ = Status::State;
};

inline std::uint32_t version() { return mlc_version(); }

}  // namespace mlc

#endif /* MLC_HPP */
