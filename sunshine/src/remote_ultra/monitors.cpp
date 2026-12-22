/**
 * @file src/remote_ultra/monitors.cpp
 * @brief The host's monitors, offered to clients as entries of the app list.
 */
// local includes
#include "monitors.h"

namespace remote_ultra::monitors {
  std::vector<monitor_t> order(std::vector<monitor_t> monitors) {
    return monitors;
  }

  std::string title(const std::vector<monitor_t> &ordered, std::size_t index) {
    return ordered.at(index).name;
  }

  int id(const std::string &, const std::set<int> &) {
    return 0;
  }

  std::vector<entry_t> entries(std::vector<monitor_t>, const std::set<int> &) {
    return {};
  }

  std::vector<entry_t> list() {
    return {};
  }

  std::optional<std::string> find(int) {
    return std::nullopt;
  }
}  // namespace remote_ultra::monitors
