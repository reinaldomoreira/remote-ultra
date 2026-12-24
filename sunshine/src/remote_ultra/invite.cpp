/**
 * @file src/remote_ultra/invite.cpp
 * @brief Invitation links: whoever has one can ask this host for access, and its owner decides (docs/account-format.md, section 10).
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <utility>

// local includes
#include "account.h"
#include "account_format.h"
#include "invite.h"
#include "src/config.h"
#include "src/crypto.h"
#include "src/file_handler.h"
#include "src/globals.h"
#include "src/logging.h"
#include "src/system_tray.h"

using namespace std::literals;

namespace remote_ultra::invite {
  namespace {
    namespace format = account_format;
    using format::refusal_t;
    using nlohmann::json;

    constexpr std::chrono::seconds link_time = 24h;  ///< How long a link lasts.
    constexpr std::chrono::seconds wait_time = 300s;  ///< How long a request waits for the owner.
    constexpr std::chrono::seconds approved_time = 120s;  ///< How long an approval can be fetched.
    constexpr auto max_waiting = 4;  ///< Requests that wait at once, apart from those with a PIN.

    /**
     * @brief Get the time since a moment, by the clock that says more: one can be set back, and the other can stop while the computer sleeps.
     */
    std::chrono::nanoseconds since(const access::instant_t &moment, const access::instant_t &now) {
      return std::max<std::chrono::nanoseconds>(now.monotonic - moment.monotonic, std::chrono::seconds {now.utc - moment.utc});
    }

    bool is_live(const link_t &link, const access::instant_t &now) {
      return !link.cancelled && since(link.made_at, now) < link_time;
    }

    bool is_waiting(const link_t &link, const request_t &request, const access::instant_t &now) {
      return is_live(link, now) && request.code.empty() && since(request.asked_at, now) < wait_time;
    }

    bool is_fetching(const request_t &request, const access::instant_t &now) {
      return request.code == "approved" && since(request.decided_at, now) < approved_time;
    }

    /**
     * @brief Find a request that the owner can see and decide on.
     *
     * @return The request, or null.
     */
    request_t *find_open(link_t &link, const access::instant_t &now, std::string_view id) {
      const auto found = link.requests.find(id);
      return found != link.requests.end() && !found->second.number.empty() && is_waiting(link, found->second, now) ? &found->second : nullptr;
    }

    std::string to_pem(const std::string &der) {
      auto x509 = format::certificate(der);
      return crypto::pem(x509);
    }

    std::mutex current_mutex;  ///< Protects `current`.
    std::shared_ptr<invite_t> current;  ///< The invitations of this host, or null while they are not available.

    std::shared_ptr<invite_t> get_current() {
      const std::scoped_lock lock {current_mutex};
      return current;
    }

    /**
     * @brief End a link in time even if nobody asks about it.
     * @details In short steps, because a timer stops while the computer sleeps.
     */
    void watch(const std::weak_ptr<invite_t> &watched, const std::string &code) {
      task_pool.pushDelayed([watched, code]() {
        if (const auto invite = watched.lock(); invite && invite->is_needed(code)) {
          watch(watched, code);
        }
      },
                            30s);
    }
  }  // namespace

  verdict_t judge(link_t &link, const access::instant_t &now, std::string_view envelope, const std::function<waiting_t(const std::string &id)> &make_waiting) {
    auto message = format::read_invite_message(format::invite_keys(link.code).request, envelope);
    const auto &id = message.id;
    const auto known = link.requests.find(id);
    const bool is_known = known != link.requests.end();
    if (message.type == "ask" && is_known) {
      return {id, is_waiting(link, known->second, now) && known->second.ask == message.text ? "waiting" : "refused"};
    }
    if (message.type == "ask") {
      if (!is_live(link, now) || message.commit.empty() || message.name.empty() || message.certificate.empty()) {
        return {id, "refused"};
      }
      // Also those that were not opened: who asks could try numbers without showing up
      if (std::ranges::count_if(link.requests, [&](const auto &entry) {
            return is_waiting(link, entry.second, now);
          }) >= max_waiting) {
        return {id, "busy"};
      }
      link.requests.emplace(id, request_t {message.text, make_waiting(id), message.commit, message.name, message.certificate, now});
      return {id, "waiting"};
    }
    if (message.type != "open" || !is_known || message.nonce.empty() || format::invite_commit(message.nonce) != known->second.commit) {
      return {id, "refused"};
    }
    auto &request = known->second;
    if (is_fetching(request, now)) {
      return {id, "approved"};
    }
    if (!is_waiting(link, request, now)) {
      return {id, "refused"};
    }
    if (!request.number.empty()) {
      return {id, "waiting"};
    }
    const auto number = format::invite_check(request.ask, request.waiting.text, message.nonce);
    if (std::ranges::any_of(link.requests, [&number](const auto &entry) {
          return entry.second.number == number;
        })) {
      request.code = "refused";
      return {id, "refused"};
    }
    request.number = number;
    return {id, "waiting", true};
  }

  std::string decide(link_t &link, const access::instant_t &now, std::string_view id, std::optional<std::string_view> number) {
    auto *const request = find_open(link, now, id);
    if (!request) {
      return "ended";
    }
    request->code = number == request->number ? "approved" : "refused";
    request->decided_at = now;
    return request->code;
  }

  invite_t::invite_t(host_t host):
      host {std::move(host)} {
  }

  invite_t::~invite_t() {
    {
      const std::scoped_lock lock {mutex};
      listener.reset();
      link.reset();
    }
    // Ends the thread of the mailbox, which may still be about to notify, before any member goes
    host.listen = nullptr;
  }

  void invite_t::settle() {
    const auto now = host.now();
    if (link && !is_live(*link, now) && std::ranges::none_of(link->requests, [&now](const auto &entry) {
          return is_fetching(entry.second, now);
        })) {
      listener.reset();
      link.reset();
    }
  }

  json invite_t::status() {
    const std::scoped_lock lock {mutex};
    settle();
    json result {{"status", true}, {"available", true}};
    if (const auto now = host.now(); link && is_live(*link, now)) {
      result["link"] = host.page + "#" + format::invite_text(link->code);
      result["expires_in"] = std::chrono::ceil<std::chrono::seconds>(link_time - since(link->made_at, now)).count();
      result["connected"] = listener && *listener;
    }
    return result;
  }

  std::string invite_t::make() {
    const std::scoped_lock lock {mutex};
    const auto now = host.now();
    if (link && is_live(*link, now)) {
      throw refusal_t {"exists"};
    }
    account::own_certificate(host.certificate);  // throws if friends would not take it
    const auto secret = crypto::rand(32);
    link = link_t {format::invite_code(secret, crypto::rand(16)), now};
    listener = host.listen(secret, [this](std::string_view envelope) {
      return receive(envelope);
    });
    BOOST_LOG(info) << "Made an invitation link"sv;
    return link->code;
  }

  void invite_t::cancel() {
    const std::scoped_lock lock {mutex};
    if (link) {
      link->cancelled = true;
      settle();
      BOOST_LOG(info) << "Cancelled the invitation link"sv;
    }
  }

  bool invite_t::is_needed(std::string_view code) {
    const std::scoped_lock lock {mutex};
    settle();
    return link && link->code == code;
  }

  void invite_t::append_to(std::vector<nvhttp::pending_pairing_t> &pending) {
    const std::scoped_lock lock {mutex};
    if (!link) {
      return;
    }
    const auto now = host.now();
    std::vector<std::pair<std::string, const request_t *>> open;
    for (const auto &[id, _] : link->requests) {
      if (const auto *const request = find_open(*link, now, id)) {
        open.emplace_back(id, request);
      }
    }
    std::ranges::sort(open, {}, [](const auto &entry) {
      return entry.second->asked_at.monotonic;
    });
    for (const auto &[id, request] : open) {
      const auto paired = nvhttp::find_client(to_pem(request->certificate));
      pending.push_back({.id = id, .name = request->name, .address = {}, .invitation = true, .paired_as = paired ? std::optional {paired->name} : std::nullopt});
    }
  }

  bool invite_t::has_request(std::string_view id) {
    const std::scoped_lock lock {mutex};
    return link && find_open(*link, host.now(), id);
  }

  bool invite_t::reject(std::string_view id) {
    const std::scoped_lock lock {mutex};
    return link && decide(*link, host.now(), id, std::nullopt) == "refused";
  }

  std::optional<bool> invite_t::approve(std::string_view id, std::string_view number, const std::string &name, const std::optional<access::grant_t> &grant) {
    const std::scoped_lock lock {mutex};
    const auto now = host.now();
    auto *const request = link ? find_open(*link, now, id) : nullptr;
    if (!request) {
      return std::nullopt;
    }
    if (!grant || decide(*link, now, id, number) != "approved") {
      return false;
    }
    // The friend hears of it only after this, as their messages wait for the lock
    if (!nvhttp::pair_invited(name, to_pem(request->certificate), *grant)) {
      request->code = "refused";
      return false;
    }
    return true;
  }

  waiting_t invite_t::make_waiting(const std::string &id) const {
    const auto salt = crypto::rand(32);
    const json answer {
      {"reply_to", id},
      {"code", "waiting"},
      {"nonce", format::to_hex(crypto::rand(32))},
      {"host", format::to_hex(format::invite_host(salt, account::own_certificate(host.certificate)))},
    };
    return {answer.dump(), salt};
  }

  std::optional<std::string> invite_t::receive(std::string_view envelope) {
    bool opened = false;
    std::optional<std::string> sealed;
    {
      const std::scoped_lock lock {mutex};
      if (!link) {
        return std::nullopt;
      }
      try {
        const auto verdict = judge(*link, host.now(), envelope, [this](const std::string &id) {
          return make_waiting(id);
        });
        std::string text;
        if (verdict.code == "waiting") {
          text = link->requests.at(verdict.id).waiting.text;
        } else {
          json answer {{"reply_to", verdict.id}, {"code", verdict.code}};
          if (verdict.code == "approved") {
            answer["name"] = format::fit_name(host.name);
            answer["salt"] = format::to_hex(link->requests.at(verdict.id).waiting.salt);
            answer["certificate"] = format::to_base64(account::own_certificate(host.certificate));
            account::add_addresses(answer);
          }
          text = answer.dump();
        }
        sealed = format::seal_shared(format::invite_envelope, format::invite_keys(link->code).answer, crypto::rand(12), text);
        opened = verdict.opened;
        BOOST_LOG(debug) << "Invitation: "sv << verdict.code;
      } catch (const refusal_t &refusal) {
        BOOST_LOG(debug) << "Invitation: "sv << refusal.what();
      } catch (const std::exception &) {
        BOOST_LOG(warning) << "Invitation: a message failed"sv;
      }
      settle();
    }
    if (opened) {
      host.notify();  // without the lock: the thread of the tray may be waiting for it
    }
    return sealed;
  }

  std::shared_ptr<void> serve(std::shared_ptr<invite_t> invite) {
    const std::scoped_lock lock {current_mutex};
    current = std::move(invite);
    return {current.get(), [](const void *) {
              std::shared_ptr<invite_t> ended;  // outlives the lock, as ending it waits for its thread
              const std::scoped_lock lock {current_mutex};
              ended.swap(current);
            }};
  }

  std::shared_ptr<void> start() {
    const auto origin = mailbox_client::origin();
    if (!origin || config::sunshine.flags[config::flag::FRESH_STATE]) {
      return nullptr;
    }
    std::string page {REMOTE_ULTRA_INVITE_PAGE};
    if (page.empty() && !origin->tls) {
      page = "https://remote-ultra.test/invite/";  // with the mailbox of a test, which opens no page
    }
    if (page.empty()) {
      return nullptr;
    }
    return serve(std::make_shared<invite_t>(host_t {
      .certificate = file_handler::read_file(config::nvhttp.cert.c_str()),
      .name = config::nvhttp.sunshine_name,
      .page = std::move(page),
      // The client starts with the first link
      .listen = [origin = *origin, client = std::make_shared<std::optional<mailbox_client::client_t>>()](std::string secret, mailbox_client::client_t::handler_t handler) {
        if (!*client) {
          client->emplace(origin);
        }
        return (*client)->listen(std::move(secret), std::move(handler));
      },
      .notify = []() {
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
        system_tray::update_tray_require_pin();
#endif
      },
    }));
  }

  void append_to(std::vector<nvhttp::pending_pairing_t> &pending) {
    if (const auto invite = get_current()) {
      invite->append_to(pending);
    }
  }

  bool has_request(std::string_view id) {
    const auto invite = get_current();
    return invite && invite->has_request(id);
  }

  bool reject(std::string_view id) {
    const auto invite = get_current();
    return invite && invite->reject(id);
  }

  std::optional<bool> approve(std::string_view id, std::string_view number, const std::string &name, const std::optional<access::grant_t> &grant) {
    const auto invite = get_current();
    return invite ? invite->approve(id, number, name, grant) : std::nullopt;
  }

  void add_routes(confighttp::https_server_t &server) {
    using confighttp::req_https_t;
    using confighttp::resp_https_t;

    auto &resource = server.resource[confighttp::web_ui_route("^/api/invite$")];
    resource["GET"] = [](const resp_https_t &response, const req_https_t &request) {
      if (confighttp::authenticate(response, request)) {
        const auto invite = get_current();
        confighttp::send_response(response, invite ? invite->status() : json {{"status", true}, {"available", false}});
      }
    };
    const auto change = [](void (*act)(const std::shared_ptr<invite_t> &invite)) {
      return [act](const resp_https_t &response, const req_https_t &request) {
        if (!confighttp::check_content_type(response, request, "application/json") || !confighttp::authenticate(response, request) || !confighttp::validate_csrf_token(response, request, confighttp::get_client_id(request))) {
          return;
        }
        try {
          const auto invite = get_current();
          if (!invite) {
            throw refusal_t {"unavailable"};
          }
          act(invite);
          confighttp::send_response(response, {{"status", true}});
        } catch (const refusal_t &refusal) {
          confighttp::bad_request(response, refusal.what());
        } catch (const std::exception &e) {
          BOOST_LOG(error) << "Invitation: "sv << e.what();
          confighttp::bad_request(response, "failed");
        }
      };
    };
    resource["POST"] = change([](const std::shared_ptr<invite_t> &invite) {
      watch(invite, invite->make());
    });
    resource["DELETE"] = change([](const std::shared_ptr<invite_t> &invite) {
      invite->cancel();
    });
  }
}  // namespace remote_ultra::invite
