/**
 * @file tests/unit/remote_ultra/test_stock_macos.mm
 * @brief Test src/remote_ultra/macos/stock.*.
 */
// test includes
#include "../../tests_common.h"

// platform includes
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

// local includes
#include <src/remote_ultra/macos/stock.h>

TEST(StockMacosTest, PortIsTakenOnlyWhileAProgramListensOnIt) {
  const int listener = socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(listener, 0);
  sockaddr_in address {};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof(address);
  ASSERT_EQ(bind(listener, reinterpret_cast<sockaddr *>(&address), size), 0);  // any free port
  ASSERT_EQ(getsockname(listener, reinterpret_cast<sockaddr *>(&address), &size), 0);
  const auto port = ntohs(address.sin_port);

  EXPECT_FALSE(remote_ultra::stock::is_port_taken(port));
  ASSERT_EQ(listen(listener, 1), 0);
  EXPECT_TRUE(remote_ultra::stock::is_port_taken(port));
  close(listener);
}
