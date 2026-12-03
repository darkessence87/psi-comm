
#include "psi/test/psi_mock.h"

#include <map>
#include <queue>

#include "psi/comm/SafeCaller.h"

using namespace psi::comm;
using namespace psi::test;

struct Server {
    using Func = std::function<void()>;

    void request(Func &&callback)
    {
        m_callbacks.emplace(callback);
    }

    void processRequests()
    {
        while (!m_callbacks.empty()) {
            auto callback = m_callbacks.front();
            m_callbacks.pop();
            callback();
        }
    }

    std::queue<Func> m_callbacks;
};

struct Client final {
    using ClientCallback = std::function<void()>;

    Client(Server &server)
        : m_server(server)
        , m_callerGuard(reinterpret_cast<size_t>(this))
    {
    }

    void foo(ClientCallback cb)
    {
        auto fallback = []() { std::cout << "failed callback" << std::endl; };

        m_server.request(m_callerGuard.invoke(
            [cb]() {
                ++m_calledTimes;
                cb();
            },
            fallback,
            "TestRequest"));
    }

    void goo(ClientCallback cb)
    {
        m_server.request(m_callerGuard.invoke([cb]() {
            ++m_calledTimes;
            cb();
        }));
    }

    static int fooCallbackCalled()
    {
        return m_calledTimes;
    }

private:
    static int m_calledTimes;
    Server &m_server;

    SafeCaller m_callerGuard;
};

int Client::m_calledTimes = 0;

struct ClientHolder {
    int createClient(Server &server)
    {
        m_clients[++m_clientIdCounter] = std::make_shared<Client>(server);
        return m_clientIdCounter;
    }

    std::shared_ptr<Client> findClient(int clientId)
    {
        if (auto itr = m_clients.find(clientId); itr != m_clients.end()) {
            return itr->second;
        }

        return nullptr;
    }

    void deleteClient(int clientId)
    {
        if (auto itr = m_clients.find(clientId); itr != m_clients.end()) {
            m_clients.erase(itr);
        }
    }

private:
    std::map<int, std::shared_ptr<Client>> m_clients;
    int m_clientIdCounter = 0;
};

TEST(SafeCaller_Tests, TestRawPointer)
{
    Server s;

    Client *heapClient = new Client(s);
    heapClient->foo([]() {});
    heapClient->foo([]() {});
    heapClient->goo([]() {});
    delete heapClient;
    heapClient = nullptr;

    s.processRequests();

    EXPECT_EQ(Client::fooCallbackCalled(), 0);
}

TEST(SafeCaller_Tests, TestSharedPointer)
{
    Server s;

    {
        std::shared_ptr<Client> heapClient = std::make_shared<Client>(s);
        heapClient->foo([]() {});
        heapClient->foo([]() {});
        heapClient->goo([]() {});
    }

    s.processRequests();

    EXPECT_EQ(Client::fooCallbackCalled(), 0);
}

TEST(SafeCaller_Tests, TestSharedPointerArrays)
{
    ClientHolder clients;
    Server s;

    const int clientId1 = clients.createClient(s);
    {
        if (auto heapClient = clients.findClient(clientId1)) {
            heapClient->foo([]() {});
            heapClient->foo([]() {});
            heapClient->foo(std::bind(&ClientHolder::deleteClient, std::ref(clients), clientId1));
            heapClient->foo([]() {});
            heapClient->foo([]() {});
            heapClient->goo([]() {});
        }
    }

    s.processRequests();

    EXPECT_EQ(Client::fooCallbackCalled(), 3);
}

TEST(SafeCaller_Tests, address_is_hex_of_the_caller)
{
    SafeCaller caller(size_t(0xABCD));
    const auto addr = caller.address();
    EXPECT_EQ(addr.substr(0, 2), std::string("0x"));
    EXPECT_TRUE(addr.find("abcd") != std::string::npos || addr.find("ABCD") != std::string::npos);
}

TEST(SafeCaller_Tests, release_blocks_calls_wrapped_before_and_after)
{
    SafeCaller caller(size_t(0x1000));

    int called = 0;
    int fallbacks = 0;
    auto before = caller.invoke([&]() { ++called; }, [&]() { ++fallbacks; });

    caller.release();
    EXPECT_EQ(caller.address(), std::string("[removed]"));

    // Wrapped before release: the guard is gone, so the fallback runs instead.
    before();
    EXPECT_EQ(called, 0);
    EXPECT_EQ(fallbacks, 1);

    // Wrapped after release: no guard at all, no fallback → only the "[removed]" log line.
    auto after = caller.invoke([&]() { ++called; });
    after();
    EXPECT_EQ(called, 0);

    // A second release is a no-op.
    caller.release();
    EXPECT_EQ(caller.address(), std::string("[removed]"));
}

TEST(SafeCaller_Tests, invoke_forwards_arguments)
{
    SafeCaller caller(size_t(0x2000));
    int sum = 0;
    auto fn = caller.invoke([&](int a, int b) { sum = a + b; });
    fn(2, 3);
    EXPECT_EQ(sum, 5);
}
