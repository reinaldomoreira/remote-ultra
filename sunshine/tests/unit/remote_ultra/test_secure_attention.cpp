/**
 * @file tests/unit/remote_ultra/test_secure_attention.cpp
 * @brief Test src/remote_ultra/secure_attention.cpp.
 */
// test includes
#include "https_test.h"

// standard includes
#include <optional>
#include <string>
#include <tuple>

// local includes
#include <src/config.h>
#include <src/remote_ultra/secure_attention.h>
#include <src/remote_ultra/stream_access.h>
#include <src/utility.h>

#ifdef _WIN32
  #include <Windows.h>
#endif

namespace {
  using namespace remote_ultra::secure_attention;
  using remote_ultra::access::level_e;

  /**
   * @brief A host that counts how often it pressed the keys.
   */
  struct SecureAttentionTest: HttpsTest {
    std::shared_ptr<void> mount_on(server_t &server) override {
      mount(
        server,
        [this]() {
          return available;
        },
        [this]() {
          ++pressed;
          return true;
        }
      );
      return nullptr;
    }

    /**
     * @brief Start a stream of client "a".
     * @param running Whether it runs already.
     * @return Guard that ends it.
     */
    std::shared_ptr<void> start_stream(bool running = true) {
      return remote_ultra::stream_access::track(
        [running]() {
          return running;
        },
        key,
        cert_of("a")
      );
    }

    /**
     * @brief Ask for Ctrl+Alt+Del with the token of the stream.
     * @return Status of the answer.
     */
    std::string ask() {
      std::string status;
      const auto token = remote_ultra::stream_access::session_token(key);
      client_for(token).request("POST", "/remote-ultra/ctrl-alt-del", "", {{"X-Remote-Ultra-Session", token}}, [&status](auto response, const auto &ec) {
        status = ec ? ec.message() : response->status_code.substr(0, 3);
      });
      run_until([&status]() {
        return !status.empty();
      });
      return status;
    }

    bool available = true;  ///< Whether the host can press the keys.
    int pressed = 0;  ///< Times it did.
    const crypto::aes_t key = crypto::aes_t(16, 1);  ///< Key of the stream.
  };

  struct SecureAttentionPolicyTest: testing::TestWithParam<std::tuple<bool, std::optional<std::uint32_t>, bool, policy_action_e>> {};
}  // namespace

TEST_F(SecureAttentionTest, FullAccessPressesTheKeysOnce) {
  const auto stream = start_stream();
  EXPECT_EQ(ask(), "204");
  EXPECT_EQ(pressed, 1);
}

TEST_F(SecureAttentionTest, LimitedGuestsAreForbidden) {
  const auto stream = start_stream();
  for (const auto level : {level_e::view, level_e::gamepad}) {
    remote_ultra::access::sync({{cert_of("a"), "", "", true, {level}}});
    EXPECT_EQ(ask(), "403") << remote_ultra::access::to_string(level);
  }
  EXPECT_EQ(pressed, 0);
}

TEST_F(SecureAttentionTest, ExpiredGuestIsForbidden) {
  const auto stream = start_stream();
  remote_ultra::access::sync({{cert_of("a"), "", "", true, {level_e::full, 1, 2}}});
  // The server may also refuse the connection of an expired client before it reads the request.
  EXPECT_NE(ask(), "204");
  EXPECT_EQ(pressed, 0);
}

TEST_F(SecureAttentionTest, ClientWithoutARunningStreamIsForbidden) {
  EXPECT_EQ(ask(), "403");
  const auto stream = start_stream(false);
  EXPECT_EQ(ask(), "403");
  EXPECT_EQ(pressed, 0);
}

TEST_F(SecureAttentionTest, TokenOfAnotherClientsStreamIsForbidden) {
  const auto stream = start_stream();
  sender = "b";
  EXPECT_EQ(ask(), "403");
  EXPECT_EQ(pressed, 0);
}

TEST_F(SecureAttentionTest, HostWithoutKeyboardInputForbidsIt) {
  const auto restore = util::fail_guard([keyboard = config::input.keyboard]() {
    config::input.keyboard = keyboard;
  });
  config::input.keyboard = false;
  const auto stream = start_stream();
  EXPECT_EQ(ask(), "403");
  EXPECT_EQ(pressed, 0);
}

TEST_F(SecureAttentionTest, HostThatCannotPressThemSaysSo) {
  available = false;
  const auto stream = start_stream();
  EXPECT_EQ(ask(), "501");
  EXPECT_EQ(pressed, 0);
}

TEST(SecureAttentionSupportTest, IsNotReportedOutsideOurService) {
  const auto restore = util::fail_guard([option = config::input.ctrl_alt_del]() {
    config::input.ctrl_alt_del = option;
  });
  config::input.ctrl_alt_del = true;
  EXPECT_FALSE(is_available());
}

TEST_P(SecureAttentionPolicyTest, DecidesWhatToDo) {
  const auto &[wanted, policy, ours, action] = GetParam();
  EXPECT_EQ(decide(wanted, policy, ours), action);
}

INSTANTIATE_TEST_SUITE_P(
  All,
  SecureAttentionPolicyTest,
  testing::Values(
    std::tuple {true, std::nullopt, false, policy_action_e::write},
    std::tuple {true, std::nullopt, true, policy_action_e::write},  // somebody removed it
    std::tuple {true, 3u, true, policy_action_e::keep},
    std::tuple {true, 1u, true, policy_action_e::forget},  // changed since, and still suffices
    std::tuple {true, 1u, false, policy_action_e::keep},  // the administrator's, which suffices
    std::tuple {true, 3u, false, policy_action_e::keep},
    std::tuple {true, 0u, false, policy_action_e::keep},  // forbidden
    std::tuple {true, 2u, false, policy_action_e::keep},
    std::tuple {true, 0u, true, policy_action_e::forget},
    std::tuple {false, std::nullopt, false, policy_action_e::keep},
    std::tuple {false, 1u, false, policy_action_e::keep},
    std::tuple {false, 3u, false, policy_action_e::keep},
    std::tuple {false, 3u, true, policy_action_e::remove},
    std::tuple {false, 1u, true, policy_action_e::forget},
    std::tuple {false, std::nullopt, true, policy_action_e::forget}
  )
);

TEST(SecureAttentionPolicyValueTest, OnlyTheValuesWithServicesAllowThem) {
  EXPECT_FALSE(allows_services(std::nullopt));
  EXPECT_FALSE(allows_services(0));
  EXPECT_TRUE(allows_services(1));
  EXPECT_FALSE(allows_services(2));
  EXPECT_TRUE(allows_services(3));
}

#ifdef _WIN32
// In a key of the test's own, which stands for HKEY_LOCAL_MACHINE.
TEST(SecureAttentionRegistryTest, PolicyIsWrittenAndRestored) {
  constexpr auto root = L"Software\\remote-ultra-policy-test";
  constexpr auto key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
  HKEY fake = nullptr;
  RegDeleteTreeW(HKEY_CURRENT_USER, root);
  ASSERT_EQ(RegCreateKeyExW(HKEY_CURRENT_USER, root, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &fake, nullptr), ERROR_SUCCESS);
  const auto restore = util::fail_guard([fake]() {
    RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
    RegCloseKey(fake);
    RegDeleteTreeW(HKEY_CURRENT_USER, root);
  });
  ASSERT_EQ(RegOverridePredefKey(HKEY_LOCAL_MACHINE, fake), ERROR_SUCCESS);
  const auto policy = []() -> std::optional<DWORD> {
    DWORD value = 0;
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, L"SoftwareSASGeneration", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS ? std::optional {value} : std::nullopt;
  };

  apply_policy(false);
  EXPECT_EQ(policy(), std::nullopt);
  apply_policy(true);
  EXPECT_EQ(policy(), 3u);
  apply_policy(false);
  EXPECT_EQ(policy(), std::nullopt);
}
#endif
