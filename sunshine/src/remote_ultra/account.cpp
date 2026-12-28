/**
 * @file src/remote_ultra/account.cpp
 * @brief This host in an optional account: it joins one, and pairs and unpairs clients as the signed list of devices says.
 */
// platform includes
#ifdef _WIN32
  // winsock2 must come first
  #include <WinSock2.h>
  #include <Windows.h>
  // after Windows.h
  #include <sddl.h>
#else
  #include <fcntl.h>
  #include <unistd.h>
#endif

// standard includes
#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

// lib includes
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

// local includes
#include "account.h"
#include "interfaces.h"
#include "reachability.h"
#include "src/config.h"
#include "src/file_handler.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/rtsp.h"
#include "src/utility.h"
#include "src/uuid.h"
#include "state_file.h"
#include "tunnel_host.h"

using namespace std::literals;

namespace remote_ultra::account {
  namespace {
    namespace fs = std::filesystem;
    namespace format = account_format;
    using format::refusal_t;
    using nlohmann::json;

    constexpr auto join_time = 720s;  ///< A code lasts 600 s, and the list can be fetched 120 s after it was signed.
    constexpr auto silence_time = 60s;  ///< Without an answer for so long, the trusted client is gone.
    constexpr auto open_interval = 2s;  ///< Between two messages while joining.

    /**
     * @brief Get the identifier that a client paired by the account has among the paired devices.
     * @details It tells them from those that the owner paired, also after a crash. Pairing by PIN gives a random one.
     *
     * @param der Certificate of the client.
     * @return Identifier.
     */
    std::string client_uuid(std::string_view der) {
      uuid_util::uuid_t uuid {};
      std::ranges::copy(format::sha256("account client"s.append(der)).substr(0, uuid.b8.size()), uuid.b8.begin());
      return uuid.string();
    }

    /**
     * @brief Tell whether the account paired a client that is not in its list.
     * @details A power cut or a lost file can leave one behind.
     *
     * @param client Client.
     * @param der Its certificate.
     * @param list List of the account, or null outside one.
     * @return Whether nothing explains it any more. One that was dealt with is none, even if the owner enabled it since.
     */
    bool is_leftover(const access::device_t &client, std::string_view der, const format::list_t *list) {
      const bool listed = list && std::ranges::any_of(list->devices, [&der](const format::device_t &device) {
                            return device.kind == "client" && device.certificate == der;
                          });
      return !listed && !client.before_leaving && client.uuid == client_uuid(der);
    }

    /**
     * @brief Get the certificate in the form that the list has.
     *
     * @param pem Certificate in PEM.
     * @return Certificate in DER, or nothing when it can't be read.
     */
    std::string to_der(const std::string &pem) {
      const auto x509 = crypto::x509(pem);
      return x509 ? format::to_der(x509.get()) : std::string {};
    }

    /**
     * @brief Tell whether the account paired a client that is not in its list.
     *
     * @param list List of the account, or null outside one.
     * @return Whether there is one.
     */
    bool has_leftovers(const format::list_t *list) {
      return std::ranges::any_of(nvhttp::get_all_clients(), [list](const json &entry) {
        const auto client = nvhttp::find_client(nvhttp::get_cert_by_uuid(entry.at("uuid").get<std::string>()));
        return client && is_leftover(*client, to_der(client->cert), list);
      });
    }

    /**
     * @brief Change the paired devices and end the streams of those that lose their access, also when saving fails.
     * @details What the account paired and is not in its list goes too. If the owner had limited it, it stays disabled
     * instead: joining again would forget the limit and give full access.
     *
     * @param changes What to change.
     * @param list List of the account, or null outside one. Then nothing is paired.
     * @param leaves Whether the host leaves now. Then also what the owner enabled after an attempt to leave that failed loses its access.
     * @return Whether it was saved.
     */
    bool apply(const format::changes_t &changes, const format::list_t *list, bool leaves = false) {
      std::vector<access::device_t> pair;
      for (const auto &device : changes.pair) {
        if (auto x509 = format::certificate(device.certificate); x509 && list) {
          pair.push_back({crypto::pem(x509), client_uuid(device.certificate), device.name, true, access::make_grant(access::level_e::full, 0)});
        }
      }
      std::vector<std::string> closed;
      const bool saved = nvhttp::update_account_clients(pair, [&changes, &closed, list, leaves](access::device_t &client) {
        const auto der = to_der(client.cert);
        const bool removed = std::ranges::contains(changes.unpair, format::sha256(der));
        if (!removed && !is_leftover(client, der, list) && !(leaves && client.uuid == client_uuid(der))) {
          return false;
        }
        closed.push_back(client.cert);
        if (removed || (client.enabled && client.grant.level == access::level_e::full && client.grant.expires_at == 0)) {
          return true;
        }
        client.before_leaving = client.enabled || client.before_leaving.value_or(false);
        client.enabled = false;
        return false;
      });
      for (const auto &cert : closed) {
        rtsp_stream::terminate_sessions_by_cert(cert);
      }
      return saved;
    }

    /**
     * @brief Create a file that only this program and administrators can read. Replacing it keeps that.
     *
     * @param file File, which must not exist.
     * @throws std::system_error When it could not be created.
     */
    void create_private(const std::string &file) {
#ifdef _WIN32
      SECURITY_ATTRIBUTES attributes {sizeof(attributes), nullptr, FALSE};
      if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;OW)", SDDL_REVISION_1, &attributes.lpSecurityDescriptor, nullptr)) {
        throw std::system_error {static_cast<int>(GetLastError()), std::system_category()};
      }
      auto *const handle = CreateFileW(fs::path {file}.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
      const auto error = GetLastError();
      LocalFree(attributes.lpSecurityDescriptor);
      if (handle == INVALID_HANDLE_VALUE) {
        throw std::system_error {static_cast<int>(error), std::system_category()};
      }
      CloseHandle(handle);
#else
      const int descriptor = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
      if (descriptor < 0) {
        throw std::system_error {errno, std::generic_category()};
      }
      close(descriptor);
#endif
    }

    /**
     * @brief Erase the file of the account.
     *
     * @param file File.
     * @return Whether it is gone.
     */
    bool erase(const std::string &file) {
      std::error_code ec;
      fs::remove(file, ec);
      return !ec;
    }

    std::string nonce() {
      return crypto::rand(12);
    }

    /**
     * @brief Listen and send with a connection that starts when it is needed first.
     *
     * @param origin Where the mailbox is.
     * @return The mailbox.
     */
    mailbox_t connect(const mailbox_client::origin_t &origin) {
      const auto client = std::make_shared<std::optional<mailbox_client::client_t>>();
      const auto get = [client, origin]() -> mailbox_client::client_t & {
        return *client ? **client : client->emplace(origin);
      };
      return {
        [get](std::string secret, mailbox_client::client_t::handler_t handler) {
          return get().listen(std::move(secret), std::move(handler));
        },
        [get](std::string topic, mailbox_client::client_t::next_t next) {
          get().exchange(std::move(topic), std::move(next));
        }
      };
    }

    std::mutex current_mutex;  ///< Protects `current`.
    std::shared_ptr<account_t> current;  ///< The account of this host, or null while there is no mailbox.

    std::shared_ptr<account_t> get_current() {
      const std::scoped_lock lock {current_mutex};
      return current;
    }
  }  // namespace

  std::string own_certificate(const std::string &pem) {
    const auto certificate = to_der(pem);
    const auto x509 = format::certificate(certificate);
    if (!x509 || certificate.size() > format::max_certificate || X509_NAME_cmp(X509_get_issuer_name(x509.get()), X509_get_subject_name(x509.get())) != 0) {
      throw refusal_t {"certificate"};
    }
    return certificate;
  }

  void add_addresses(json &answer) {
    const auto status = reachability::status();
    const auto text = [&status](const char *name) {
      return status.at(name).get<std::string>();
    };
    answer["network"] = reachability::summary_t {text("external_ip"), text("ipv6"), text("v4"), text("v6")}.network();

    std::vector<std::string> texts {text("external_ip"), text("ipv6")};
    for (const auto &entry : interfaces::addresses()) {
      if (entry.stable) {
        texts.push_back(entry.address.to_string());
      }
    }
    auto addresses = json::array();
    std::vector<boost::asio::ip::address> added;
    for (const auto &entry : texts) {
      boost::system::error_code ec;
      const auto address = boost::asio::ip::make_address(entry, ec);  // the first one may be a name
      if (!ec && format::is_usable(address) && !std::ranges::contains(added, address) && added.size() < format::max_addresses) {
        added.push_back(address);
        addresses.push_back({{"ip", address.to_string()}, {"port", net::map_port(nvhttp::PORT_HTTP)}});
      }
    }
    answer["addresses"] = std::move(addresses);
  }

  account_t::account_t(host_t host):
      host {std::move(host)} {
    const std::scoped_lock lock {mutex};
    try {
      load();
    } catch (const std::exception &) {
      // Not the reason, which can quote the file. It stays there until the host joins an account again.
      BOOST_LOG(error) << "Couldn't read the file of the account"sv;
      membership.reset();
      unreadable = true;
    }
    if (membership) {
      listen();
    }
  }

  account_t::~account_t() {
    const std::scoped_lock lock {mutex};
    stop_listening();
    membership.reset();
    attempt.reset();
  }

  void account_t::load() {
    if (!fs::exists(host.file)) {
      if (has_leftovers(nullptr)) {
        apply({}, nullptr);
      }
      return;
    }
    boost::property_tree::ptree tree;
    boost::property_tree::read_json(host.file, tree);
    const auto bytes = [&tree](const char *name, std::size_t size) {
      return format::from_hex(tree.get<std::string>(name), size).value();
    };
    membership_t loaded;
    loaded.member.private_key = bytes("private_key", 32);
    loaded.member.list = format::from_base64(tree.get<std::string>("list"), format::max_list).value();
    loaded.signature = bytes("signature", 64);
    loaded.address_secret = bytes("address_secret", 32);
    loaded.applied = tree.get<bool>("applied");
    const auto list = format::read_list(loaded.member.list);
    loaded.member.key = list.key;
    if (format::judge_list(list.key, std::nullopt, loaded.member.list, loaded.signature) != "accepted") {
      throw refusal_t {"bad_signature"};
    }
    membership = std::move(loaded);
    const bool applied = membership->applied;
    // Not at every start: saving what could not be read at this one would lose it.
    if ((!applied || has_leftovers(&list)) && apply(applied ? format::changes_t {} : format::host_changes(nullptr, list), &list) && !applied) {
      finish_joining();
    }
  }

  void account_t::finish_joining() {
    membership->applied = true;
    try {
      save(*membership);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Couldn't save the account: "sv << e.what();  // the next start pairs the clients again
    }
  }

  void account_t::save(const membership_t &saved) {
    unsaved = true;
    boost::property_tree::ptree tree;
    tree.put("private_key", format::to_hex(saved.member.private_key));
    tree.put("address_secret", format::to_hex(saved.address_secret));
    tree.put("list", format::to_base64(saved.member.list));
    tree.put("signature", format::to_hex(saved.signature));
    tree.put("applied", saved.applied);
    if (!fs::exists(host.file)) {
      create_private(host.file);
    }
    state_file::write(host.file, tree);
    unsaved = false;
  }

  void account_t::listen() {
    if (!listener) {
      listener = host.mailbox.listen(membership->address_secret, [this](std::string_view envelope) {
        return receive(envelope, false);
      });
    }
    auto key = format::recovery_key(format::read_list(membership->member.list), membership->member.private_key).value_or("");
    if (key == recovery) {
      return;
    }
    recovery = std::move(key);
    recovery_listener = recovery.empty() ? nullptr : host.mailbox.listen(format::recovery_keys(recovery).listen, [this](std::string_view envelope) {
      return receive(envelope, true);
    });
  }

  void account_t::stop_listening() {
    tunnel_host::close_all();
    listener.reset();
    recovery_listener.reset();
    recovery.clear();
  }

  json account_t::status() {
    const std::scoped_lock lock {mutex};
    expire();
    auto problems = json::array();
    if (unreadable) {
      problems.push_back("unreadable");
    }
    if (membership && unsaved) {
      problems.push_back("unsaved");
    }
    auto devices = json::array();
    std::int64_t version = 0;
    if (membership) {
      const auto list = format::read_list(membership->member.list);
      const auto own_key = format::public_key(membership->member.private_key);
      version = list.version;
      for (const auto &device : list.devices) {
        const auto certificate = device.certificate.empty() ? std::string {} : format::to_hex(format::sha256(device.certificate));
        devices.push_back({{"kind", device.kind}, {"name", device.name}, {"certificate_sha256", certificate}, {"this", device.key == own_key}});
      }
      if (recovery.empty()) {
        problems.push_back("recovery");
      }
      if (const auto *own = list.find(own_key); own && own->certificate != to_der(host.certificate)) {
        problems.push_back("certificate");
      }
    }
    json result {
      {"status", true},
      {"available", true},
      {"joined", membership.has_value()},
      {"devices", std::move(devices)},
      {"connected", listener && *listener},
      {"list_version", version},
      {"problems", std::move(problems)},
    };
    if (attempt) {
      result["join"] = {{"state", attempt->state}, {"digits", attempt->digits}, {"reason", attempt->reason}};
    }
    return result;
  }

  void account_t::expire() {
    if (attempt && attempt->state != "failed" && host.now().monotonic >= attempt->deadline) {
      attempt->state = "failed";
      attempt->reason = "expired";
    }
  }

  void account_t::join(std::string_view code) {
    const std::scoped_lock lock {mutex};
    expire();
    if (membership) {
      throw refusal_t {"joined"};
    }
    if (attempt && attempt->state != "failed") {
      throw refusal_t {"joining"};
    }
    const auto keys = format::join_keys(format::normalize_code(code));
    const auto certificate = own_certificate(host.certificate);

    auto started = std::make_shared<attempt_t>();
    started->keys = keys;
    started->address_secret = crypto::rand(32);
    started->joining.answer_key = keys.answer;
    started->joining.nonce = crypto::rand(32);
    started->joining.private_key = crypto::rand(32);
    const auto id = format::to_hex(crypto::rand(16));
    started->joining.join = json {
      {"type", "join"},
      {"id", id},
      {"commit", format::to_hex(format::join_commit(started->joining.nonce))},
      {"device", {
        {"kind", "host"},
        {"name", format::fit_name(host.name)},
        {"certificate", format::to_base64(certificate)},
        {"key", format::to_hex(format::public_key(started->joining.private_key))},
        {"topic", format::topic(started->address_secret)},
      }},
    }.dump();
    started->open = json {{"type", "open"}, {"id", id}, {"nonce", format::to_hex(started->joining.nonce)}}.dump();
    started->answered = host.now().monotonic;
    started->deadline = started->answered + join_time;
    host.mailbox.exchange(format::topic(keys.listen), [this, started](const mailbox_client::response_t *response) {
      return next(started, response);
    });
    attempt = started;
  }

  std::optional<mailbox_client::message_t> account_t::next(const std::shared_ptr<attempt_t> &asking, const mailbox_client::response_t *response) {
    const std::scoped_lock lock {mutex};
    expire();
    if (asking != attempt || asking->state == "failed") {
      return std::nullopt;
    }
    const auto fail = [&asking](const char *reason) {
      asking->state = "failed";
      asking->reason = reason;
      return std::nullopt;
    };
    const auto now = host.now().monotonic;
    auto &joining = asking->joining;
    if (response && response->status == 200) {
      try {
        const auto progress = format::judge_join_answer(joining, response->body);
        asking->answered = now;
        if (progress.code == "ended") {
          return fail("ended");
        }
        if (progress.code == "accepted") {
          if (asking->state == "waiting") {
            adopt(*asking, progress);
          } else {
            asking->list = progress;  // until the person confirms
          }
          return std::nullopt;
        }
        if (asking->state == "looking") {
          asking->state = "compare";
          asking->digits = progress.check;
        }
      } catch (const std::exception &) {
        // Not for this device: as if nothing had come.
      }
    }
    if (response && response->status == 404 && joining.waiting.empty()) {
      return fail("nobody");
    }
    if (now - asking->answered >= silence_time) {
      return fail("unreachable");
    }
    std::chrono::milliseconds delay {};
    if (response) {
      delay = std::max<std::chrono::milliseconds>(open_interval, response->retry_after);
    }
    return mailbox_client::message_t {format::seal_shared(format::join_envelope, asking->keys.request, nonce(), joining.waiting.empty() ? joining.join : asking->open), delay};
  }

  void account_t::confirm() {
    const std::scoped_lock lock {mutex};
    expire();
    if (!attempt || attempt->state != "compare") {
      throw refusal_t {"not_joining"};
    }
    attempt->state = "waiting";
    if (const auto joined = attempt; joined->list) {
      adopt(*joined, *joined->list);
    }
  }

  void account_t::cancel() {
    const std::scoped_lock lock {mutex};
    attempt.reset();
  }

  void account_t::adopt(attempt_t &joined, const format::progress_t &answer) {
    const auto list = format::read_list(answer.list);
    membership_t adopted {
      .member = {.private_key = joined.joining.private_key, .key = list.key, .list = answer.list},
      .signature = answer.signature,
      .address_secret = joined.address_secret,
    };
    // The file first: a crash after it repeats the pairing, and none leaves clients that no account explains.
    try {
      if (!apply({}, nullptr, unreadable) || !erase(host.file)) {
        throw std::runtime_error {"the old account stays"};
      }
      save(adopted);
      if (!apply(format::host_changes(nullptr, list), &list)) {
        throw std::runtime_error {"the clients can't be paired"};
      }
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Couldn't join the account: "sv << e.what();
      erase(host.file);
      joined.state = "failed";
      joined.reason = "not_saved";
      return;
    }
    BOOST_LOG(info) << "Joined an account with "sv << list.devices.size() << " devices"sv;
    membership = std::move(adopted);
    finish_joining();
    unreadable = false;
    attempt.reset();
    listen();
  }

  void account_t::leave() {
    const std::scoped_lock lock {mutex};
    if (!membership && !unreadable) {
      throw refusal_t {"not_joined"};
    }
    if (!apply({}, nullptr, true) || !erase(host.file)) {
      throw refusal_t {"not_saved"};
    }
    BOOST_LOG(info) << "Left the account"sv;
    membership.reset();
    unreadable = false;
    stop_listening();
  }

  bool account_t::accept(const format::verdict_t &verdict) {
    const auto before = format::read_list(membership->member.list);
    const auto after = format::read_list(verdict.list);
    const auto *own = after.find(format::public_key(membership->member.private_key));
    const bool leaves = !own || own->kind != "host";
    auto changes = format::host_changes(&before, after);
    if (!membership->applied) {
      changes.pair = format::host_changes(nullptr, after).pair;
    }
    // The clients first: a crash repeats the change instead of losing it.
    if (!apply(changes, leaves ? nullptr : &after, leaves)) {
      return false;
    }
    if (leaves) {
      if (!erase(host.file)) {
        return false;
      }
      BOOST_LOG(info) << "The account removed this host"sv;
      membership.reset();
      stop_listening();
      return true;
    }
    auto changed = *membership;
    changed.member.key = after.key;
    changed.member.list = verdict.list;
    changed.signature = verdict.signature;
    changed.applied = true;
    std::erase_if(changed.member.seen, [&after](const auto &client) {
      return !after.find(client.first);
    });
    try {
      save(changed);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Couldn't save the list of the account: "sv << e.what();
      return false;
    }
    membership = std::move(changed);
    listen();
    return true;
  }

  std::optional<std::string> account_t::receive(std::string_view envelope, bool recovery_only) {
    const std::scoped_lock lock {mutex};
    if (!membership) {
      return std::nullopt;
    }
    try {
      const bool recovers = envelope.starts_with(format::recovery_envelope);
      if (recovery_only && !recovers) {
        return std::nullopt;
      }
      auto &member = membership->member;
      const auto private_key = member.private_key;  // needed after the account is gone
      const auto now = host.now().utc;
      auto verdict = recovers ? format::judge_recovery(member, envelope) : format::judge_request(member, now, envelope);
      json answer {{"reply_to", verdict.id}};
      if (verdict.code == "ring_ok") {
        const auto list = format::read_list(member.list);
        auto x509 = format::certificate(list.find(verdict.sender)->certificate);
        if (!x509 || access::handle(crypto::pem(x509))->level() == access::level_e::none) {
          verdict.code = "not_allowed";
        } else {
          answer["list_version"] = list.version;
          add_addresses(answer);
          // shortcut: blocks the mailbox thread and the web page of the account for up to 2 s, move STUN to its own thread if rings pile up
          if (auto tunnel = tunnel_host::offer(private_key, verdict.sender, crypto::pem(x509), verdict.tunnel); !tunnel.is_null()) {
            answer["tunnel"] = std::move(tunnel);
          }
        }
      } else if (verdict.code == "clock") {
        answer["now"] = now;
      } else if (verdict.code == "accepted" && !accept(verdict)) {
        return std::nullopt;  // the sender tries again
      }
      if (verdict.attach) {
        answer["list"] = format::to_base64(member.list);
        answer["signature"] = format::to_hex(membership->signature);
      }
      answer["code"] = verdict.code;
      BOOST_LOG(debug) << "Account: "sv << verdict.code;
      return format::seal_device(private_key, verdict.sender, nonce(), answer.dump());
    } catch (const refusal_t &refusal) {
      BOOST_LOG(debug) << "Account: "sv << refusal.what();
    } catch (const std::exception &) {
      BOOST_LOG(warning) << "Account: a message failed"sv;
    }
    return std::nullopt;
  }

  std::shared_ptr<void> start() {
    const auto origin = mailbox_client::origin();
    if (!origin || config::sunshine.flags[config::flag::FRESH_STATE]) {
      return nullptr;
    }
    std::shared_ptr<account_t> account;
    try {
      account = std::make_shared<account_t>(host_t {
        .file = (fs::path {config::nvhttp.file_state}.parent_path() / "account.json").string(),
        .certificate = file_handler::read_file(config::nvhttp.cert.c_str()),
        .name = config::nvhttp.sunshine_name,
        .mailbox = connect(*origin),
      });
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "Couldn't start the account: "sv << e.what();
      return nullptr;
    }
    const std::scoped_lock lock {current_mutex};
    current = account;
    return {account.get(), [](const void *) {
              std::shared_ptr<account_t> ended;  // outlives the lock, as ending it waits for its thread
              const std::scoped_lock lock {current_mutex};
              ended.swap(current);
            }};
  }

  void change(const confighttp::resp_https_t &response, const confighttp::req_https_t &request, const std::function<void()> &act) {
    if (!confighttp::check_content_type(response, request, "application/json") || !confighttp::authenticate(response, request) || !confighttp::validate_csrf_token(response, request, confighttp::get_client_id(request))) {
      return;
    }
    try {
      act();
      confighttp::send_response(response, {{"status", true}});
    } catch (const refusal_t &refusal) {
      confighttp::bad_request(response, refusal.what());
    } catch (const std::exception &e) {
      BOOST_LOG(error) << request->path << ": "sv << e.what();
      confighttp::bad_request(response, "failed");
    }
  }

  void add_routes(confighttp::https_server_t &server) {
    using confighttp::req_https_t;
    using confighttp::resp_https_t;

    server.resource[confighttp::web_ui_route("^/api/account$")]["GET"] = [](const resp_https_t &response, const req_https_t &request) {
      if (confighttp::authenticate(response, request)) {
        const auto account = get_current();
        confighttp::send_response(response, account ? account->status() : json {{"status", true}, {"available", false}});
      }
    };

    const auto add = [&server](std::string_view path, void (*act)(account_t &account, const std::string &body)) {
      server.resource[confighttp::web_ui_route("^/api/account/"s.append(path).append("$"))]["POST"] = [act](const resp_https_t &response, const req_https_t &request) {
        change(response, request, [&]() {
          const auto account = get_current();
          if (!account) {
            throw refusal_t {"unavailable"};
          }
          act(*account, request->content.string());
        });
      };
    };
    add("join", [](account_t &account, const std::string &body) {
      const auto message = format::parse(body);
      const auto code = message.find("code");
      account.join(code != message.end() && code->is_string() ? code->get<std::string>() : std::string {});
    });
    add("join/confirm", [](account_t &account, const std::string &) {
      account.confirm();
    });
    add("join/cancel", [](account_t &account, const std::string &) {
      account.cancel();
    });
    add("leave", [](account_t &account, const std::string &) {
      account.leave();
    });
  }
}  // namespace remote_ultra::account
