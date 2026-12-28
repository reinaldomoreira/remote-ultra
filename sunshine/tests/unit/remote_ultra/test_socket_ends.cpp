/**
 * @file tests/unit/remote_ultra/test_socket_ends.cpp
 * @brief Test src/remote_ultra/socket_ends.h and the RTSP requests that use it.
 */
// local includes
// Before the test helpers, as in test_rtsp.cpp: their atomic includes must not come first inside C linkage.
#include <src/compat/moonlight.h>

// test includes
#include "../../tests_common.h"

// standard includes
#include <format>
#include <string>
#include <utility>

// lib includes
#include <boost/asio.hpp>
extern "C" {
#include <moonlight-common-c/src/Rtsp.h>
}

// local includes
#include <src/remote_ultra/socket_ends.h>
#include <src/rtsp.h>

namespace rtsp_stream {
  class rtsp_server_t;
  void free_msg(PRTSP_MESSAGE message);
  using msg_t = util::safe_ptr<RTSP_MESSAGE, &free_msg>;
  void cmd_describe(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);
  void cmd_announce(rtsp_server_t *server, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);
}  // namespace rtsp_stream

namespace {
  using boost::asio::ip::tcp;

  rtsp_stream::msg_t parse(std::string text) {
    rtsp_stream::msg_t request {new RTSP_MESSAGE {}};
    EXPECT_EQ(parseRtspMessage(request.get(), text.data(), static_cast<int>(text.size())), RTSP_ERROR_SUCCESS);
    return request;
  }

  TEST(SocketEndsTest, AConnectionHasBoth) {
    boost::asio::io_context context;
    tcp::acceptor acceptor {context, {boost::asio::ip::address_v4::loopback(), 0}};
    tcp::socket client {context};
    client.connect(acceptor.local_endpoint());
    const auto ends = remote_ultra::socket_ends(acceptor.accept());
    ASSERT_TRUE(ends);
    EXPECT_TRUE(ends->remote.address().is_loopback());
    EXPECT_TRUE(ends->local.is_loopback());
  }

  TEST(SocketEndsTest, AClosedSocketHasNone) {
    boost::asio::io_context context;
    EXPECT_FALSE(remote_ultra::socket_ends(tcp::socket {context}));
  }

  TEST(SocketEndsTest, DescribeOnAClosedSocketIsDropped) {
    boost::asio::io_context context;
    tcp::socket closed {context};
    rtsp_stream::launch_session_t session {};
    EXPECT_NO_THROW(rtsp_stream::cmd_describe(nullptr, closed, session, rtsp_stream::msg_t {new RTSP_MESSAGE {}}));
  }

  TEST(SocketEndsTest, AnnounceOnAClosedSocketStartsNothing) {
    boost::asio::io_context context;
    tcp::socket closed {context};
    rtsp_stream::launch_session_t session {};
    const std::string sdp =
      "a=x-nv-audio.surround.numChannels:2\r\n"
      "a=x-nv-audio.surround.channelMask:3\r\n"
      "a=x-nv-audio.surround.AudioQuality:0\r\n"
      "a=x-nv-video[0].packetSize:1024\r\n"
      "a=x-nv-video[0].clientViewportWd:1280\r\n"
      "a=x-nv-video[0].clientViewportHt:720\r\n"
      "a=x-nv-video[0].maxFPS:60\r\n"
      "a=x-nv-vqos[0].bw.maximumBitrateKbps:3000\r\n"
      "a=x-nv-video[0].videoEncoderSlicesPerFrame:1\r\n"
      "a=x-nv-video[0].maxNumReferenceFrames:1\r\n";
    auto request = parse(std::format("ANNOUNCE rtsp://localhost RTSP/1.0\r\nCSeq: 42\r\nContent-Length: {}\r\n\r\n{}", sdp.size(), sdp));
    // Without a server, starting a stream would crash the test.
    EXPECT_NO_THROW(rtsp_stream::cmd_announce(nullptr, closed, session, std::move(request)));
  }
}  // namespace
