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
  // Under a collapse the first reports are enough
  constexpr auto SHORT_WINDOW = 300ms;
  constexpr std::uint64_t COLLAPSE_LOST_FRAMES = 5;
  // Assumed when the client loses frames and its reports, which ENet drops under congestion, don't arrive
  constexpr double UNREPORTED_LOSS = 0.5;
  constexpr int MIN_BITRATE = 2000;

  constexpr std::uint64_t MAX_LOST_FRAMES = 1;
  constexpr double MAX_LOSS = 0.10;
  constexpr auto MAX_QUEUE = 40ms;
  // A queue this short is not worth a cut, but the link has no room to spare
  constexpr auto SOME_QUEUE = 15ms;
  // ENet smooths the RTT, so a single stall of half a second still looks slow in two windows
  constexpr int SLOW_WINDOWS = 3;
  // A minute, so that a route that became longer for good stops looking like a queue
  constexpr std::size_t RTT_WINDOWS = 60;

  constexpr double CUT = 0.8;
  // At least REPLACEMENT_STEP, or an encoder that has to be replaced would keep its bitrate
  constexpr double SMALLEST_CUT = 0.9;
  // Delay without loss may have a cause that cutting doesn't cure, such as another device's traffic
  constexpr double DELAY_FLOOR = 0.5;
  constexpr double DELIVERED_SHARE = 0.9;
  // An idle stream says little about the link, so cut from at least this share of the target
  constexpr double MIN_BASE = 0.5;
  // Until the encoder has the new bitrate and, a round trip later, the reports of the frames sent before it are in
  constexpr auto CUT_SETTLE = 600ms;
  // The queue drains in the meantime
  constexpr auto CUT_HOLD = 2s;
  constexpr double SETTLED = 1.2;

  // Well above what the link last carried, each raise doubles the step. The first one is about what FEC can make up for.
  constexpr double FIRST_RAISE = 0.15;
  constexpr double MAX_RAISE = 0.3;
  constexpr double PAST_LIMIT = 1.3;
  constexpr int CLEAN_WINDOWS = 3;
  constexpr int MAX_CLEAN_WINDOWS = 8;
  constexpr auto PROBE = 4s;
  constexpr double MIN_USE = 0.70;

  constexpr int RANDOM_LOSS_CUTS = 2;
  // Two measurements of the same random loss differ, so a slightly lower one is not an improvement
  constexpr double SAME_LOSS = 0.75;
  constexpr auto RANDOM_LOSS_IGNORED = 60s;
  // Ignoring loss is for a picture that is still worth its bitrate. With more frames lost than this there is none, and a
  // link that is too slow soon gets there, while random loss that FEC nearly makes up for does not.
  constexpr double MAX_IGNORED_LOST_FRAMES = 0.5;

  // Below the smallest raise and cut, so that each of them is applied before the next one
  constexpr double REPLACEMENT_STEP = 0.10;
  constexpr auto REPLACEMENT_INTERVAL_DOWN = 500ms;
  constexpr auto REPLACEMENT_INTERVAL_UP = 1s;
  constexpr auto REPLACEMENT_RETRY = 5s;

  controller_t::controller_t(int ceiling, clock::time_point now):
      ceiling {ceiling},
      floor {std::min(MIN_BITRATE, ceiling)},
      target {ceiling},
      window_start {now},
      raise_step {FIRST_RAISE},
      clean_needed {CLEAN_WINDOWS},
      no_cut_until {now},
      probe_until {now},
      no_restore_until {now},
      ignore_loss_until {now} {
  }

  std::optional<int> controller_t::update(clock::time_point now, const stats_t &stats) {
    if (settling && now - window_start < CUT_SETTLE + stats.rtt) {
      return std::nullopt;
    }
    if (settling) {
      settling = false;
      window_start = now;
      previous = stats;
    }

    const auto elapsed = now - window_start;
    const auto sent = stats.packets_sent - previous.packets_sent;
    const auto lost = stats.packets_lost - previous.packets_lost;
    const auto reported = stats.packets_reported - previous.packets_reported;
    const auto frames_lost = stats.frames_lost - previous.frames_lost;
    const auto keyframe_requests = stats.keyframe_requests - previous.keyframe_requests;
    const auto invalidations = stats.invalidations - previous.invalidations;
    // A client that invalidates frames repeats that until the repaired one is there, a round trip after the loss
    const double repair_frames = 4 + static_cast<double>(stats.frames_sent - previous.frames_sent) * stats.rtt / std::max<clock::duration>(elapsed, 1ms);
    // A few requests may come from a slow decoder. Reports also go missing under random loss, but a round trip as short
    // as SOME_QUEUE leaves no room for congestion.
    const bool unreported = stats.rtt >= SOME_QUEUE && ((keyframe_requests >= COLLAPSE_LOST_FRAMES && keyframe_requests > frames_lost * 4) || invalidations > (frames_lost + 1) * repair_frames);
    // Reports arrive late, so a window can hold more losses than packets
    const double measured_loss = sent ? std::min(1.0, static_cast<double>(lost) / sent) : 0;
    const bool most_frames_lost = frames_lost > (stats.frames_sent - previous.frames_sent) * MAX_IGNORED_LOST_FRAMES;
    if (elapsed >= WINDOW && most_frames_lost) {
      ignore_loss_until = now;
      // The bitrate from before the cuts would lose them again
      no_restore_until = now + RANDOM_LOSS_IGNORED;
    }
    const bool ignore_loss = now < ignore_loss_until;
    const bool collapse = elapsed >= SHORT_WINDOW && (unreported || (!ignore_loss && frames_lost >= COLLAPSE_LOST_FRAMES && lost > sent * MAX_LOSS));
    if (elapsed < WINDOW && !collapse) {
      return std::nullopt;
    }

    const auto kbps = (stats.encoded_bytes - previous.encoded_bytes) * 8 / std::chrono::duration<double, std::milli>(elapsed).count();
    const double loss = std::max(unreported ? UNREPORTED_LOSS : 0, measured_loss);
    const bool growing = stats.rtt >= previous.rtt;
    window_start = now;
    previous = stats;

    rtts.push_back(stats.rtt);
    if (rtts.size() > RTT_WINDOWS) {
      rtts.pop_front();
    }
    const auto queue = stats.rtt - *std::ranges::min_element(rtts);
    const bool slow = queue >= MAX_QUEUE;
    slow_windows = slow ? slow_windows + 1 : 0;
    // A queue that shrinks is the last cut at work
    const bool delayed = growing && slow_windows >= (now < probe_until ? 1 : SLOW_WINDOWS);

    const bool lossy = unreported || (!ignore_loss && (frames_lost > MAX_LOST_FRAMES || loss > MAX_LOSS));
    clean_windows = queue >= SOME_QUEUE || lossy || (!ignore_loss && frames_lost) ? 0 : clean_windows + 1;
    if (clean_windows == 0) {
      raise_step = FIRST_RAISE;
    } else if (clean_windows >= CLEAN_WINDOWS) {
      cuts = 0;
    }

    const int before = target;
    // The hold is for the last cut to take effect. With the encoder at its target, heavy loss means it was not enough.
    const bool settled = kbps <= target * SETTLED;
    const bool more_loss = lossy && loss > MAX_LOSS && settled;
    if ((lossy || delayed) && (now >= no_cut_until || more_loss)) {
      if (lossy && !slow && !unreported && settled && !most_frames_lost && now >= no_restore_until && cuts >= RANDOM_LOSS_CUTS && loss >= loss_before_cuts * SAME_LOSS) {
        target = target_before_cuts;
        cuts = 0;
        ignore_loss_until = now + RANDOM_LOSS_IGNORED;
      } else {
        // A link that slowed down within the window lost nothing before, so what it carries shows in the frames with losses
        cut(now, kbps, loss > MAX_LOSS && reported ? std::max(loss, std::min(1.0, static_cast<double>(lost) / reported)) : loss, lossy, slow || unreported);
      }
    } else if (clean_windows >= clean_needed && target < ceiling && kbps >= target * MIN_USE) {
      target = std::min(ceiling, static_cast<int>(target * (1 + raise_step)));
      if (target > limit * PAST_LIMIT) {
        clean_needed = CLEAN_WINDOWS;
        raise_step = std::min(raise_step * 2, MAX_RAISE);
      }
      probe_until = now + PROBE;
    }

    return target == before ? std::nullopt : std::optional {target};
  }

  void controller_t::cut(clock::time_point now, double kbps, double loss, bool lossy, bool congested) {
    if (congested) {
      // A queue or missing reports are congestion, so the cuts before it say nothing about random loss
      cuts = 0;
    } else if (cuts++ == 0) {
      target_before_cuts = target;
      loss_before_cuts = loss;
    }
    limit = kbps * (1 - loss);
    target_before_delay = lossy ? 0 : std::max(target_before_delay, target);
    int lowest = std::max(floor, static_cast<int>(target_before_delay * DELAY_FLOOR));
    if (now < no_cut_until) {
      // Some of the losses may still come from before the last cut
      lowest = std::max(lowest, target / 2);
    }
    // From what was sent, not from the target: the encoder may still be at an earlier one, and the cuts would add up
    const double sent = std::max(kbps, target * MIN_BASE);
    const int before = target;
    target = std::min(target, std::max(lowest, static_cast<int>(std::min(kbps <= target * SETTLED ? target * SMALLEST_CUT : target, sent * std::min(CUT, (1 - loss) * DELIVERED_SHARE)))));
    if (target != before) {
      settling = true;
      no_cut_until = now + CUT_HOLD;
      clean_needed = now < probe_until ? std::min(clean_needed * 2, MAX_CLEAN_WINDOWS) : CLEAN_WINDOWS;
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
    frames_sent.fetch_add(1, std::memory_order_relaxed);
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

    packets_reported += total;
    if (received >= data) {
      // Recovered as soon as it had enough packets, so the rest may just not have arrived yet
      packets_lost += missing_before_highest;
    } else {
      packets_lost += total - received;
      ++frames_lost;
    }
  }

  void stream_t::on_keyframe_request() {
    ++keyframe_requests;
  }

  void stream_t::on_invalidation() {
    ++invalidations;
  }

  std::optional<int> stream_t::update(clock::time_point now, std::chrono::milliseconds rtt) {
    return controller.update(now, {encoded_bytes.load(std::memory_order_relaxed), packets_sent.load(std::memory_order_relaxed), packets_lost, packets_reported, frames_lost, frames_sent.load(std::memory_order_relaxed), keyframe_requests, invalidations, rtt});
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
    if (last_failure && now - *last_failure < REPLACEMENT_RETRY) {
      return false;
    }
    last = now;
    return true;
  }

  void replacements_t::failed(clock::time_point now) {
    last_failure = now;
  }
}  // namespace remote_ultra::adaptive_bitrate
