/**
 * @file tests/unit/remote_ultra/test_audio_start.cpp
 * @brief Test src/remote_ultra/audio_start.cpp.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <future>
#include <memory>
#include <utility>
#include <vector>

// local includes
#include <src/remote_ultra/audio_start.h>

namespace {
  using remote_ultra::audio_start::open;

  /**
   * @brief Capture that tells when it is closed.
   */
  struct fake_mic_t: platf::mic_t {
    explicit fake_mic_t(std::shared_ptr<std::promise<void>> closed):
        closed {std::move(closed)} {
    }

    ~fake_mic_t() override {
      closed->set_value();
    }

    platf::capture_e sample(std::vector<float> &) override {
      return platf::capture_e::ok;
    }

    std::shared_ptr<std::promise<void>> closed;  ///< Set at the end.
  };
}  // namespace

TEST(AudioStartTest, GivesTheCaptureThatOpened) {
  EXPECT_NE(open([closed = std::make_shared<std::promise<void>>()]() {
    return std::make_unique<fake_mic_t>(closed);
  },
                 []() {
                   return false;
                 }),
            nullptr);
}

TEST(AudioStartTest, EndingStreamDoesNotWaitForACaptureThatHangs) {
  std::promise<void> answered;
  const auto closed = std::make_shared<std::promise<void>>();
  EXPECT_EQ(open([closed, answer = answered.get_future().share()]() {
    answer.wait();
    return std::make_unique<fake_mic_t>(closed);
  },
                 []() {
                   return true;
                 }),
            nullptr);
  answered.set_value();
  EXPECT_EQ(closed->get_future().wait_for(std::chrono::seconds {10}), std::future_status::ready) << "it stays open";
}
