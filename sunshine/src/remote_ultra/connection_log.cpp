/**
 * @file src/remote_ultra/connection_log.cpp
 * @brief Record of who was given access to this host and who connected to it.
 */
// standard includes
#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <string_view>
#include <system_error>
#include <vector>

// local includes
#include "connection_log.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/nvhttp.h"

using namespace std::literals;

namespace remote_ultra::connection_log {
  namespace {
    namespace fs = std::filesystem;
    using nlohmann::json;

    constexpr std::int64_t clock_trial = 24 * 60 * 60;  ///< Seconds a date must have held before entries are erased by it.

    std::mutex file_mutex;  ///< Serializes access to the file.

    /**
     * @brief Get the stored name of an event.
     *
     * @param event Event.
     * @return Its name.
     */
    std::string_view to_string(event_e event) {
      switch (event) {
        case event_e::approved:
          return "approved"sv;
        case event_e::changed:
          return "changed"sv;
        case event_e::removed:
          return "removed"sv;
        case event_e::connected:
          return "connected"sv;
        default:
          return "ended"sv;
      }
    }

    /**
     * @brief Check that a line has every field with its type.
     *
     * @param line Parsed line.
     * @return True when it is an entry.
     */
    bool is_entry(const json &line) {
      for (const auto *key : {"time", "duration"}) {
        if (!line.contains(key) || !line[key].is_number_integer()) {
          return false;
        }
      }
      for (const auto *key : {"event", "name", "id", "address", "level"}) {
        if (!line.contains(key) || !line[key].is_string()) {
          return false;
        }
      }
      return true;
    }

    /**
     * @brief Load every entry, skipping damaged lines.
     *
     * @param file Record.
     * @return Entries in file order.
     * @throws std::system_error When the file exists but cannot be read.
     */
    std::vector<json> load(const fs::path &file) {
      std::vector<json> entries;
      if (!fs::exists(file)) {
        return entries;
      }
      std::ifstream in {file, std::ios::binary};
      for (std::string line; std::getline(in, line);) {
        if (auto entry = json::parse(line, nullptr, false); is_entry(entry)) {
          entries.push_back(std::move(entry));
        }
      }
      // Without reaching the end, saving what was read would erase the rest.
      if (!in.eof()) {
        throw std::system_error {std::make_error_code(std::errc::io_error), "cannot read the file"};
      }
      return entries;
    }

    /**
     * @brief Drop entries over the limits.
     *
     * @param entries Entries, oldest first.
     * @param oldest Earliest time to keep, in UTC seconds.
     */
    void prune(std::vector<json> &entries, std::int64_t oldest) {
      std::map<std::string, std::size_t, std::less<>> newer;
      std::vector<json> kept;
      for (auto entry = entries.rbegin(); entry != entries.rend(); ++entry) {
        const auto &event = entry->at("event").get_ref<const std::string &>();
        const bool counted = event == to_string(event_e::connected) || event == to_string(event_e::ended);
        if (entry->at("time").get<std::int64_t>() >= oldest && (!counted || ++newer[entry->at("id").get<std::string>()] <= max_entries_per_device)) {
          kept.push_back(std::move(*entry));
        }
      }
      std::ranges::reverse(kept);
      entries = std::move(kept);
    }

    /**
     * @brief Find the time before which entries can be erased for good.
     * @details The clock may be wrong right now, so count from the latest entry that is at least a day old instead.
     *
     * @param entries Entries.
     * @param now Current UTC seconds.
     * @return Earliest time to keep, in UTC seconds.
     */
    std::int64_t erasable_before(const std::vector<json> &entries, std::int64_t now) {
      std::int64_t confirmed = 0;
      for (const auto &entry : entries) {
        if (const auto time = entry.at("time").get<std::int64_t>(); time <= now - clock_trial) {
          confirmed = std::max(confirmed, time);
        }
      }
      return confirmed - max_age;
    }

    /**
     * @brief Replace the file in one step, with the permissions of the state file.
     *
     * @param file Record.
     * @param state_file File with the paired devices.
     * @param entries Entries to write.
     * @throws std::system_error When any step fails; the previous file is then intact.
     */
    void save(const fs::path &file, const fs::path &state_file, const std::vector<json> &entries) {
      auto temporary = file;
      temporary += ".tmp";
      std::ofstream out {temporary, std::ios::binary | std::ios::trunc};
      if (out && fs::exists(state_file)) {
        fs::permissions(temporary, fs::status(state_file).permissions());
      }
      for (const auto &entry : entries) {
        // The name of a device may not be valid UTF-8.
        out << entry.dump(-1, ' ', false, json::error_handler_t::replace) << '\n';
      }
      out.close();
      if (!out) {
        throw std::system_error {std::make_error_code(std::errc::io_error), "cannot write the file"};
      }
      fs::rename(temporary, file);
    }

    /**
     * @brief Get the path of the record.
     *
     * @param state_file File with the paired devices.
     * @return Path beside it.
     */
    fs::path record_path(const fs::path &state_file) {
      return state_file.parent_path() / "connections.jsonl";
    }
  }  // namespace

  void add(const fs::path &state_file, const entry_t &entry) noexcept {
    try {
      const std::scoped_lock lock {file_mutex};
      const auto file = record_path(state_file);
      auto entries = load(file);
      entries.push_back(json::object({
        {"time", entry.time},
        {"event", to_string(entry.event)},
        {"name", entry.name},
        {"id", entry.id},
        {"address", entry.address},
        {"level", access::to_string(entry.level)},
        {"duration", entry.duration},
      }));
      prune(entries, erasable_before(entries, entry.time));
      save(file, state_file, entries);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Couldn't update the connection record: "sv << e.what();
    }
  }

  std::shared_ptr<void> visit(const std::string &cert, const std::string &address) {
    const auto device = nvhttp::find_client(cert);
    if (!device || config::sunshine.flags[config::flag::FRESH_STATE]) {
      return nullptr;
    }
    const auto start = access::now();
    entry_t entry {start.utc, event_e::connected, device->name, device->uuid, address, device->grant.level};
    add(config::nvhttp.file_state, entry);
    return {nullptr, [entry = std::move(entry), start](std::nullptr_t) mutable {
              const auto end = access::now();
              entry.time = end.utc;
              entry.event = event_e::ended;
              entry.duration = std::chrono::duration_cast<std::chrono::seconds>(end.monotonic - start.monotonic).count();
              add(config::nvhttp.file_state, entry);
            }};
  }

  json read(const fs::path &state_file, std::int64_t now) {
    try {
      const std::scoped_lock lock {file_mutex};
      auto entries = load(record_path(state_file));
      prune(entries, now - max_age);
      return entries;
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Couldn't read the connection record: "sv << e.what();
      return json::array();
    }
  }
}  // namespace remote_ultra::connection_log
