// C++17 wrapper (mlc.hpp): two endpoints joined by in-memory pipes and a fake clock.
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>
#include <vector>

#include "mlc/mlc.hpp"

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); g_fail++; } } while (0)

namespace
{
std::uint32_t g_now = 0;

struct Wire
{
    std::deque<std::uint8_t> q;
    bool cut = false;
    void put(const std::uint8_t *p, std::size_t n) { if (!cut) { q.insert(q.end(), p, p + n); } }
    std::vector<std::uint8_t> take() { std::vector<std::uint8_t> v(q.begin(), q.end()); q.clear(); return v; }
};

struct Pair
{
    Wire ab, ba;
    int  locks = 0, unlocks = 0;
    mlc::Link a, b;
    explicit Pair(const mlc::Config &c)
        : a(c, mlc::Port{ [this](const std::uint8_t *p, std::size_t n) { ab.put(p, n); }, [] { return g_now; },
                          [this] { locks++; }, [this] { unlocks++; } }),
          b(c, mlc::Port{ [this](const std::uint8_t *p, std::size_t n) { ba.put(p, n); }, [] { return g_now; }, {}, {} })
    {
    }
    void run(std::uint32_t ms)
    {
        for (std::uint32_t i = 0; i < ms; i++)
        {
            g_now++;
            b.rx_bytes(ab.take());
            a.rx_bytes(ba.take());
            a.poll();
            b.poll();
        }
    }
};
}  // namespace

static void test_send_recv_and_raii()
{
    Pair p(mlc::Config{}.window(4));
    CHECK(p.a && p.b);
    CHECK(!p.b.recv().has_value());
    const std::string hello = "hello link";
    CHECK(p.a.send(hello) == mlc::Status::Ok);
    p.run(5);
    auto m = p.b.recv();
    CHECK(m.has_value() && std::string(m->begin(), m->end()) == hello);
    CHECK(p.a.send(std::vector<std::uint8_t>{}) == mlc::Status::Arg);
    CHECK(p.locks > 0 && p.locks == p.unlocks);                    // lambdas with captures as hooks
    CHECK(std::string(mlc::to_string(mlc::Status::NoSpace)) == "E_NOSPACE");
}

static void test_config_and_health()
{
    Pair p(mlc::Config{});
    auto c = p.a.config();
    CHECK(c && c->c.window == 8);
    CHECK(p.a.set_config(mlc::Config{}.window(17)) == mlc::Status::Arg);
    CHECK(p.a.set_config(mlc::Config{}.arq(mlc::Arq::SelectiveRepeat)) == mlc::Status::State);
    CHECK(p.a.set_config(mlc::Config{}.window(2)) == mlc::Status::Ok);
    CHECK(p.a.config()->c.window == 2);
    p.run(3000);
    CHECK(p.a.health()->state == mlc::Health::State::Up);           // keepalives
    p.ab.cut = p.ba.cut = true;
    p.run(2500);
    CHECK(p.a.health()->state == mlc::Health::State::Down);
    CHECK(std::string(p.a.health()->name()) == "DOWN");
    CHECK(p.a.stats()->link.tx_ctrl > 0);
}

static void test_open_errors()
{
    mlc::Config bad;
    bad.window(0);
    CHECK(bad.check() == mlc::Status::Arg);
    mlc::Link l(bad, mlc::Port{ [](const std::uint8_t *, std::size_t) {}, [] { return 0u; }, {}, {} });
    CHECK(!l && l.status() == mlc::Status::Arg);
    CHECK(l.send(std::string("x")) == mlc::Status::State);
    CHECK(!l.health().has_value());
    mlc::Link no_tx(mlc::Config{}, mlc::Port{});
    CHECK(no_tx.status() == mlc::Status::Null);
    CHECK(mlc::version() == MLC_API_VERSION);
}

int main()
{
    test_send_recv_and_raii();
    test_config_and_health();
    test_open_errors();
    std::printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? EXIT_FAILURE : EXIT_SUCCESS;
}
