/**
 * @file src/remote_ultra/connection_log.h
 * @brief Record of who was given access to this host and who connected to it.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "access.h"

namespace remote_ultra::connection_log {
  constexpr std::int64_t max_age = 90 * 24 * 60 * 60;  ///< Seconds an entry is shown. It is erased from the file up to a day of use later.
  constexpr std::size_t max_entries_per_device = 200;  ///< Connections kept per device. What the owner did is not counted, so a device cannot push it out.

  constexpr std::int64_t access_over = -1;  ///< Duration of a grant whose time had passed when it was recorded.

  /**
   * @brief What happened.
   */
  enum class event_e {
    approved,  ///< The owner paired the device.
    changed,  ///< The owner changed its access.
    removed,  ///< The owner removed it.
    connected,  ///< It started a stream.
    ended  ///< Its stream ended.
  };

  /**
   * @brief One line of the record. Record only paired devices: anyone could flood it otherwise.
   */
  struct entry_t {
    std::int64_t time;  ///< When, in UTC seconds.
    event_e event;  ///< What happened.
    std::string name;  ///< Name given by the owner.
    std::string id;  ///< Identifier of the device.
    std::string address;  ///< Address it connected from, if known.
    access::level_e level;  ///< Its access.
    std::int64_t duration = 0;  ///< Seconds the stream lasted or, for a grant, that the access lasts; 0 for no limit, negative when it is over.
  };

  /**
   * @brief Add an entry and drop the old ones. A failure is logged, never thrown.
   *
   * @param state_file File with the paired devices. The record is `connections.jsonl` beside it.
   * @param entry Entry to add.
   */
  void add(const std::filesystem::path &state_file, const entry_t &entry) noexcept;

  /**
   * @brief Record that a paired device started a stream and, once the result is destroyed, that it ended.
   *
   * @param cert Certificate of the device.
   * @param address Address it connected from.
   * @return Guard to keep during the stream; null for an unknown device, or when the host keeps no state.
   */
  [[nodiscard]] std::shared_ptr<void> visit(const std::string &cert, const std::string &address);

  /**
   * @brief Read the record.
   *
   * @param state_file File with the paired devices.
   * @param now Current UTC seconds.
   * @return Array of entries, oldest first: `time`, `event`, `name`, `id`, `address`, `level` and `duration`.
   */
  nlohmann::json read(const std::filesystem::path &state_file, std::int64_t now);
}  // namespace remote_ultra::connection_log
