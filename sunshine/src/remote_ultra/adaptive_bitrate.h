/**
 * @file src/remote_ultra/adaptive_bitrate.h
 * @brief Decides the video bitrate of a session from the losses and the delay its client sees.
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <string_view>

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
    std::uint64_t packets_reported;  ///< Packets of the frames the client reported, all of which lost some.
    std::uint64_t frames_lost;  ///< Frames FEC could not recover.
    std::uint64_t frames_sent;  ///< Frames sent.
    std::uint64_t keyframe_requests;  ///< Requests of the client for a keyframe, about one per loss.
    std::uint64_t invalidations;  ///< Requests of the client for frames without the lost ones, one with every frame until the repaired one.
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
    void cut(clock::time_point now, double kbps, double loss, bool lossy, bool congested);

    int ceiling;
    int floor;
    int target;

    clock::time_point window_start;
    stats_t previous {};
    std::deque<std::chrono::milliseconds> rtts;  // one per window; the lowest is the RTT of the path without a queue
    bool settling = false;  // after a cut, not measuring yet
    int slow_windows = 0;
    int clean_windows = 0;

    double limit = 0;  // what got through before the last cut, in kbps
    double raise_step;  // share of the target
    int clean_needed;  // clean windows before a raise, more of them after a raise that had to be taken back

    // Cuts for loss alone since the link was last clean or slow, to tell congestion from random loss
    int cuts = 0;
    int target_before_cuts = 0;
    double loss_before_cuts = 0;

    // Bitrate before the cuts for delay alone, 0 after a cut for loss
    int target_before_delay = 0;

    clock::time_point no_cut_until;
    clock::time_point probe_until;  // a queue or loss before this comes from the last raise
    clock::time_point no_restore_until;
    clock::time_point ignore_loss_until;
  };

  /**
   * @brief The controller of one stream, fed by the thread that sends its video and the one that serves its control channel.
   */
  class stream_t {
  public:
    /**
     * @brief Start at the bitrate the client asked for.
     *
     * @param ceiling Bitrate of the client in kbps.
     * @param now Current time.
     */
    stream_t(int ceiling, clock::time_point now);

    /**
     * @brief Count a frame. Called by the sending thread, once per frame.
     *
     * @param encoded_bytes Size of the encoded frame.
     * @param packets Packets it was sent in, FEC included.
     */
    void on_frame_sent(std::size_t encoded_bytes, std::size_t packets);

    /**
     * @brief Count the losses in a client's `SS_FRAME_FEC_STATUS` message. Called by the control thread.
     *
     * @param payload Message without its type and length; ignored when too short.
     */
    void on_frame_status(std::string_view payload);

    /**
     * @brief Count a client's request for a keyframe. Called by the control thread.
     */
    void on_keyframe_request();

    /**
     * @brief Count a client's request for frames without the lost ones. Called by the control thread.
     */
    void on_invalidation();

    /**
     * @brief Evaluate the stream. Called by the control thread, at least every second.
     *
     * @param now Current time.
     * @param rtt Current round trip time.
     * @return The new bitrate in kbps, only when it changed.
     */
    std::optional<int> update(clock::time_point now, std::chrono::milliseconds rtt);

  private:
    controller_t controller;
    std::atomic<std::uint64_t> encoded_bytes {0};
    std::atomic<std::uint64_t> packets_sent {0};
    std::atomic<std::uint64_t> frames_sent {0};
    std::uint64_t packets_lost = 0;
    std::uint64_t packets_reported = 0;
    std::uint64_t frames_lost = 0;
    std::uint64_t keyframe_requests = 0;
    std::uint64_t invalidations = 0;
  };

  /**
   * @brief Limits how often an encoder is replaced to change its bitrate, because each new one starts with an IDR frame.
   */
  class replacements_t {
  public:
    /**
     * @brief Start without a replacement.
     *
     * @param ceiling Highest bitrate the controller asks for, in kbps. A step up to it may be small, so that the encoder recovers fully.
     */
    explicit replacements_t(int ceiling);

    /**
     * @brief Decide whether to replace the encoder now. A yes counts as a replacement.
     *
     * @param now Current time.
     * @param current Bitrate of the encoder in kbps.
     * @param wanted Bitrate it should have in kbps.
     * @return True to replace it.
     */
    bool allow(clock::time_point now, int current, int wanted);

    /**
     * @brief Wait before the next try, because the last replacement failed.
     *
     * @param now Current time.
     * @param wait How long to wait.
     */
    void failed(clock::time_point now, clock::duration wait = std::chrono::seconds {5});

  private:
    int ceiling;
    std::optional<clock::time_point> last;
    std::optional<clock::time_point> retry_at;
  };
}  // namespace remote_ultra::adaptive_bitrate
