/**
 * @file src/remote_ultra/adaptive_bitrate.cpp
 * @brief Decides the video bitrate of a session from the losses and the delay its client sees.
 */
// standard includes
#include <algorithm>

// local includes
#include "adaptive_bitrate.h"

using namespace std::literals;

namespace remote_ultra::adaptive_bitrate {
  constexpr auto WINDOW = 1s;
  constexpr int MIN_BITRATE = 2000;

  constexpr std::uint64_t MAX_LOST_FRAMES = 1;
  constexpr double MAX_LOSS = 0.10;
  constexpr auto MAX_QUEUE = 40ms;
  // ENet smooths the RTT, so a single stall of half a second still looks slow in two windows
  constexpr int SLOW_WINDOWS = 3;
  // A minute, so that a route that became longer for good stops looking like a queue
  constexpr std::size_t RTT_WINDOWS = 60;

  constexpr double CUT = 0.75;
  // Delay without loss may have a cause that cutting doesn't cure, such as another device's traffic
  constexpr double DELAY_FLOOR = 0.5;
  constexpr double DELIVERED_SHARE = 0.9;
  constexpr auto CUT_HOLD = 3s;

  constexpr double RAISE = 1.05;
  constexpr auto RAISE_INTERVAL = 2s;
  constexpr int CLEAN_WINDOWS = 5;
  constexpr double MIN_USE = 0.70;

  constexpr int RANDOM_LOSS_CUTS = 2;
  // Two measurements of the same random loss differ, so a slightly lower one is not an improvement
  constexpr double SAME_LOSS = 0.75;
  constexpr auto RANDOM_LOSS_IGNORED = 60s;

  constexpr double REPLACEMENT_STEP = 0.25;
  constexpr auto REPLACEMENT_INTERVAL_DOWN = 5s;
  constexpr auto REPLACEMENT_INTERVAL_UP = 30s;

  controller_t::controller_t(int ceiling, clock::time_point now):
      ceiling {ceiling},
      floor {std::min(MIN_BITRATE, ceiling)},
      target {ceiling},
      window_start {now},
      no_cut_until {now},
      no_raise_until {now},
      ignore_loss_until {now} {
  }

  std::optional<int> controller_t::update(clock::time_point now, const stats_t &stats) {
    const auto elapsed = now - window_start;
    if (elapsed < WINDOW) {
      return std::nullopt;
    }

    const auto sent = stats.packets_sent - previous.packets_sent;
    const auto lost = stats.packets_lost - previous.packets_lost;
    const auto frames_lost = stats.frames_lost - previous.frames_lost;
    const auto kbps = (stats.encoded_bytes - previous.encoded_bytes) * 8 / std::chrono::duration<double, std::milli>(elapsed).count();
    // Reports arrive late, so a window can hold more losses than packets
    const double loss = sent ? std::min(1.0, static_cast<double>(lost) / sent) : 0;
    window_start = now;
    previous = stats;

    rtts.push_back(stats.rtt);
    if (rtts.size() > RTT_WINDOWS) {
      rtts.pop_front();
    }
    const bool slow = stats.rtt >= *std::ranges::min_element(rtts) + MAX_QUEUE;
    slow_windows = slow ? slow_windows + 1 : 0;

    const bool ignore_loss = now < ignore_loss_until;
    const bool lossy = !ignore_loss && (frames_lost > MAX_LOST_FRAMES || loss > MAX_LOSS);
    clean_windows = slow || lossy || (!ignore_loss && frames_lost) ? 0 : clean_windows + 1;
    if (clean_windows >= CLEAN_WINDOWS) {
      cuts = 0;
    }

    const int before = target;
    if ((lossy || slow_windows >= SLOW_WINDOWS) && now >= no_cut_until) {
      if (lossy && !slow && cuts >= RANDOM_LOSS_CUTS && loss >= loss_before_cuts * SAME_LOSS) {
        target = target_before_cuts;
        cuts = 0;
        ignore_loss_until = now + RANDOM_LOSS_IGNORED;
      } else {
        cut(now, loss, lossy, slow);
      }
    } else if (clean_windows >= CLEAN_WINDOWS && now >= no_raise_until && kbps >= target * MIN_USE) {
      target = std::min(ceiling, static_cast<int>(target * RAISE));
      no_raise_until = now + RAISE_INTERVAL;
    }

    return target == before ? std::nullopt : std::optional {target};
  }

  void controller_t::cut(clock::time_point now, double loss, bool lossy, bool slow) {
    if (slow) {
      // A queue is congestion, so the cuts before it say nothing about random loss
      cuts = 0;
    } else if (cuts++ == 0) {
      target_before_cuts = target;
      loss_before_cuts = loss;
    }
    target_before_delay = lossy ? 0 : std::max(target_before_delay, target);
    const int lowest = std::max(floor, static_cast<int>(target_before_delay * DELAY_FLOOR));
    // Under heavy loss go straight below what got through: steps of CUT, one per CUT_HOLD, would take too long
    const int before = target;
    target = std::max(lowest, static_cast<int>(target * std::min(CUT, (1 - loss) * DELIVERED_SHARE)));
    if (target != before) {
      no_cut_until = now + CUT_HOLD;
    }
  }

  int controller_t::bitrate() const {
    return target;
  }

  stream_t::stream_t(int ceiling, clock::time_point now):
      controller {ceiling, now} {
  }

  void stream_t::on_frame_sent(std::size_t encoded_bytes, std::size_t packets) {
    this->encoded_bytes.fetch_add(encoded_bytes, std::memory_order_relaxed);
    packets_sent.fetch_add(packets, std::memory_order_relaxed);
  }

  void stream_t::on_frame_status(std::string_view payload) {
    // SS_FRAME_FEC_STATUS in moonlight-common-c's Video.h: a 32-bit frame index, then big-endian 16-bit fields
    constexpr std::size_t FIELDS = 4;
    constexpr std::size_t FIELD_COUNT = 7;
    if (payload.size() < FIELDS + FIELD_COUNT * 2) {
      return;
    }
    const auto field = [payload](std::size_t index) {
      const auto byte = [&](std::size_t offset) {
        return static_cast<unsigned char>(payload[FIELDS + index * 2 + offset]);
      };
      return byte(0) << 8 | byte(1);
    };
    const int missing_before_highest = field(2);
    const int data = field(3);
    const int total = data + field(4);
    const int received = field(5) + field(6);

    if (received >= data) {
      // Recovered as soon as it had enough packets, so the rest may just not have arrived yet
      packets_lost += missing_before_highest;
    } else {
      packets_lost += total - received;
      ++frames_lost;
    }
  }

  std::optional<int> stream_t::update(clock::time_point now, std::chrono::milliseconds rtt) {
    return controller.update(now, {encoded_bytes.load(std::memory_order_relaxed), packets_sent.load(std::memory_order_relaxed), packets_lost, frames_lost, rtt});
  }

  replacements_t::replacements_t(int ceiling):
      ceiling {ceiling} {
  }

  bool replacements_t::allow(clock::time_point now, int current, int wanted) {
    const bool down = wanted <= current * (1 - REPLACEMENT_STEP);
    const bool up = wanted >= current * (1 + REPLACEMENT_STEP) || (wanted > current && wanted >= ceiling);
    if ((!down && !up) || (last && now - *last < (down ? REPLACEMENT_INTERVAL_DOWN : REPLACEMENT_INTERVAL_UP))) {
      return false;
    }
    last = now;
    return true;
  }
}  // namespace remote_ultra::adaptive_bitrate
