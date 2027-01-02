/**
 * @file tests/unit/remote_ultra/test_virtual_display_windows.cpp
 * @brief Test the pure parts of src/remote_ultra/windows/virtual_display_windows.cpp.
 */
#ifdef _WIN32
  // test includes
  #include "../../tests_common.h"

  // local includes
  #include <src/remote_ultra/windows/virtual_display_windows.h>

using namespace remote_ultra::virtual_display;

namespace {
  request_t request(int width, int height, int refresh_mhz) {
    return {.id = 1, .width = width, .height = height, .refresh_mhz = refresh_mhz, .hdr = false, .primary = false};
  }
}  // namespace

TEST(VirtualDisplayWindowsModes, WholeRateIsListedOnce) {
  const std::vector requests {request(1920, 1080, 60000)};
  EXPECT_EQ(driver_modes(requests), (std::vector<driver_mode_t> {{1920, 1080, 60000}}));
}

TEST(VirtualDisplayWindowsModes, FractionalRateComesWithTheRoundedOne) {
  const std::vector requests {request(3840, 2160, 59940)};
  EXPECT_EQ(driver_modes(requests), (std::vector<driver_mode_t> {{3840, 2160, 59940}, {3840, 2160, 60000}}));
}

TEST(VirtualDisplayWindowsModes, RoundedRateIsNeverZero) {
  const std::vector requests {request(1280, 720, 400)};
  EXPECT_EQ(driver_modes(requests), (std::vector<driver_mode_t> {{1280, 720, 400}, {1280, 720, 1000}}));
}

TEST(VirtualDisplayWindowsModes, MonitorsShareASortedListWithoutDuplicates) {
  const std::vector requests {request(2560, 1440, 120000), request(1280, 720, 60000), request(2560, 1440, 120000)};
  EXPECT_EQ(driver_modes(requests), (std::vector<driver_mode_t> {{1280, 720, 60000}, {2560, 1440, 120000}}));
}

TEST(VirtualDisplayWindowsSettings, HasTheCountAndEveryMode) {
  const std::vector<driver_mode_t> modes {{1920, 1080, 60000}, {2560, 1440, 59940}};
  const auto xml = driver_settings(2, modes, "");
  EXPECT_NE(xml.find("<count>2</count>"), std::string::npos);
  EXPECT_NE(xml.find("<resolution><width>1920</width><height>1080</height><refresh_rate>60.000</refresh_rate></resolution>"), std::string::npos);
  EXPECT_NE(xml.find("<resolution><width>2560</width><height>1440</height><refresh_rate>59.940</refresh_rate></resolution>"), std::string::npos);
}

TEST(VirtualDisplayWindowsSettings, RateKeepsItsLeadingZeros) {
  const std::vector<driver_mode_t> modes {{1920, 1080, 60005}};
  EXPECT_NE(driver_settings(1, modes, "").find("<refresh_rate>60.005</refresh_rate>"), std::string::npos);
}

TEST(VirtualDisplayWindowsSettings, NoGpuLetsTheDriverChoose) {
  EXPECT_NE(driver_settings(1, {}, "").find("<friendlyname>default</friendlyname>"), std::string::npos);
}

TEST(VirtualDisplayWindowsSettings, GpuNameIsEscaped) {
  EXPECT_NE(driver_settings(1, {}, "A&B <C>").find("<friendlyname>A&amp;B &lt;C></friendlyname>"), std::string::npos);
}

TEST(VirtualDisplayWindowsTopology, RemovesMonitorsAndTheGroupsTheyLeaveEmpty) {
  const display_device::ActiveTopology topology {{"physical", "virtual1"}, {"virtual2"}, {"other"}};
  EXPECT_EQ(without(topology, {"virtual1", "virtual2"}), (display_device::ActiveTopology {{"physical"}, {"other"}}));
}

TEST(VirtualDisplayWindowsTopology, KeepsMirroredScreensTogether) {
  const display_device::ActiveTopology topology {{"a", "b"}};
  EXPECT_EQ(without(topology, {"virtual"}), topology);
}

namespace {
  display_device::EnumeratedDevice device(const std::string &id, const bool on, const bool ours = false) {
    display_device::EnumeratedDevice device {};
    device.m_device_id = id;
    if (on) {
      device.m_display_name = "display of " + id;
      device.m_info.emplace();
    }
    if (ours) {
      device.m_edid.emplace();
      device.m_edid->m_manufacturer_id = "MTT";
      device.m_edid->m_product_code = "1337";
    }
    return device;
  }
}  // namespace

TEST(VirtualDisplayWindowsTopology, LeavesOutUnpluggedScreens) {
  const display_device::ActiveTopology topology {{"panel", "unplugged"}, {"gone"}};
  EXPECT_EQ(connected(topology, {device("panel", true)}), (display_device::ActiveTopology {{"panel"}}));
}

TEST(VirtualDisplayWindowsTopology, KeepsConnectedScreensThatAreOff) {
  const display_device::ActiveTopology topology {{"panel"}};
  EXPECT_EQ(connected(topology, {device("panel", false)}), topology);
}

TEST(VirtualDisplayWindowsScreens, ListsPhysicalScreensOnly) {
  const auto screens = physical_screens({{"panel"}, {"virtual"}}, {device("panel", true), device("off", false), device("virtual", true, true)});
  EXPECT_EQ(screens, (display_device::ActiveTopology {{"panel"}}));
}

TEST(VirtualDisplayWindowsScreens, HostWithoutActiveScreensHasNone) {
  const auto screens = physical_screens({}, {device("off", false)});
  ASSERT_TRUE(screens);
  EXPECT_TRUE(screens->empty());
}

TEST(VirtualDisplayWindowsScreens, FailedTopologyQueryIsNotAnAnswer) {
  EXPECT_FALSE(physical_screens({}, {device("panel", true)}));
}

TEST(VirtualDisplayWindowsScreens, FailedDeviceQueryIsNotAnAnswer) {
  EXPECT_FALSE(physical_screens({{"panel"}}, {}));
}
#endif
