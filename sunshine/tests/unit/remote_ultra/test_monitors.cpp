/**
 * @file tests/unit/remote_ultra/test_monitors.cpp
 * @brief Test the monitor entries of the app list and the decisions taken for them.
 */

// test includes
#include "../../tests_common.h"

// standard includes
#include <limits>
#include <sstream>

// lib includes
#include <boost/property_tree/xml_parser.hpp>

// local includes
#include <src/remote_ultra/monitors.h>

using namespace remote_ultra::monitors;

namespace {
  const monitor_t PRIMARY {"{main}", "Dell", 0, 0, 2560, 1440, true};

  /**
   * @brief Title of a 1920x1080 monitor at a position, next to the primary one.
   */
  std::string title_at(int x, int y) {
    return title({PRIMARY, {"{other}", "LG", x, y, 1920, 1080, false}}, 1);
  }
}  // namespace

TEST(RemoteUltraMonitorsTest, OrdersLeftToRightThenTopToBottom) {
  const auto ordered = order({
    {"right", "", 1920, 0, 1920, 1080, false},
    {"bottom", "", 0, 1080, 1920, 1080, false},
    {"top", "", 0, 0, 1920, 1080, true},
    {"left", "", -1920, 500, 1920, 1080, false},
  });

  ASSERT_EQ(ordered.size(), 4);
  EXPECT_EQ(ordered[0].device_id, "left");
  EXPECT_EQ(ordered[1].device_id, "top");
  EXPECT_EQ(ordered[2].device_id, "bottom");
  EXPECT_EQ(ordered[3].device_id, "right");
}

TEST(RemoteUltraMonitorsTest, TitleNamesThePositionRelativeToThePrimary) {
  EXPECT_EQ(title({PRIMARY}, 0), "Monitor 1: Dell (primary, 2560x1440)");
  EXPECT_EQ(title_at(-1920, 300), "Monitor 2: LG (left, 1920x1080)");
  EXPECT_EQ(title_at(2560, -200), "Monitor 2: LG (right, 1920x1080)");
  EXPECT_EQ(title_at(320, -1080), "Monitor 2: LG (above, 1920x1080)");
  EXPECT_EQ(title_at(1500, 1440), "Monitor 2: LG (below, 1920x1080)");
}

TEST(RemoteUltraMonitorsTest, TitleLeavesOutUnknownParts) {
  EXPECT_EQ(title({{"a", "", 0, 0, 1920, 1080, true}}, 0), "Monitor 1 (primary, 1920x1080)");
  EXPECT_EQ(title({{"a", "DP-1", 0, 0, 1920, 1080, false}}, 0), "Monitor 1: DP-1 (1920x1080)");
  EXPECT_EQ(title({{"a", "DP-1"}}, 0), "Monitor 1: DP-1");
}

TEST(RemoteUltraMonitorsTest, IdSurvivesNameAndResolutionChanges) {
  auto renamed = PRIMARY;
  renamed.name = "Renamed";
  renamed.width = 1280;
  const monitor_t other {"{other}", "LG", 2560, 0, 1920, 1080, false};

  const auto before = entries({PRIMARY, other}, {});
  const auto after = entries({other, renamed}, {});
  ASSERT_EQ(before.size(), 2);
  ASSERT_EQ(after.size(), 2);
  EXPECT_EQ(before[0].device_id, "{main}");
  EXPECT_EQ(after[0].device_id, "{main}");
  EXPECT_EQ(before[0].appid, after[0].appid);
  EXPECT_NE(before[0].appid, before[1].appid);
}

TEST(RemoteUltraMonitorsTest, IdSkipsTakenIds) {
  const auto free_id = id("{main}", {});
  EXPECT_GT(free_id, 0);
  EXPECT_EQ(id("{main}", {free_id, free_id + 1}), free_id + 2);
}

TEST(RemoteUltraMonitorsTest, MonitorReportedTwiceIsListedOnce) {
  const monitor_t other {"{other}", "LG", 2560, 0, 1920, 1080, false};
  EXPECT_EQ(entries({PRIMARY, PRIMARY}, {}).size(), 1);

  const auto list = entries({PRIMARY, PRIMARY, other}, {});
  ASSERT_EQ(list.size(), 2);
  EXPECT_EQ(list[0].device_id, "{main}");
  EXPECT_EQ(list[1].device_id, "{other}");
}

TEST(RemoteUltraMonitorsTest, SingleMonitorIsNotOfferedToAClientThatNeverOpenedIt) {
  EXPECT_TRUE(offered(entries({PRIMARY}, {}), [](const auto &) {
                return false;
              }).empty());
}

TEST(RemoteUltraMonitorsTest, SingleMonitorStaysForTheClientThatOpenedItUnderTheSameId) {
  const auto before = entries({PRIMARY, {"{other}", "LG", 2560, 0, 1920, 1080, false}}, {});
  const auto left = offered(entries({PRIMARY}, {}), [](const auto &device_id) {
    return device_id == "{main}";
  });
  ASSERT_EQ(left.size(), 1);
  EXPECT_EQ(left[0].appid, before[0].appid);
}

TEST(RemoteUltraMonitorsTest, SeveralMonitorsAreOfferedToEveryClient) {
  const auto list = offered({{1, "Monitor 1", "a"}, {2, "Monitor 2", "b"}}, [](const auto &) {
    return false;
  });
  EXPECT_EQ(list.size(), 2);
}

TEST(RemoteUltraOpenedMonitorsTest, MonitorIsRememberedUntilAWhileAfterItsLastSession) {
  opened_t::clock_t::time_point now {};
  const auto opened = std::make_shared<opened_t>([&now] {
    return now;
  });
  auto first = opened->hold("client", "{main}");
  auto second = opened->hold("client", "{main}");
  first.reset();
  now += std::chrono::hours {1};
  EXPECT_TRUE(opened->has("client", "{main}"));

  second.reset();
  now += std::chrono::minutes {4};
  EXPECT_TRUE(opened->has("client", "{main}"));
  now += std::chrono::minutes {1};
  EXPECT_FALSE(opened->has("client", "{main}"));
}

TEST(RemoteUltraOpenedMonitorsTest, OtherClientsAndMonitorsAreNotRemembered) {
  const auto opened = std::make_shared<opened_t>();
  const auto lease = opened->hold("client", "{main}");
  EXPECT_FALSE(opened->has("other", "{main}"));
  EXPECT_FALSE(opened->has("client", "{other}"));
}

TEST(RemoteUltraMonitorsTest, VirtualMonitorsAreLeftOutByDeviceIdOrDisplayName) {
  display_device::EnumeratedDevice real;
  real.m_device_id = "{real}";
  real.m_display_name = "1";
  real.m_info.emplace();
  auto by_id = real;
  by_id.m_device_id = "{virtual}";
  auto by_name = real;
  by_name.m_device_id = "{another}";
  by_name.m_display_name = "7";

  const auto monitors = active({by_id, real, by_name}, {"{virtual}", "7"});
  ASSERT_EQ(monitors.size(), 1);
  EXPECT_EQ(monitors[0].device_id, "{real}");
}

TEST(RemoteUltraMonitorsTest, InactiveDevicesAreLeftOut) {
  display_device::EnumeratedDevice on;
  on.m_device_id = "{on}";
  on.m_friendly_name = "Dell";
  on.m_info.emplace();
  on.m_info->m_resolution = {1920, 1080};
  on.m_info->m_origin_point = {-1920, 40};
  on.m_info->m_primary = true;
  display_device::EnumeratedDevice off;
  off.m_device_id = "{off}";

  const auto monitors = active({off, on}, {});
  ASSERT_EQ(monitors.size(), 1);
  EXPECT_EQ(monitors[0].device_id, "{on}");
  EXPECT_EQ(monitors[0].name, "Dell");
  EXPECT_EQ(monitors[0].x, -1920);
  EXPECT_EQ(monitors[0].y, 40);
  EXPECT_EQ(monitors[0].width, 1920);
  EXPECT_EQ(monitors[0].height, 1080);
  EXPECT_TRUE(monitors[0].primary);
}

TEST(RemoteUltraMonitorsTest, AppListMarksMonitors) {
  boost::property_tree::ptree tree;
  append_to(tree.add_child("root", {}), {{42, "Monitor 1: A & B", "{a}"}}, true);

  std::ostringstream xml;
  boost::property_tree::write_xml(xml, tree);
  EXPECT_TRUE(xml.str().ends_with(
    "<root><App><IsHdrSupported>1</IsHdrSupported><AppTitle>Monitor 1: A &amp; B</AppTitle>"
    "<ID>42</ID><RemoteUltraMonitor>1</RemoteUltraMonitor></App></root>"
  )) << xml.str();
}

TEST(RemoteUltraLaunchPlanTest, AppIsRejectedWhileAnotherRuns) {
  EXPECT_FALSE(plan_launch(false, 7, 1).accept);
}

TEST(RemoteUltraLaunchPlanTest, FirstAppConfiguresTheDisplay) {
  const auto plan = plan_launch(false, 0, 0);
  EXPECT_TRUE(plan.accept);
  EXPECT_TRUE(plan.configure_display);
}

TEST(RemoteUltraLaunchPlanTest, JoiningAnAppKeepsTheDisplay) {
  EXPECT_FALSE(plan_launch(false, 0, 1).configure_display);
}

TEST(RemoteUltraLaunchPlanTest, MonitorJoinsARunningAppWithoutConfiguringTheDisplay) {
  for (const int app_sessions : {0, 1}) {
    const auto plan = plan_launch(true, 7, app_sessions);
    EXPECT_TRUE(plan.accept);
    EXPECT_FALSE(plan.configure_display);
  }
}
