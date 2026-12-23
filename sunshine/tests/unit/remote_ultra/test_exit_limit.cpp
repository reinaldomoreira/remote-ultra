/**
 * @file tests/unit/remote_ultra/test_exit_limit.cpp
 * @brief Test src/remote_ultra/exit_limit.h.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <future>
#include <memory>
#include <optional>

// local includes
#include <src/remote_ultra/exit_limit.h>

TEST(ExitLimitTest, EndsAHostThatIsStillClosing) {
  auto shutdown = std::make_shared<safe::event_t<bool>>();
  std::promise<void> forced;
  remote_ultra::exit_limit_t limit {shutdown, 0ms, [&forced]() {
                                      forced.set_value();
                                    }};

  shutdown->raise(true);

  EXPECT_EQ(forced.get_future().wait_for(10s), std::future_status::ready);
}

TEST(ExitLimitTest, LeavesAClosedHostAlone) {
  auto shutdown = std::make_shared<safe::event_t<bool>>();
  bool forced = false;
  std::promise<void> thread_ended;
  // Destroyed with the function that holds it, so when the thread ends
  std::shared_ptr<void> token {&forced, [&thread_ended](void *) {
                                 thread_ended.set_value();
                               }};
  std::optional<remote_ultra::exit_limit_t> limit;
  limit.emplace(shutdown, 1h, [&forced, token = std::move(token)]() {
    forced = true;
  });

  shutdown->raise(true);
  limit.reset();

  ASSERT_EQ(thread_ended.get_future().wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(forced);
}

TEST(ExitLimitTest, WaitsForTheShutdown) {
  auto shutdown = std::make_shared<safe::event_t<bool>>();
  bool forced = false;
  std::promise<void> thread_ended;
  // Destroyed with the function that holds it, so when the thread ends
  std::shared_ptr<void> token {&forced, [&thread_ended](void *) {
                                 thread_ended.set_value();
                               }};
  std::optional<remote_ultra::exit_limit_t> limit;
  limit.emplace(shutdown, 0ms, [&forced, token = std::move(token)]() {
    forced = true;
  });

  limit.reset();
  shutdown->raise(true);

  ASSERT_EQ(thread_ended.get_future().wait_for(10s), std::future_status::ready);
  EXPECT_FALSE(forced);
}
