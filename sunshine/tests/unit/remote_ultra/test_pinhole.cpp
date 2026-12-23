/**
 * @file tests/unit/remote_ultra/test_pinhole.cpp
 * @brief Test src/remote_ultra/pinhole.cpp against a router on the loopback interface.
 */
#include "../../tests_common.h"

// standard includes
#include <format>
#include <initializer_list>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio.hpp>

// local includes
#include <src/remote_ultra/reachability.h>

namespace asio = boost::asio;
namespace ip = boost::asio::ip;
using namespace remote_ultra::reachability;

namespace {
#ifdef __APPLE__
  constexpr auto CLIENT = "127.0.0.1";  // the only one that macOS has
#else
  constexpr auto CLIENT = "127.0.0.2";  // not the address the system would choose
#endif
  constexpr auto NOT_OURS = "192.0.2.1";

  /**
   * @brief Gives each command the next answer and remembers the last command.
   */
  class fake_router_t {
  public:
    struct answer_t {
      std::string status;
      std::string body;
    };

    fake_router_t(std::initializer_list<answer_t> answers):
        answers {answers} {
      next();
      thread = std::thread {[this]() {
        io.run();
      }};
    }

    ~fake_router_t() {
      stop();
    }

    /**
     * @brief Wait for the thread, after which `peer` and `request` can be read.
     */
    void stop() {
      io.stop();
      if (thread.joinable()) {
        thread.join();
      }
    }

    pinhole_t pinhole(const char *client, std::string id = {}) const {
      return {std::format("http://127.0.0.1:{}/ctl", acceptor.local_endpoint().port()), "urn:firewall:1", std::move(id), client};
    }

    std::string peer;
    std::string request;

  private:
    void next() {
      if (used == answers.size()) {
        return;
      }
      acceptor.async_accept(socket, [this](const boost::system::error_code &error) {
        if (error) {
          return;
        }
        peer = socket.remote_endpoint().address().to_string();
        request.clear();
        asio::async_read_until(socket, asio::dynamic_buffer(request), "</s:Envelope>", [this](const boost::system::error_code &, std::size_t) {
          const auto &[status, body] = answers[used++];
          boost::system::error_code ignored;
          asio::write(socket, asio::buffer(std::format("HTTP/1.1 {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", status, body.size(), body)), ignored);
          socket.close(ignored);
          next();
        });
      });
    }

    std::vector<answer_t> answers;
    std::size_t used = 0;
    asio::io_context io;
    ip::tcp::acceptor acceptor {io, {ip::make_address("127.0.0.1"), 0}};
    ip::tcp::socket socket {io};
    std::thread thread;
  };
}  // namespace

TEST(RemoteUltraPinhole, OpensFromTheAddressItLeadsTo) {
  fake_router_t router {{"200 OK", "<s:Body><u:AddPinholeResponse><UniqueID dt=\"ui2\"> 42</UniqueID></u:AddPinholeResponse></s:Body>"}};
  auto pinhole = router.pinhole(CLIENT);
  EXPECT_EQ(open_pinhole(pinhole, false, "192.0.2.2", "47998", "17", "3600"), 0);
  router.stop();

  EXPECT_EQ(pinhole.id, "42");
  EXPECT_EQ(router.peer, CLIENT);
  EXPECT_TRUE(router.request.starts_with("POST /ctl HTTP/1.1\r\n")) << router.request;
  EXPECT_NE(router.request.find("SOAPAction: \"urn:firewall:1#AddPinhole\"\r\n"), std::string::npos) << router.request;
  EXPECT_NE(router.request.find(std::format("<Protocol>17</Protocol><InternalPort>47998</InternalPort><InternalClient>{}</InternalClient><LeaseTime>3600</LeaseTime>", CLIENT)), std::string::npos) << router.request;
}

TEST(RemoteUltraPinhole, ReportsWhyTheRouterRefuses) {
  fake_router_t router {{"500 Internal Server Error", "<s:Fault><errorCode>606</errorCode></s:Fault>"}};
  auto pinhole = router.pinhole(CLIENT);
  EXPECT_EQ(open_pinhole(pinhole, false, "192.0.2.2", "47998", "17", "3600"), 606);
  EXPECT_EQ(pinhole.id, "");
}

TEST(RemoteUltraPinhole, FallsBackToTheAddressOfMiniupnpcWhenRefused) {
  fake_router_t router {{"500 Internal Server Error", "<errorCode>606</errorCode>"}, {"200 OK", "<u:AddPinholeResponse><UniqueID>42</UniqueID></u:AddPinholeResponse>"}};
  auto pinhole = router.pinhole(CLIENT);
  EXPECT_EQ(open_pinhole(pinhole, true, "192.0.2.2", "47998", "17", "3600"), 0);
  EXPECT_EQ(pinhole.client, "192.0.2.2");
  EXPECT_EQ(pinhole.id, "42");
}

TEST(RemoteUltraPinhole, NeverOpensFromAnotherAddress) {
  fake_router_t router {{"200 OK", "<UniqueID>42</UniqueID>"}};
  auto pinhole = router.pinhole(NOT_OURS);
  EXPECT_NE(open_pinhole(pinhole, false, "192.0.2.2", "47998", "17", "3600"), 0);
  router.stop();
  EXPECT_EQ(router.request, "");
}

TEST(RemoteUltraPinhole, ClosesFromTheAddressItLeadsTo) {
  fake_router_t router {{"200 OK", "<u:DeletePinholeResponse/>"}};
  EXPECT_EQ(close_pinhole(router.pinhole(CLIENT, "42")), 0);
  router.stop();
  EXPECT_EQ(router.peer, CLIENT);
  EXPECT_NE(router.request.find("<UniqueID>42</UniqueID>"), std::string::npos) << router.request;
}

TEST(RemoteUltraPinhole, ClosesFromAnotherAddressWhenItsOwnIsGone) {
  fake_router_t router {{"200 OK", "<u:DeletePinholeResponse/>"}};
  EXPECT_EQ(close_pinhole(router.pinhole(NOT_OURS, "42")), 0);
  router.stop();
  EXPECT_NE(router.request.find("<UniqueID>42</UniqueID>"), std::string::npos) << router.request;
}
