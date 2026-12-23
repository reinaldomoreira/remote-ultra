/**
 * @file tests/unit/remote_ultra/test_gamepads_windows.cpp
 * @brief Tests of the virtual gamepad driver of a Windows host, and of the input that does not need it.
 */
// test includes
#include "../../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <array>
  #include <atomic>
  #include <chrono>
  #include <cstdlib>
  #include <functional>
  #include <memory>
  #include <semaphore>
  #include <string>
  #include <thread>
  #include <type_traits>
  #include <vector>

  // platform includes
  #include <Windows.h>
  // must come after Windows.h
  #include <SetupAPI.h>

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

INSTANTIATE_TEST_SUITE_P(Settings, UnavailableDriverTest, testing::Values("", "virtualhid", "all"));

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

TEST_F(WindowsGamepadsTest, ClicksThroughWindows) {
  config::input.mouse = true;
  auto input = platf::input();
  auto &context = platf::virtualhid::get_input_context(input);
  context.start_stream();
  ASSERT_TRUE(context.mouse);
  const auto held = [] {
    return (GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0;
  };

  platf::button_mouse(input, BUTTON_X2, false);
  const bool pressed = eventually(held);
  platf::button_mouse(input, BUTTON_X2, true);

  EXPECT_TRUE(pressed);
  EXPECT_TRUE(eventually([&] {
    return !held();
  }));
  context.stop_stream();
}

TEST(DriverSearchTest, WaitsAfterAFailureAndWarnsOnce) {
  remote_ultra::gamepads::driver_search_t search;
  const remote_ultra::gamepads::driver_search_t::time_point start {1h};
  EXPECT_TRUE(search.due(start));

  EXPECT_TRUE(search.failed(start));
  EXPECT_FALSE(search.due(start + 1s));
  EXPECT_TRUE(search.due(start + 10s));
  EXPECT_FALSE(search.failed(start + 10s));
}

TEST(DriverSearchTest, WarnsAgainAfterTheDriverWorked) {
  remote_ultra::gamepads::driver_search_t search;
  const remote_ultra::gamepads::driver_search_t::time_point start {1h};
  search.failed(start);

  search.found();

  EXPECT_TRUE(search.due(start));
  EXPECT_TRUE(search.failed(start));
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
   * @brief Plug in a gamepad of a client.
   */
  static int plug(platf::input_t &input, const int slot) {
    return platf::alloc_gamepad(input, {slot, static_cast<std::uint8_t>(slot)}, {LI_CTYPE_XBOX, 0, 0}, mail::man->queue<platf::gamepad_feedback_msg_t>("vigembus-test"));
  }

  /**
   * @brief Connect a client's gamepad to a host whose settings still name the other driver.
   *
   * @param profile Gamepad set in the settings.
   * @return Input that holds the gamepad in slot 0.
   */
  static platf::input_t connect(const char *profile) {
    config::input.controller = true;
    config::input.gamepad_driver = "virtualhid";
    config::input.gamepad = profile;
    remote_ultra::gamepads::use_available_driver();
    auto input = platf::input();
    EXPECT_EQ(plug(input, 0), 0);
    return input;
  }
};

/**
 * @brief Opens the DualShock 4 gamepads as a game does. XInput can't be used: Windows Server has no driver for it.
 */
class DualShock4Test: public VigembusTest {
protected:
  /**
   * @brief Paths of the DualShock 4 gamepads that Windows has started.
   */
  static std::vector<std::wstring> paths() {
    UINT count = 0;
    GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST));
    std::vector<RAWINPUTDEVICELIST> devices(count);
    count = GetRawInputDeviceList(devices.data(), &count, sizeof(RAWINPUTDEVICELIST));
    devices.resize(count == static_cast<UINT>(-1) ? 0 : count);  // fails when a device came between the two calls
    std::vector<std::wstring> found;
    for (const auto &device : devices) {
      RID_DEVICE_INFO info {.cbSize = sizeof(info)};
      UINT size = sizeof(info);
      std::array<wchar_t, 512> path {};
      UINT length = path.size();
      if (GetRawInputDeviceInfoW(device.hDevice, RIDI_DEVICEINFO, &info, &size) != static_cast<UINT>(-1) && info.dwType == RIM_TYPEHID && info.hid.dwVendorId == 0x054C && info.hid.dwProductId == 0x05C4 &&
          GetRawInputDeviceInfoW(device.hDevice, RIDI_DEVICENAME, path.data(), &length) != static_cast<UINT>(-1)) {
        found.emplace_back(path.data());
      }
    }
    return found;
  }

  /**
   * @brief One gamepad opened by a game.
   */
  class game_t {
  public:
    explicit game_t(const std::wstring &path):
        pad_ {CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr), CloseHandle},
        done_ {CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle} {}

    /**
     * @brief Read the next report.
     *
     * @return Bits of square, cross, circle and triangle, or 0 when nothing came.
     */
    int buttons() {
      std::array<std::uint8_t, 64> report {};
      return transfer(ReadFile, report) ? report[5] & 0xF0 : 0;
    }

    /**
     * @brief Set the strength of the large motor.
     */
    bool rumble(const std::uint8_t strength) {
      std::array<std::uint8_t, 32> report {0x05, 0xFF, 0, 0, 0, strength};
      return transfer(WriteFile, report);
    }

  private:
    template<class Function, class Report>
    bool transfer(Function function, Report &report) {
      OVERLAPPED io {};
      io.hEvent = done_.get();
      if (!function(pad_.get(), report.data(), static_cast<DWORD>(report.size()), nullptr, &io) && GetLastError() != ERROR_IO_PENDING) {
        return false;
      }
      if (WaitForSingleObject(done_.get(), 1000) != WAIT_OBJECT_0) {
        CancelIoEx(pad_.get(), &io);
      }
      DWORD size;
      return GetOverlappedResult(pad_.get(), &io, &size, TRUE);
    }

    std::unique_ptr<void, decltype(&CloseHandle)> pad_;
    std::unique_ptr<void, decltype(&CloseHandle)> done_;
  };

  /**
   * @brief Let every gamepad rumble, harder each time, until the stop.
   */
  static std::jthread rumbling_game() {
    return std::jthread {[](const std::stop_token &stopped) {
      for (std::uint8_t strength = 1; !stopped.stop_requested(); ++strength) {
        for (const auto &path : paths()) {
          game_t {path}.rumble(strength);
        }
        std::this_thread::sleep_for(1ms);
      }
    }};
  }

  static constexpr int CROSS = 0x20;
  static constexpr int CIRCLE = 0x40;
};

TEST_F(DualShock4Test, GameSeesTheButtonsOfTwoGamepads) {
  auto input = connect("ds4");
  ASSERT_EQ(plug(input, 1), 0);
  ASSERT_TRUE(eventually([] {
    return paths().size() == 2;
  }));
  const auto pressed = [&](const std::wstring &path) {
    game_t game {path};
    int buttons = 0;
    eventually([&] {
      platf::gamepad_update(input, 0, {platf::A, 0, 0, 0, 0, 0, 0});
      platf::gamepad_update(input, 1, {platf::B, 0, 0, 0, 0, 0, 0});
      buttons = game.buttons();
      return buttons != 0;
    });
    return buttons;
  };
  auto both = paths();
  if (pressed(both[0]) != CROSS) {
    std::swap(both[0], both[1]);
  }
  EXPECT_EQ(pressed(both[0]), CROSS);
  EXPECT_EQ(pressed(both[1]), CIRCLE);

  platf::free_gamepad(input, 0);

  EXPECT_TRUE(eventually([&] {
    return paths() == std::vector {both[1]};
  }));
  EXPECT_EQ(pressed(both[1]), CIRCLE);
}

TEST_F(DualShock4Test, RumbleOfAGameReachesTheClient) {
  const bool own_pool = !task_pool.running();
  if (own_pool) {
    task_pool.start(1);
  }
  {
    auto input = connect("ds4");
    const auto game = rumbling_game();
    const auto feedback = mail::man->queue<platf::gamepad_feedback_msg_t>("vigembus-test");
    bool rumbled = false;
    while (!rumbled) {
      const auto message = feedback->pop(10s);
      if (!message) {
        break;
      }
      rumbled = message->type == platf::gamepad_feedback_e::rumble && message->data.rumble.lowfreq != 0;
    }
    EXPECT_TRUE(rumbled);
  }
  if (own_pool) {
    task_pool.stop();
    task_pool.join();
  }
}

TEST_F(DualShock4Test, HostSurvivesUnpluggingWhileAGameRumbles) {
  const auto game = rumbling_game();
  for (int round = 0; round < 10; ++round) {
    auto input = connect("ds4");
    EXPECT_TRUE(eventually([] {
      return !paths().empty();
    })) << "round " << round;
    platf::free_gamepad(input, 0);
    // Unplugged before Windows has started it
    EXPECT_EQ(plug(input, 0), 0);
    platf::free_gamepad(input, 0);
  }
}

/**
 * @brief Listens to a gamepad without the rest of the host. The test hangs if the listener doesn't end.
 */
class ListenerTest: public DualShock4Test {
protected:
  void listen_to(PVIGEM_TARGET target, const bool wait_for_rumble) {
    const std::unique_ptr<std::remove_pointer_t<PVIGEM_CLIENT>, decltype(&vigem_free)> client {vigem_alloc(), vigem_free};
    ASSERT_TRUE(VIGEM_SUCCESS(vigem_connect(client.get())));
    ASSERT_TRUE(VIGEM_SUCCESS(vigem_target_add(client.get(), target)));
    std::binary_semaphore heard {0};
    std::atomic_flag first;
    {
      const auto listener = remote_ultra::gamepads::listen(target, [&](const auto &output) {
        if (output.large_motor != 0 && !first.test_and_set()) {
          heard.release();
        }
      });
      if (wait_for_rumble) {
        EXPECT_TRUE(heard.try_acquire_for(10s));
      }
    }
    EXPECT_TRUE(VIGEM_SUCCESS(vigem_target_remove(client.get(), target)));
    vigem_disconnect(client.get());
    vigem_target_free(target);
  }
};

TEST_F(ListenerTest, EndsWhileAGameRumbles) {
  const auto game = rumbling_game();
  for (int round = 0; round < 20; ++round) {
    listen_to(vigem_target_ds4_alloc(), round % 2 == 0);
  }
}

TEST_F(ListenerTest, EndsWhenNoProgramUsesTheGamepad) {
  for (int round = 0; round < 5; ++round) {
    listen_to(vigem_target_x360_alloc(), false);
  }
}

TEST_F(VigembusTest, WindowsListsAnXbox360Gamepad) {
  auto input = connect("xseries");

  EXPECT_TRUE(eventually([] {
    const auto devices = SetupDiGetClassDevsW(nullptr, L"USB\\VID_045E&PID_028E", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    SP_DEVINFO_DATA device {.cbSize = sizeof(device)};
    const bool listed = SetupDiEnumDeviceInfo(devices, 0, &device);
    SetupDiDestroyDeviceInfoList(devices);
    return listed;
  }));
}
#endif
