/**
 * @file src/remote_ultra/adaptive_bitrate.h
 * @brief Decides the video bitrate of a session from the losses and the delay its client sees.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>

namespace remote_ultra::adaptive_bitrate {
  using clock = std::chrono::steady_clock;

  /**
   * @brief What a session measured. The counters only grow, so threads can add to them without a reset.
   *
   * A client reports a frame it recovered before the last packets arrive, so count only its
   * `missingPacketsBeforeHighestReceived` as lost, not everything it had yet to receive.
   */
  struct stats_t {
    std::uint64_t encoded_bytes;  ///< Encoded video sent, without FEC or headers: what the bitrate limits.
    std::uint64_t packets_sent;  ///< Video packets sent, FEC included.
    std::uint64_t packets_lost;  ///< Video packets the client reported missing, FEC included.
    std::uint64_t frames_lost;  ///< Frames FEC could not recover.
    std::chrono::milliseconds rtt;  ///< Current round trip time.
  };

  /**
   * @brief Bitrate controller of one session. It reads no clock and is not thread safe.
   */
  class controller_t {
  public:
    /**
     * @brief Start at the bitrate the client asked for, which is never exceeded.
     *
     * @param ceiling Bitrate of the client in kbps.
     * @param now Current time.
     */
    controller_t(int ceiling, clock::time_point now);

    /**
     * @brief Evaluate the session. Call it at least every second; it acts once per second.
     *
     * @param now Current time.
     * @param stats Counters since the start of the session.
     * @return The new bitrate in kbps, only when it changed.
     */
    std::optional<int> update(clock::time_point now, const stats_t &stats);

    /**
     * @brief Get the bitrate in force.
     *
     * @return Bitrate in kbps.
     */
    int bitrate() const;

  private:
    void cut(clock::time_point now, double loss, bool slow);

    int ceiling;
    int floor;
    int target;

    clock::time_point window_start;
    stats_t previous {};
    std::deque<std::chrono::milliseconds> rtts;  // one per window; the lowest is the RTT of the path without a queue
    int slow_windows = 0;
    int clean_windows = 0;

    // Cuts for loss alone since the link was last clean or slow, to tell congestion from random loss
    int cuts = 0;
    int target_before_cuts = 0;
    double loss_before_cuts = 0;

    clock::time_point no_cut_until;
    clock::time_point no_raise_until;
    clock::time_point ignore_loss_until;
  };
}  // namespace remote_ultra::adaptive_bitrate
