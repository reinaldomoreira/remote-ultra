/**
 * @file src/remote_ultra/access.cpp
 * @brief What each paired device may do, and until when.
 */
// standard includes
#include <algorithm>
#include <functional>
#include <map>
#include <stdexcept>

// lib includes
extern "C" {
#include <moonlight-common-c/src/Input.h>
}

// local includes
#include "access.h"
#include "src/logging.h"
#include "src/process.h"

using namespace std::literals;

namespace remote_ultra::access {
  namespace {
    constexpr std::int64_t clock_tolerance = 5 * 60;  ///< Seconds that UTC may be behind the time of the grant.

    /**
     * @brief Handles of the paired devices.
     */
    struct registry_t {
      std::mutex mutex;  ///< Protects the map.
      std::map<std::string, std::shared_ptr<handle_t>, std::less<>> handles;  ///< Handles by certificate.
    };

    /**
     * @brief Access the process-wide registry.
     *
     * @return The registry.
     */
    registry_t &registry() {
      static registry_t instance;
      return instance;
    }
  }  // namespace

  instant_t now() {
    const auto utc = std::chrono::system_clock::now().time_since_epoch();
    return {std::chrono::duration_cast<std::chrono::seconds>(utc).count(), std::chrono::steady_clock::now()};
  }

  grant_t make_grant(const level_e level, const std::int64_t seconds, const instant_t &at) {
    return {level, at.utc, seconds == 0 ? 0 : at.utc + seconds};
  }

  choice_t read_choice(const nlohmann::json &body) {
    constexpr std::int64_t max_seconds = 10LL * 366 * 24 * 60 * 60;
    choice_t choice;
    if (const auto access = body.find("access"); access != body.end()) {
      choice.level = access->is_string() ? parse_level(access->get<std::string>()) : std::nullopt;
      if (!choice.level) {
        throw std::invalid_argument {"access must be view, gamepad or full"};
      }
    }
    if (const auto expires_in = body.find("expires_in"); expires_in != body.end()) {
      if (!expires_in->is_number_unsigned() || expires_in->get<std::uint64_t>() > max_seconds) {
        throw std::invalid_argument {"expires_in must be a number of seconds from 0 to 316224000"};
      }
      choice.expires_in = expires_in->get<std::int64_t>();
    }
    return choice;
  }

  level_e handle_t::level(const instant_t &at) const {
    const std::scoped_lock lock {mutex};
    return has_ended(at) ? level_e::none : grant.level;
  }

  bool handle_t::expired(const instant_t &at) const {
    const std::scoped_lock lock {mutex};
    return has_ended(at);
  }

  bool handle_t::has_ended(const instant_t &at) const {
    if (grant.expires_at == 0) {
      return false;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(at.monotonic - counted_from).count();
    const bool clock_moved_back = at.utc < grant.granted_at && grant.granted_at - at.utc > clock_tolerance;
    return at.utc >= grant.expires_at || elapsed >= remaining || clock_moved_back;
  }

  void sync(const std::vector<device_t> &devices, const instant_t &at) {
    const auto apply = [&at](handle_t &handle, const grant_t &grant, std::string_view uuid) {
      const std::scoped_lock lock {handle.mutex};
      if (handle.grant.level != grant.level || handle.grant.expires_at != grant.expires_at) {
        BOOST_LOG(info) << "Access of device "sv << uuid << ": "sv << to_string(handle.grant.level) << " -> "sv << to_string(grant.level) << ", expires at "sv << grant.expires_at;
      }
      // An unchanged expiry keeps its countdown: restarting it would extend the access if the clock was moved back.
      if (handle.grant.granted_at != grant.granted_at || handle.grant.expires_at != grant.expires_at) {
        handle.counted_from = at.monotonic;
        handle.remaining = grant.expires_at > at.utc ? grant.expires_at - at.utc : 0;
      }
      handle.grant = grant;
    };

    std::map<std::string_view, int> listed;
    for (const auto &device : devices) {
      ++listed[device.cert];
    }

    auto &[registry_mutex, handles] = registry();
    const std::scoped_lock lock {registry_mutex};
    for (const auto &device : devices) {
      auto &handle = handles[device.cert];
      if (!handle) {
        handle = std::make_shared<handle_t>();
      }
      auto grant = device.grant;
      if (!device.enabled || listed[device.cert] > 1) {
        grant.level = level_e::none;
      }
      apply(*handle, grant, device.uuid);
    }
    std::erase_if(handles, [&listed, &apply](const auto &entry) {
      if (listed.contains(entry.first)) {
        return false;
      }
      apply(*entry.second, {level_e::none}, "(removed)"sv);
      return true;
    });
  }

  std::shared_ptr<const handle_t> handle(std::string_view cert) {
    auto &[mutex, handles] = registry();
    const std::scoped_lock lock {mutex};
    const auto found = handles.find(cert);
    return found == handles.end() ? std::make_shared<handle_t>() : found->second;
  }

  bool allows(level_e level, std::uint32_t input_magic) {
    switch (input_magic) {
#ifndef __linux__  // where the touchpad of a PlayStation controller moves the desktop's pointer
      case SS_CONTROLLER_TOUCH_MAGIC:
#endif
      case MULTI_CONTROLLER_MAGIC_GEN5:
      case SS_CONTROLLER_ARRIVAL_MAGIC:
      case SS_CONTROLLER_MOTION_MAGIC:
      case SS_CONTROLLER_BATTERY_MAGIC:
        return level >= level_e::gamepad;
      default:
        return level == level_e::full;
    }
  }

  bool starts_nothing(const proc::ctx_t &app) {
    return app.cmd.empty() && app.detached.empty() && app.prep_cmds.empty();
  }

  bool may_launch(const level_e level, const std::vector<proc::ctx_t> &apps, const int appid) {
    return level == level_e::full || std::ranges::any_of(apps, [id = std::to_string(appid)](const proc::ctx_t &app) {
             return app.id == id && starts_nothing(app);
           });
  }

  std::string_view to_string(level_e level) {
    switch (level) {
      case level_e::view:
        return "view"sv;
      case level_e::gamepad:
        return "gamepad"sv;
      case level_e::full:
        return "full"sv;
      default:
        return "none"sv;
    }
  }

  std::optional<level_e> parse_level(std::string_view name) {
    for (const auto level : {level_e::view, level_e::gamepad, level_e::full}) {
      if (name == to_string(level)) {
        return level;
      }
    }
    return std::nullopt;
  }
}  // namespace remote_ultra::access
