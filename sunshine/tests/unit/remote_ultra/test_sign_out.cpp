/**
 * @file tests/unit/remote_ultra/test_sign_out.cpp
 * @brief Test src/remote_ultra/sign_out.h.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <cstdint>

// local includes
#include <src/remote_ultra/sign_out.h>

namespace {
  using remote_ultra::access::level_e;
  using remote_ultra::sign_out::is_sign_out;
  using remote_ultra::sign_out::must_tell;

  // ENDSESSION_CLOSEAPP, ENDSESSION_CRITICAL and ENDSESSION_LOGOFF of winuser.h
  constexpr std::intptr_t close_app = 0x1;
  constexpr std::intptr_t critical = 0x40000000;
  constexpr std::intptr_t logoff = 0x80000000;
}  // namespace

TEST(SignOutTest, LogoffIsASignOut) {
  EXPECT_TRUE(is_sign_out(1, logoff));
  EXPECT_TRUE(is_sign_out(1, logoff | critical));
}

TEST(SignOutTest, ShutdownIsNotASignOut) {
  EXPECT_FALSE(is_sign_out(1, 0));
  EXPECT_FALSE(is_sign_out(1, critical));
}

TEST(SignOutTest, RequestToCloseIsNotASignOut) {
  EXPECT_FALSE(is_sign_out(1, close_app));
}

TEST(SignOutTest, CancelledLogoffIsNotASignOut) {
  EXPECT_FALSE(is_sign_out(0, logoff));
}

TEST(SignOutTest, ClientThatKnowsTheReasonIsTold) {
  EXPECT_TRUE(must_tell(true, true, level_e::full));
  EXPECT_TRUE(must_tell(true, true, level_e::view));
}

TEST(SignOutTest, OtherEndsOfTheHostAreNotTold) {
  EXPECT_FALSE(must_tell(false, true, level_e::full));
}

TEST(SignOutTest, StockClientIsNotTold) {
  EXPECT_FALSE(must_tell(true, false, level_e::full));
}

TEST(SignOutTest, ClientWithoutAccessIsNotTold) {
  EXPECT_FALSE(must_tell(true, true, level_e::none));
}
