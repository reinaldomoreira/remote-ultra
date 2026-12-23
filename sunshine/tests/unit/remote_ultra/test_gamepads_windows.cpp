/**
 * @file tests/unit/remote_ultra/test_gamepads_windows.cpp
 * @brief Tests of the virtual gamepad driver of a Windows host, and of the input that does not need it.
 */
// test includes
#include "../../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <algorithm>
  #include <chrono>
  #include <cstdlib>
  #include <functional>
  #include <memory>
  #include <thread>
  #include <type_traits>
  #include <vector>

  // platform includes
  #include <Windows.h>
  #include <Xinput.h>

  // lib includes
  #include <libvirtualhid/license.hpp>
  #include <ViGEm/Client.h>

  // local includes
  #include <src/config.h>
  #include <src/globals.h>
  #include <src/platform/common.h>
  #include <src/platform/virtualhid_input.h>
  #include <src/remote_ultra/windows/gamepads.h>

using namespace std::literals;

namespace {
  class WindowsGamepadsTest: public testing::Test {
  protected:
    void TearDown() override {
      config::input = saved_;
    }

    /**
     * @brief Wait until Windows shows the state that an input should cause.
     */
    static bool eventually(const std::function<bool()> &reached) {
      for (const auto deadline = std::chrono::steady_clock::now() + 10s; std::chrono::steady_clock::now() < deadline;) {
        if (reached()) {
          return true;
        }
        std::this_thread::sleep_for(20ms);
      }
      return false;
    }

  private:
    config::input_t saved_ = config::input;
  };

  class UnavailableDriverTest: public WindowsGamepadsTest, public testing::WithParamInterface<const char *> {};
}  // namespace

TEST_P(UnavailableDriverTest, BecomesVigembus) {
  config::input.gamepad_driver = GetParam();
  config::input.gamepad = "ds5";

  remote_ultra::gamepads::use_available_driver();

  EXPECT_EQ(config::input.gamepad_driver, "vigembus");
  EXPECT_EQ(config::input.gamepad, "auto");
}

INSTANTIATE_TEST_SUITE_P(Settings, UnavailableDriverTest, testing::Values("virtualhid", "all"));

TEST_F(WindowsGamepadsTest, KeepsAProfileThatVigembusHas) {
  config::input.gamepad_driver = "virtualhid";
  config::input.gamepad = "ds4";

  remote_ultra::gamepads::use_available_driver();

  EXPECT_EQ(config::input.gamepad, "ds4");
}

TEST_F(WindowsGamepadsTest, LeavesGamepadsOff) {
  config::input.gamepad_driver = "none";

  remote_ultra::gamepads::use_available_driver();

  EXPECT_EQ(config::input.gamepad_driver, "none");
}

TEST_F(WindowsGamepadsTest, BuildHasNoDriverOfItsOwn) {
  const platf::virtualhid::input_context_t context;
  ASSERT_TRUE(context.runtime);

  EXPECT_FALSE(context.runtime->capabilities().supports_gamepad);
  EXPECT_FALSE(lvh::get_license_status().status.ok());
}

TEST_F(WindowsGamepadsTest, TypesThroughWindows) {
  config::input.keyboard = true;
  auto input = platf::input();
  auto &context = platf::virtualhid::get_input_context(input);
  context.start_stream();
  ASSERT_TRUE(context.keyboard);
  const auto held = [] {
    return (GetAsyncKeyState(VK_F24) & 0x8000) != 0;
  };

  platf::keyboard_update(input, VK_F24, false, 0);
  const bool pressed = eventually(held);
  platf::keyboard_update(input, VK_F24, true, 0);

  EXPECT_TRUE(pressed);
  EXPECT_TRUE(eventually([&] {
    return !held();
  }));
  context.stop_stream();
}

/**
 * @brief Creates gamepads through the real driver, as a stream does.
 */
class VigembusTest: public WindowsGamepadsTest {
protected:
  void SetUp() override {
    const std::unique_ptr<std::remove_pointer_t<PVIGEM_CLIENT>, decltype(&vigem_free)> client {vigem_alloc(), vigem_free};
    if (!VIGEM_SUCCESS(vigem_connect(client.get()))) {
      // CI installs the driver and sets this, so that these tests can't skip there.
      ASSERT_EQ(std::getenv("REMOTE_ULTRA_TEST_VIGEMBUS"), nullptr) << "ViGEmBus does not answer";
      GTEST_SKIP() << "ViGEmBus is not installed";
    }
    vigem_disconnect(client.get());
  }

  /**
   * @brief Connect a client's gamepad to a host whose settings still name the other driver.
   *
   * @param profile Gamepad set in the settings.
   * @return Input that holds the gamepad in slot 0.
   */
  static platf::input_t &connect(const char *profile) {
    config::input.controller = true;
    config::input.gamepad_driver = "virtualhid";
    config::input.gamepad = profile;
    remote_ultra::gamepads::use_available_driver();
    // Never destroyed: a late rumble callback of the driver still uses it.
    auto &input = *new platf::input_t {platf::input()};
    EXPECT_EQ(platf::alloc_gamepad(input, {0, 0}, {LI_CTYPE_XBOX, 0, 0}, mail::man->queue<platf::gamepad_feedback_msg_t>("vigembus-test")), 0);
    return input;
  }
};

TEST_F(VigembusTest, GameSeesTheButtonsOfAnXbox360Gamepad) {
  const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> xinput {LoadLibraryW(L"xinput1_4.dll"), FreeLibrary};
  ASSERT_TRUE(xinput);
  const auto get_state = reinterpret_cast<decltype(&XInputGetState)>(GetProcAddress(xinput.get(), "XInputGetState"));
  ASSERT_TRUE(get_state);
  const auto held = [&] {
    for (DWORD user = 0; user < XUSER_MAX_COUNT; ++user) {
      if (XINPUT_STATE state {}; get_state(user, &state) == ERROR_SUCCESS && state.Gamepad.wButtons == (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_RIGHT_THUMB)) {
        return true;
      }
    }
    return false;
  };

  auto &input = connect("xseries");

  EXPECT_TRUE(eventually([&] {
    platf::gamepad_update(input, 0, {platf::A | platf::DPAD_LEFT | platf::RIGHT_STICK, 0, 0, 0, 0, 0, 0});
    return held();
  }));
  platf::free_gamepad(input, 0);
  EXPECT_TRUE(eventually([&] {
    return !held();
  }));
}

TEST_F(VigembusTest, WindowsListsADualShock4) {
  const auto listed = [] {
    UINT count = 0;
    GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST));
    std::vector<RAWINPUTDEVICELIST> devices(count);
    count = GetRawInputDeviceList(devices.data(), &count, sizeof(RAWINPUTDEVICELIST));
    if (count == static_cast<UINT>(-1)) {
      return false;  // a device came between the two calls
    }
    devices.resize(count);
    return std::ranges::any_of(devices, [](const auto &device) {
      RID_DEVICE_INFO info {.cbSize = sizeof(info)};
      UINT size = sizeof(info);
      return GetRawInputDeviceInfoW(device.hDevice, RIDI_DEVICEINFO, &info, &size) != static_cast<UINT>(-1) &&
             info.dwType == RIM_TYPEHID && info.hid.dwVendorId == 0x054C && info.hid.dwProductId == 0x05C4;
    });
  };

  auto &input = connect("ds4");

  EXPECT_TRUE(eventually(listed));
  platf::free_gamepad(input, 0);
}
#endif
