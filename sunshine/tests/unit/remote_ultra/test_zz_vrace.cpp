// TEMPORARY
#ifdef _WIN32
  #include "../../tests_common.h"

  #include <algorithm>
  #include <atomic>
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <display_device/windows/win_api_layer.h>
  #include <display_device/windows/win_display_device.h>
  #include <format>
  #include <src/remote_ultra/virtual_display_manager.h>
  #include <src/rtsp.h>
  #include <src/thread_pool.h>
  #include <thread>

using namespace std::chrono_literals;
using clock_type = std::chrono::steady_clock;
namespace dd = display_device;
namespace vd = remote_ultra::virtual_display;

namespace {
  long long ms(clock_type::time_point from) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(clock_type::now() - from).count();
  }

  std::string real;

  // "P" for the real screen, then the modes of the two virtual ones
  std::string state(dd::WinDisplayDevice &display, const std::string &a, const std::string &b) {
    const auto topology = display.getCurrentTopology();
    std::string out;
    dd::StringSet ids;
    for (const auto &group : topology) {
      for (const auto &id : group) {
        if (id == a || id == b) {
          ids.insert(id);
        } else if (id == real) {
          out += "P ";
        }
      }
    }
    if (ids.empty()) {
      return out;
    }
    const auto modes = display.getCurrentDisplayModes(ids);
    for (const auto &id : {a, b}) {
      if (const auto it = modes.find(id); it != modes.end()) {
        const auto &rate = it->second.m_refresh_rate;
        out += std::format("{}x{}@{} ", it->second.m_resolution.m_width, it->second.m_resolution.m_height, (rate.m_numerator + rate.m_denominator / 2) / std::max(rate.m_denominator, 1u));
      }
    }
    return out;
  }
}  // namespace

TEST(VRace, Repeat) {
  const char *minutes = std::getenv("VRACE_MINUTES");
  if (!minutes) {
    GTEST_SKIP();
  }
  const auto end = clock_type::now() + std::chrono::minutes(std::atoi(minutes));
  std::FILE *out = std::fopen("cycles.txt", "w");
  ASSERT_TRUE(out);
  std::atomic_int mode {0};
  thread_pool_util::ThreadPool pool {1};
  // Mode 0 is the host that does not remember the screens when its last monitor goes
  const auto make_manager = [&]() {
    return std::make_shared<vd::manager_t>(vd::environment_t {
    .make_backend = vd::make_backend,
    .settings = []() {
      return vd::settings_t {.privacy_mode = false, .lock_on_disconnect = false, .keep = 1ms, .privacy_blocker = {}};
    },
    .later = [&](std::chrono::milliseconds delay, std::function<void()> task) {
      pool.pushDelayed(std::move(task), delay);
    },
    .settle_displays = []() {
      return false;
    },
  });
  };
  auto manager = make_manager();
  const auto launch = [&](const std::string &client, int width, int height, int fps, bool others) {
    rtsp_stream::launch_session_t session {};
    session.client_cert = client;
    session.appid = 0x52555644;
    session.width = width;
    session.height = height;
    session.fps = fps;
    const auto error = manager->attach(session, others);
    return std::pair {error.value_or(""), std::move(session)};
  };
  ASSERT_TRUE(manager->available());
  dd::WinDisplayDevice display {std::make_shared<dd::WinApiLayer>(), false};

  ASSERT_EQ(display.getCurrentTopology().size(), 1);
  real = display.getCurrentTopology()[0][0];

  std::atomic_bool done {false};
  std::jthread watcher {[&]() {
    dd::WinDisplayDevice own {std::make_shared<dd::WinApiLayer>(), false};
    std::FILE *file = std::fopen("watch.txt", "w");
    for (std::string last; !done; std::this_thread::sleep_for(8ms)) {
      std::string now;
      for (const auto &group : own.getCurrentTopology()) {
        for (const auto &id : group) {
          now += id.substr(1, 4) + " ";
        }
      }
      if (now != last) {
        std::fprintf(file, "%lld [%s]\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(clock_type::now().time_since_epoch()).count()), now.c_str());
        std::fflush(file);
        last = now;
      }
    }
  }};
  std::fprintf(out, "real %s\n", real.substr(1, 4).c_str());

  // Six cycles with one mode: 0 to 3 keep the real screen on, 4 turns it off, 5 comes right after that. Those after 0 start
  // as soon as the monitors of the one before are gone.
  for (int cycle = 0; clock_type::now() < end; ++cycle) {
    const int step = cycle % 6;
    const int block = cycle / 6;
    mode = block % 2;
    const bool at_once = block / 2 % 2;  // or once the real screen shows, as the loop before
    const int load = block / 4 % 3 * 3;  // busy threads
    _putenv_s("VRACE_MODE", mode ? "1" : "0");
    if (step == 0) {
      std::this_thread::sleep_for(3s);
    }

    std::atomic_bool stop {false};
    std::vector<std::jthread> busy;
    for (int i = 0; i < load; ++i) {
      busy.emplace_back([&]() {
        while (!stop) {
        }
      });
    }

    auto [a_error, a] = launch("a", 1280, 720, 60, false);
    const auto watch = [&](const std::string &b_id, int time) {
      std::string seen;
      std::string last;
      for (const auto start = clock_type::now(); ms(start) < time; std::this_thread::sleep_for(10ms)) {
        if (const auto now = state(display, a.output_name, b_id); now != last) {
          seen += std::format("[{} ms: {}]", ms(start), now);
          last = now;
        }
      }
      return std::pair {last, seen};
    };
    const auto report = [&](const std::string &what, const std::pair<std::string, std::string> &found) {
      std::fprintf(out, "cycle %d step %d mode %d atonce %d load %d %s end {%s} %s\n", cycle, step, mode.load(), at_once, load, what.c_str(), found.first.c_str(), found.second.c_str());
      std::fflush(out);
    };
    if (a_error.empty()) {
      const bool second = step >= 4;
      report("first", watch("?", second ? 2600 : 1200));
      if (second) {
        if (step == 4 && !display.setTopology({{a.output_name}})) {
          std::fprintf(out, "NOT OFF\n");
        }
        auto [b_error, b] = launch("b", 1366, 768, 30, true);
        report("second" + b_error, watch(b.output_name, 2300));
      }
    } else {
      report("FAILED " + a_error, {});
    }
    a.display_lease.reset();
    stop = true;
    busy.clear();
    for (const auto start = clock_type::now(); ms(start) < 5000 && (manager->in_use() || (!at_once && state(display, "?", "?") != "P "));) {
      std::this_thread::sleep_for(5ms);
    }
  }
  done = true;
}
#endif
